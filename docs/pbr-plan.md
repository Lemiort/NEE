# Plan: physically based rendering in NEE

Status: proposed, December 2026. Each numbered step is meant to be one pull
request that builds, passes CI (including the OpenGL tests on Mesa's
llvmpipe) and leaves both render paths working.

## Goal

Real PBR materials: the glTF 2.0 metallic-roughness model, lit by lights in
physical units, seen through a physical camera exposure, the same in the
deferred and the forward pipeline.

## Where the renderer is today

- **No linear color.** Textures are stored as `RGB8`/`RGBA8`, not sRGB
  (`src/Texture.cpp`), and `shaders/tonemap.fsh` writes to the screen
  without sRGB encoding, so lighting adds and multiplies gamma-encoded values.
- **Blinn-Phong lighting** with a fixed shininess of 300 and a specular
  texture, copied into `DSPointLight.fsh`, `DSSpotLight.fsh`,
  `DSDirectionalLight.fsh` and `fragmentShader.fsh`.
- **A wide G-buffer:** six `RGBA32F` targets (96 bytes a pixel), one of them
  texture coordinates nothing reads, one a specular color.
- **Light colors as a `mat4`** scale matrix; point lights fall off as 1/d²
  but stop hard at the edge of their light volume; spot lights have one hard
  cutoff angle.
- **No ambient light:** what no light reaches is black, although the sky
  model can compute sky radiance on the CPU (`SkyRadiance`).
- **Models bring no materials:** `ModelLoader` reads geometry only.
- **The forward render mode has fallen behind:** `ForwardPipeline::Render`
  draws straight to the window with one light of each kind and no HDR target,
  tone mapping, bloom or sky. Only the deferred pipeline's transparent pass
  (`ForwardPipeline::RenderTransparent`, into the HDR target) is tested.

## Decisions

| Topic | Decision |
| --- | --- |
| Material model | glTF 2.0 metallic-roughness: base color, metallic, roughness, occlusion, normal, emissive. |
| Specular texture | `Material::SetSpecularTexture` is removed outright; Mechapunk is updated in the same step. |
| Light units | Physical, settable in several units that convert into each other (below). |
| Forward rendering | Kept and brought up to date: same HDR target, post-processing, exposure, lighting and materials as the deferred path. |
| Verification | As with the sky: every shader formula has a CPU twin in C++, and GL tests compare pixels with it on a GPU and on llvmpipe (`tools/mesa`). |

## Target design

### Color pipeline

- Color textures (base color, emissive, billboards, skybox faces) are stored
  as `GL_SRGB8_ALPHA8`/`GL_SRGB8`, so sampling returns linear values; data
  textures (normal, metallic-roughness, occlusion) stay linear. Whoever loads
  a texture says which it is (`ColorSpace::Srgb` or `ColorSpace::Linear`).
- All lighting runs in linear HDR. The final pass encodes sRGB in the shader,
  so it does not depend on the window system offering an sRGB framebuffer.
  UI (ImGui, 2D text, debug lines) draws after it, unchanged.

### One frame path for both pipelines

- The HDR light target, the sky pass, bloom and tone mapping move out of
  `DeferredPipeline` into a shared post-processing part (working name
  `FrameTarget` + `PostProcess`) that both pipelines draw through.
- Forward rendering draws opaque meshes, batches, sky, skybox and transparent
  objects into that target and then runs the same final pass.
- Later, the forward path is where MSAA can go.

### Material

```cpp
material->SetBaseColor({0.8F, 0.1F, 0.1F, 1.0F});       // linear factor
material->SetBaseColorTexture(texture);                  // sRGB
material->SetMetallicRoughnessTexture(texture);          // G roughness, B metallic
material->SetMetallic(1.0F);
material->SetRoughness(0.35F);
material->SetOcclusionTexture(texture);                  // R
material->SetNormalTexture(texture);
material->SetEmissive(Luminance{500.0_nit}, color);      // see units
```

Defaults (white, metallic 0, roughness 0.5, no occlusion) keep existing
assets looking sensible. Factors multiply textures, as in glTF.

### G-buffer

