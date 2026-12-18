# Light Shadows Plan

Goal: shadow-casting for scene lights with a per-light on/off switch.
**Default: shadows ON for `DirectionalLight` only; OFF for `PointLight` and
`SpotLight`** (both can be enabled individually).

## Current state (surveyed 2026-12-17)

- All light classes live in `include/Light.hpp` (+ `src/Light.cpp`):
  `Light` (color), `DirectionalLight : Light`,
  `PointLight : Light, Transformable`,
  `SpotLight : DirectionalLight, Transformable` ← note the inheritance: a
  shadow default set in `DirectionalLight` constructors would leak into
  `SpotLight` unless `SpotLight` overrides it.
- Rendering is deferred (`src/DeferredPipeline.cpp`): geometry pass writes a
  G-buffer (5 targets + depth texture, `GBuffer::GetDepthTexture()`), then
  per-light fullscreen/volume passes read the G-buffer at texture units 4..8
  and additively blend `PbrReflectance(...) * color * illuminance` into the
  light target (`shaders/DSDirectionalLight.fsh`, `DSPointLight.fsh`,
  `DSSpotLight.fsh`; shared BRDF in `shaders/pbr.glsl` via the `#include`
  mechanism).
- `ForwardPipeline` lights opaque+transparent objects from an SSBO of
  `ForwardLightData` (std430, `include/ForwardLightBuffer.hpp`, shader struct
  in `shaders/fragmentShader.fsh`, `static_assert(sizeof == 4*vec4)`).
- `ShadowMapFBO` (`include/ShadowMapFBO.hpp`, `src/ShadowMapFBO.cpp`) is a
  vestigial scaffold: depth texture + four unused RGBA32F color attachments,
  referenced only by tests. `Material` already reserves texture unit 3 for a
  shadow map (`shadowMap`, `SetShadowTexture`, `shadowSamplerID`).
- Light geometry in the demo: `app/main.cpp` creates the sun with the
  parameterized `DirectionalLight(...)` ctor, plus 2 point lights and 1 spot.
- Tests: GoogleTest, registered via `nee_add_test(target source)` in
  `tests/CMakeLists.txt`. Pixel-level GPU tests live in
  `tests/OpenGLRenderTests.cpp`.

## Design decisions

1. **Toggle API on the `Light` base**: `SetShadowsEnabled(bool)` /
   `AreShadowsEnabled()`, member defaults to `false`; `DirectionalLight`
   constructors enable it, `SpotLight` constructors explicitly disable it
   (inheritance hazard above), `PointLight` leaves it off.
2. **One shadow map per shadow-casting light**, rendered per frame from the
   light's viewpoint (no cascade/stabilization scheme in v1; the directional
   map is refit around the camera each frame). The directional light has
   since moved to a cascade scheme — `docs/cascaded-shadows-plan.md` —
   while spot and point stayed single-map.
   - Directional: orthographic light camera, fitted to the camera frustum
     clipped to a configurable world radius (~50 m default).
   - Spot: perspective light camera, fov = outer cone angle, far = light
     range.
   - Point: cube map, 6 depth renders (90° perspective each face).
3. **Depth-only shadow pass** reusing `MeshInstanceRenderer` and the same
   vertex attributes as `DSGeometryPass.vsh` (`s_vPosition`, `instanceWorld`,
   `instanceRotation`, `instanced`), with a minimal depth-only shader.
4. **Shared `shaders/shadow.glsl`** include: world→light-space transform,
   3×3 PCF, border/outside-map handling (outside = lit), slope+constant
   depth bias to fight acne/peter-panning. Cube variant for point lights.
5. **Deferred light passes** multiply the PCF shadow term into their
   `illuminance` before the BRDF (shadow affects only the direct light of
   that lamp, never ambient/emissive — matches the existing comment policy
   that occlusion touches only sky light).
6. **Shadow sampler unit**: unit 3 during light passes (free there: light
   materials carry no material textures; matches `Material`'s documented
   fixed-unit layout). Light passes bind the texture directly.
7. **Forward pipeline** (revised when subtask 6 was built): extend
   `ForwardLightData` (std430) with a fifth vec4 `shadowInfo` — x the shadow
   flag, y the shadow array's first layer, z the light's index within its
   kind (the key ShadowPass stores maps under, kept across drops), w a point
   light's face-matrix base (six times its slot); the `static_assert` is now
   5×vec4 = 80 bytes. The light-space matrices do not fit the std430 vec4s,
   so they ride uniform arrays set once per frame in
   `ForwardPipeline::PrepareLighting`: `forwardDirLightVP[2]`,
   `forwardSpotLightVP[2]`, `forwardCubeLightVP[12]` (the last sized by
   `kShadowCubeMatrixCount = 6 * kForwardPointShadowSlots`).
   All shadow maps fold into **one `GL_TEXTURE_2D_ARRAY`** on **unit 3** —
   the only unit that survives `Material::Use()`'s per-draw rebinding with
   a sampler type of its own: `Material::BindTextures()` binds 2D targets
   via `glBindTextures`, which cannot displace a 2D_ARRAY binding. Layout:
   directional layers `[0, kDirectionalShadowSlots)`, spot layers next,
   then six layers per point-light slot. The array runs at
   `ShadowPass::GetResolution()` (4096²); the 1024² cube faces land in
   each layer's corner sub-box, the layers pre-fill to depth 1.0, and the
   shader scales face UVs by `shadowFaceScale` (0.25). Refreshed per frame
   with `glCopyImageSubData`. **Caps**: 2 directional, 2 spot, 2 point
   slots per frame (`ForwardPipeline::k*ShadowSlots`); lights past a
   kind's cap render unshadowed and the pipeline logs the overflow once
   per kind. Standalone `ForwardPipeline::Render` owns a lazy internal
   `ShadowPass`; `RenderTransparent` gained a `const ShadowPass&`
   parameter (the deferred path passes its own). `shadow.glsl` refactored
   backward-compatibly: four parameterized cores (2D, 2D-array, cube,
   cube-array) behind a new `kShadowCoresOnly` guard, the existing
   wrappers delegating unchanged — the deferred shadow tests stay
   bit-identical. Driver note: `glClearTexImage` with
   `(GL_DEPTH_COMPONENT, GL_FLOAT)` fails on NVIDIA 621.47; layers
   initialize through per-layer `glTextureSubImage3D` uploads of
   `0xFFFFFF` (depth 1.0).