| Target | Format | Contents |
| --- | --- | --- |
| 0 | `RGBA32F` | world position (until it is rebuilt from depth) |
| 1 | `SRGB8_ALPHA8` | base color, occlusion |
| 2 | `RGBA16F` | normal |
| 3 | `RGBA8` | metallic, roughness, two spare channels |
| 4 | `RGBA16F` | emissive, already exposed |

About 44 bytes a pixel instead of 96. An sRGB base-color target keeps dark
colors precise in 8 bits. The G-buffer debug views become base color, normal,
metallic, roughness, occlusion and emissive.

### Lighting

- Cook-Torrance specular: GGX distribution, height-correlated Smith
  visibility, Schlick Fresnel with F0 = mix(0.04, base color, metallic);
  Lambert diffuse scaled by (1 - metallic).
- One `shaders/pbr.glsl` included by the deferred light shaders and the
  forward shader. `Shader` gains `#include "file"`, resolved against
  `shaders/` before compiling (the program-binary cache hashes the expanded
  source, so edits to an included file still invalidate it).
- Point and spot lights fade to zero at their radius (inverse square times a
  smooth window, as in Unreal and Filament), so the light volume's edge no
  longer shows. Spot lights get an inner and an outer cone.
- The forward shader loops over all lights from a storage buffer instead of
  taking the first of each kind.

### Physical units

Strong types in a small header (`include/PhotometricUnits.hpp`), each with
user-defined literals, so values can't be mixed up and any unit of a quantity
converts to the others:

| Quantity | Type | Units |
| --- | --- | --- |
| Luminous power | `LuminousPower` | lumens (`_lm`); watts given a luminous efficacy (`LuminousEfficacy`, lm/W; presets such as incandescent ~15, LED ~100, ideal 683) |
| Luminous intensity | `LuminousIntensity` | candela (`_cd`) |
| Illuminance | `Illuminance` | lux (`_lx`), foot-candles |
| Luminance | `Luminance` | nits (`_nit`, cd/m²) |
| Exposure | `Exposure` | EV100; aperture, shutter time and ISO; or a plain multiplier |

Converting between *quantities* depends on the light, not only the unit, so
it lives on the light:

- A point or spot light stores luminous intensity (candela). Setting its power
  in lumens divides by 4π for a point light and by the solid angle of its
  outer cone, 2π(1 - cos θ), for a spot light, so narrowing a spot makes it
  brighter, like a real reflector. Getters return any unit.
- A directional light stores illuminance (lux).
- Emissive surfaces and the sky are in luminance (nits); the sun is set by its
  illuminance (about 100,000 lx at noon).
- Light color is a chromaticity: linear RGB normalized to luminance 1, or a
  color temperature in kelvin.

Exposure: the camera holds an `Exposure` (EV100, or aperture/shutter/ISO,
converting freely; exposure = 1 / (1.2 × 2^EV100)). Values are **pre-exposed**:
light, emissive and sky shaders multiply by exposure before writing, because
sunlit values (tens of thousands of nits) overflow the `RGBA16F` light
target's maximum of 65,504. Tone mapping then works on values near 1.

Units are hand-written rather than taken from a units library (such as
mp-units): there are only a few quantities, the conversions that matter depend
on light geometry, and a heavy dependency isn't worth it. Worth revisiting if
units spread beyond lighting.

### Ambient light

- When the sky changes, the CPU integrates `SkyRadiance` into 9
  spherical-harmonic coefficients of irradiance (cheap, and already matches the
  CPU reference); scenes without a sky use a constant ambient luminance.
- A full-screen ambient pass in the deferred path and the same term in the
  forward shader add diffuse irradiance and an analytic specular term (Karis'
  environment-BRDF approximation), scaled by occlusion.

## Steps

Each step lists what changes, how it is tested, and when it is done.

### 1. One HDR frame path for both pipelines

- Move the HDR light target, sky pass, bloom and tone mapping out of
  `DeferredPipeline` into the shared post-processing part.
- `ForwardPipeline::Render` draws into that target (with its own depth
  buffer) and runs the same final pass; forward gains sky, bloom and tone
  mapping.
- Tests: a forward-vs-deferred parity test (same unlit, emissive scene, same
  image within a tolerance); existing tests unchanged.
- Done when the demo's forward mode looks like deferred apart from lighting
  differences.

### 2. Linear color

- `ColorSpace` on texture loading (2D and cubemap); sRGB for base color,
  emissive, billboard and skybox textures.
- sRGB encoding at the end of the final pass.
- Tests: a texture round trip (an sRGB texel of 128 shades to 0.216 linear and
  back to 128 on screen); tests with hard-coded pixel values get expectations
  computed through the sRGB curve instead of literals.
- Done when everything is lit in linear space and only the final pass encodes.

### 3. Shader includes and the CPU reference

- `#include` in `Shader`; `shaders/pbr.glsl` with the BRDF.
- `include/Pbr.hpp` + `src/Pbr.cpp`: the same functions in C++.
- Tests: unit tests of the BRDF (energy at most 1 under uniform white light,
  Fresnel at grazing angles, roughness limits); no visual change yet.

### 4. Physical units and exposure

- `PhotometricUnits.hpp` with the types, literals and conversions.
- Lights store candela or lux and take any unit; light colors become `vec3`
  uniforms instead of `mat4`.
- `Exposure` on the camera; light, emissive and sky shaders pre-expose; the
  tone-mapping exposure setting becomes exposure compensation in EV.
- The sky takes the sun's illuminance in lux and produces luminance in nits;
  `Material::SetEmissive` takes nits.
- Demo and Mechapunk move to physical values (a lamp of 800 lm, the sun at
  100,000 lx, EV100 of about 14 for daylight).
- Tests: unit conversions (800 lm point light = 63.66 cd; lux ↔ foot-candles;
  EV100 ↔ aperture/shutter/ISO round trips); a GL test that a surface lit by a
  light of known intensity at a known distance shows the expected pre-exposed
  value; the sun-lit sky stays finite in the half-float target.

### 5. The PBR switch

Done together, because any one alone leaves a renderer that doesn't work:

- Material: the API above; `SetSpecularTexture` and the specular map go.
- G-buffer: the five targets above; debug views and `RenderMode` entries
  follow.
- Deferred lights: Cook-Torrance from `pbr.glsl`, smooth radius falloff,
  inner and outer spot cones.
- Forward: same lighting, all lights from a storage buffer.
- Mechapunk updated in a matching change.
- Tests: one sphere under one light compared with `Pbr.cpp` at several
  pixels, for dielectric and metal and low and high roughness, in both
  pipelines; forward-vs-deferred parity with lights; on llvmpipe and a GPU.

### 6. Ambient light from the sky

- Spherical-harmonic irradiance from `SkyRadiance`; constant fallback.
- Ambient pass (deferred) and ambient term (forward), scaled by occlusion.
- Tests: the SH projection of a constant sky gives that constant; a sphere
  under a uniform sky and no lights matches the CPU result.

### 7. Materials from model files

- `ModelLoader` returns each mesh's material: glTF metallic-roughness
  factors and texture paths through assimp's material keys, with sRGB for the
  color textures.
- Tests: a small glTF test asset with known factors and textures.

### 8. Demo and documentation

- A grid of spheres in the demo, metallic across and roughness up, with ImGui
  controls for exposure, sun and lights in their units.
- A README section on materials, units and exposure.

## Later

- Full image-based lighting: a prefiltered sky cubemap and a BRDF lookup
  texture (replaces the analytic specular ambient).
- Shadow maps for directional, spot and point lights.
- Screen-space ambient occlusion.
- Automatic exposure from the frame's average luminance.
- Clustered or tiled light lists for many lights in the forward path; MSAA in
  forward.
- Clearcoat and anisotropy for Mechapunk's metals.
- Position rebuilt from depth, and normals packed into two channels, to shrink
  the G-buffer further.

## Risks

- **Visual change in every step from 2 on.** Pixel tests with literal
  expectations move; each step should replace literals with values derived
  from a CPU reference so the next step moves them less.
- **Mechapunk breaks in steps 4 and 5** (light and material APIs); each needs
  a matching game change ready when the engine change merges.
- **Driver differences.** Shader code must avoid relying on NaN or undefined
  behavior (see the `sqrt` fix in PR #75); every GL test runs on llvmpipe in
  CI and on a GPU locally.