8. Comments follow local style: English in C++ and in shaders.

## Subtasks (sequential; each must build clean and pass ctest)

- [x] **1. Shadow toggle API** — `Light` base gets the flag + accessors;
      per-type defaults per decision 1; unit tests (new
      `tests/LightShadowTests.cpp` + `nee_add_test` registration).
- [x] **2. Shadow map infrastructure** — rework `ShadowMapFBO` into a clean
      depth-only map (drop the vestigial color attachments; keep/update its test
      usage), new `ShadowPass` class owning the depth-only shader
      (`shaders/shadowDepth.vsh`), light-camera matrix helpers (ortho fit /
      spot perspective / cube faces), CPU-testable matrix math. No visual change
      yet.
- [x] **3. Directional shadows (deferred, default ON)** — wire `ShadowPass`
      into `DeferredPipeline::Render` before the light passes; add
      `shaders/shadow.glsl` (PCF + bias); `DSDirectionalLight.fsh` samples the
      map and multiplies `illuminance`; uniforms (`lightVP`, sampler) set in
      `DirectionalLightPass`. GPU pixel test
      `DirectionalShadowsDarkenWhatTheOccluderBlocks` derives its expectations
      from the shadows-on/off renders of one scene; subtask 7 added
      `DirectionalShadowShowsWhatTheCpuReferenceComputes` on top with absolute
      expectations mirrored from the shader math on the CPU.
- [x] **4. Spot shadows (deferred, default OFF)** — perspective light
      camera; `DSSpotLight.fsh` shadow sampling; pass uniforms. GPU pixel test
      `SpotShadowsDarkenWhatTheOccluderBlocks` mirrors the directional test's
      shadows-on/off method; the existing bias in `shadow.glsl` proved enough
      for spots, so it stayed untouched.
- [x] **5. Point shadows (deferred, default OFF)** — `CubeShadowMapFBO`
      (6 depth faces, 1024 texels a face by default); `ShadowPass` renders the
      faces through `PointLightCubeMatrices`; cube PCF in `shadow.glsl`
      (query-direction reconstruction — `texelFetch` cannot access cube maps);
      `DSPointLight.fsh` sampling.
- [x] **6. Forward pipeline shadows** — extend `ForwardLightData` +
      `GatherForwardLights` (std430 layout, update `static_assert`), fold every
      shadow map into one `GL_TEXTURE_2D_ARRAY` on unit 3, per-light sampling in
      `fragmentShader.fsh` — the as-built design is in revised decision 7. CPU
      tests in `tests/GatherForwardLightsTests.cpp` (shadow metadata,
      drop-alignment with the ShadowPass skips, slot caps, short spans); GPU
      tests `ForwardShadowsDarkenWhatTheOccluderBlocks`,
      `ForwardShadowsSurviveEveryMaterialTextureUnit` and
      `ForwardAndDeferredAgreeWithEveryShadowKind` — the last tightens the
      forward/deferred parity tolerance from 3 % to 1.5 % now that forward
      shadows exist.
- [x] **7. Integration, tests, docs** — demo wiring verified by inspection
      (the app creates the sun as a `DirectionalLight`, whose shadows default
      on; point and spot lights ship off; both pipelines run the shadow pass
      every frame — no `app/` change needed), CPU reference pixel test
      `DirectionalShadowShowsWhatTheCpuReferenceComputes` per
      `OpenGLRenderTests.cpp` conventions (expectations from the shader math
      mirrored on the CPU, not literals), `PBR-MEMORY.md` / docs updated, full
      build + ctest green.
- [x] **8. Shadow debug view** — a `RenderMode::ShadowMap` step appended
      to `kRenderModes`, so the F5 cycle and the demo's render-mode combo pick
      it up; `DeferredPipeline::RenderShadowDebug` shows the scene from the
      camera with pure lighting — every cascade its own colour, the fade
      bands cross-fading the straddling pair, shadows black — reading the
      G-buffer and the directional cascades via `shaders/shadowDebug.fsh` on
      `shaders/fullscreen.vsh`.

## Build / test commands (from AGENTS.md)

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```
