# PBR migration — session memory (NEE)

> Quick ramp-up context for a future agent session continuing NEE's physically
> based rendering (PBR) migration. The full plan and status are in
> `docs/pbr-plan.md`. This file is the working handoff — **step 5 is in
> progress**; read it top to bottom before touching anything.

_Last updated: 18 December 2026 (cascaded shadows implemented on branch
`engine-cascaded-shadows`; near-ground shadow loss fixed there — cascade
boxes now reach sun-side past their slices — then the fade-band fit
widened so band receivers stay inside both straddling cascades, and the
demo gained a `--cam`/`--shot` capture CLI; the shadows initiative is
done; step 5 engine change committed 14 December)._

## Project

NEE is a C++23 OpenGL 4.6 engine. CMake + Conan 2 (Ninja, Release),
GoogleTest, clang-tidy. Build/test commands are in `AGENTS.md`. It has a
deferred pipeline, a forward pipeline, a procedural sky, and bloom/tone-map
post-processing.

## Initiative

Migrate from Blinn-Phong to real PBR: glTF 2.0 metallic-roughness materials,
physical light units, physical camera exposure, identical in both pipelines.
Plan: `docs/pbr-plan.md`.

## State (14 December 2026)

- Steps 1–3 are **merged into `master`** (PRs #77, #78, #79, tail #80).
- Step 4 is **merged into `master`** through PR #81 (merge `03bcb87`):
  commits `c431c50` (t10), `ee41e37` (t11), `200d7fe` (t12), `4360cec` (t13
  demo), `9277e31` (GL tests), plus docs. 134/134 tests passed.
- **Step 5's engine change is committed on branch `engine-pbr-switch`**: remaining-work items 1–8 below are done,
  136/136 tests pass and the demo runs. Items 9–10 are done too: 2k
  forest-ground textures (`diff`, `nor_gl` and the packed `arm` map
  instead of separate `rough`/`AO` — `arm` is already glTF's occlusion
  .r / roughness .g / metal .b) and demo materials. Left: the Mechapunk
  change.
- Deviations from the plan below, made while implementing:
  - Spot range is the slant length `distance / cos(cutoff)`
    (`include/SpotLightCone.hpp`, `ConeOf`), not `distance * tan(cutoff)`;
    the deferred stencil cone is that long too. Otherwise forward and
    deferred differed by up to 15 %. Inner cone = `cos(0.8 * cutoff)`.
  - `uvScale` is a `vec4` (`.xy` used, default 1), because
    `SetVector` sends `vec4`s.
  - The forward varying is `Tangent` (as in the geometry pass), not
    `fT`/`fB`; the bitangent is rebuilt in the fragment shader. Tangents
    are not normalized in the vertex shader (zero tangents would give NaN).
  - Factors are material vectors: `baseColorFactor`,
    `metallicRoughnessFactor` (`.x` metal, `.y` roughness).
  - Emissive keeps `SetEmissiveColor`/`SetEmissiveTexture` (nits).
  - The G-buffer textures reach light materials through the private
    `Material::SetGBufferTexture` (friend `DeferredPipeline`), since
    `SetTexture` rejects units below 5.
  - `include/ShadowMapFBO.hpp`'s old enum is still used for its texture
    array, so it stays.
- Untracked and to be left alone: `.zed/`, `docs/particle-system.drawio`.
  Branch `vulkan-backend` and branches of PRs #49/#53 are kept.

## Step 5 — what is done (on disk, uncommitted)

The three deferred light shaders and two vertex shaders are rewritten:

- `shaders/DSPointLight.fsh`, `shaders/DSSpotLight.fsh`,
  `shaders/DSDirectionalLight.fsh` — full Cook-Torrance via
  `#include "pbr.glsl"`; G-buffer samplers hardwired to units 4–7; Russian
  comments preserved; UV reconstruction from `screenSpacePos` + discard
  guards; output `fColor0` only. Verified uniform contracts (the C++ side
  must match exactly):
  - Point: `pointLightColor`, `pointLightIntensity` (cd), `s_vPointLightPos`,
    `pointLightRadius`, `exposureScale`. Smooth `1-d^4` window at radius,
    inverse-square, denominator clamped at 1e-4.
  - Spot: `sLightPos`, `sLightDir`, `sLightCol`, `sLightIntensity` (cd),
    `sLightRadius`, `sLightInnerCos`, `sLightOuterCos`, `exposureScale`.
    Cone uses `smoothstep(outerCos, innerCos, beamCos)`.
  - Directional: `dirLightColor`, `dirLightIntensity` (lux),
    `dirLightDirection`, `exposureScale`.
  - All three read `gSampler4` (position), `gSampler5` (base color + AO in
    `.a`), `gSampler6` (normal), `gSampler7` (metal `.r`, roughness `.g`);
    discard empty pixels (zero normal) and degenerate viewer/light vectors.
- `shaders/vertexShader.vsh`, `shaders/DSGeometryPass.vsh` — world matrix is
  `instanceWorld` alone for instanced draws, `gWorld` otherwise (never
  `gWorld * instanceWorld`); `mRotate` is the normal matrix and applies to
  normals only; new `uvScale` (vec4, `.xy` used) uniform
  tiles UVs (`UV = s_vUV * uvScale.xy`).

## Step 5 — settled decisions (do not relitigate)

- **Branch**: `engine-pbr-switch` (step 5 moved there once PR #81 merged
  step 4). Step 5 is a single coordinated change; do not split.
- **BRDF**: reuse `shaders/pbr.glsl`, `include/Pbr.hpp`, `src/Pbr.cpp`
  unchanged. `PbrSurface(baseColor, metallic, roughness)`; roughness clamped
  to `[0.045, 1.0]` (`kMinPbrRoughness`); dielectric F0 = 0.04
  (`kDielectricReflectance`). Pixel tests derive expectations from
  `PbrReflectance(...)`, never literals.
- **G-buffer: five targets**, enum order POSITION, BASECOLOR, NORMAL,
  METALLIC_ROUGHNESS, EMISSIVE (replaces TEXCOORD/SPECULAR). Per-attachment
  formats (currently all `GL_RGBA32F` + `GL_LINEAR` in `src/GBuffer.cpp`
  lines 66–75):

  | Target             | Format            | Filter                  | Notes                                                                                                    |
  | ------------------ | ----------------- | ----------------------- | -------------------------------------------------------------------------------------------------------- |
  | POSITION           | `GL_RGBA32F`      | `GL_LINEAR`             | world position                                                                                           |
  | BASECOLOR          | `GL_SRGB8_ALPHA8` | `GL_LINEAR`             | needs `GL_FRAMEBUFFER_SRGB` **enabled around geometry-pass draws only**; sampling auto-decodes to linear |
  | NORMAL             | `GL_RGBA16F`      | `GL_LINEAR`             | raw storage, no encoding; filterable per GLES3/EGL so FBO stays complete                                 |
  | METALLIC_ROUGHNESS | `GL_RGBA8`        | `GL_NEAREST` acceptable | metal `.r`, roughness `.g`                                                                               |
  | EMISSIVE           | `GL_RGBA16F`      | `GL_LINEAR`             | pre-exposed, linear                                                                                      |

- Light target stays `RGBA16F` at index `m_textures.size()` (now 5).
  `CopyEmissiveToLight` is a straight blit (RGBA16F linear → RGBA16F
  linear; no sRGB conversion).
- `GL_FRAMEBUFFER_SRGB` does not affect non-sRGB attachments, so enabling
  it during the geometry pass only is safe for the other four targets.

- **Material sampler units** (hardwired in `Material`):
  unit 0 `colTexSampler`, 1 `normTexSampler`, 2 metallic-roughness sampler
  (rename `specTexSampler` → `metalRoughTexSampler`), 3 `shadowTexSampler`,
  4 `occlusionTexSampler` (hardwired), custom units 5 up to
  `GetEmissiveTextureUnit() - 1`, emissive at `max_texture_units - 1`
  (= 15 in the ownership tests' mocked 16-unit context).
- **`SetTexture` validation**: reject `num <= 4` (was `num <= 3`). The
  G-buffer recording path (`DeferredPipeline::BindGBufferTextures`, which
  records G-buffer textures into `texturesID[4..8]`) bypasses that rejection
  for unit 4 by writing `texturesID` directly or via a private helper.
- **Unit-4 conflict resolution**: unit 4 holds both the occlusion map
  (geometry materials) and the G-buffer position texture (light materials).
  `BindTextures()` binds unit 4 from `texturesID[4]` when non-zero (light
  materials record the G-buffer position there), otherwise from
  `occlusionMap` (geometry materials). `BindGBufferTextures` loops
  `GBUFFER_NUM_TEXTURES` (now 5) recording units 4..8.
- **Required default textures** (`Material` constructor, lines 30–40):
  `textures/checker.tga` (Srgb), `textures/normal_map.tga` (Linear),
  `textures/white.png` (Linear) — **drop `textures/specular.tga`** from the
  required set; `white.png` doubles as default occlusion and emissive map.
  Ownership tests run with `WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}`, render
  tests with `${CMAKE_BINARY_DIR}`.
- **Texture color spaces**: base color loaded `ColorSpace::Srgb` (stored
  `GL_SRGB8_ALPHA8`, sampling decodes); normal / metallic-roughness / AO
  loaded `ColorSpace::Linear`.
- **Geometry-pass emissive**: writes
  `texture(emissiveTexSampler, UV).rgb * emissiveColor * exposureScale` to
  the EMISSIVE attachment (RGBA16F, linear, pre-exposed).
- **Geometry pass outputs become 5** (locations 0–4): position,
  basecolor+AO in `.a`, bumped world normal, metal.roughness packed,
  pre-exposed emissive. `uvScale` arrives as a material vector.
- **Uniform contract for `Material::Use`**: the ownership tests mock only
  `glProgramUniform1i/1f/3f` and `Shader::SetMaterialVectors`. New vec4
  uniforms (e.g. `uvScale`, base-color factor) must go through
  `Material::SetVector` (the vec4 mechanism). `Material::Use()` calls
  `shaderProgram->SetMaterialVectors(vectors_)` (Shader.cpp line 547,
  `glProgramUniform4fv`); unset vectors are reset to linked defaults
  (Shader.cpp lines 562–570), so any new uniform with a non-default value
  must either be registered at link time or set per material.
- **Forward rewrite**: replace the `FirstLit` template and per-kind uniform
  members with a **storage-buffer (SSBO) array** of lights consumed by both
  forward shaders; CPU-side filtering replaces the `HasDirection` guard.
  The `gLightVC` uniform setup in `ForwardPipeline` is dead code — remove it.
  There is **no existing SSBO pattern** in the codebase; create
  `include/ForwardLightBuffer.hpp` + `src/ForwardLightBuffer.cpp`.
- **Spot cone**: `SpotLight` has one `cutoff` angle in degrees
  (`GetCutoff()`); derive inner/outer cosines CPU-side; the spot window
  radius is `distance * tan(cutoff)` in `DeferredPipeline`
  (`PointLight::GetRadius()` already exists; stencil volume transform
  already computes the same radius at line 57).
- **Light API** (verified in `include/Light.hpp`):
  `DirectionalLight::GetDirection/GetIlluminance/GetColor`;
  `PointLight::GetRadius/GetIntensity/GetColor`;
  `SpotLight::GetPos/GetDirection/GetTarget/GetCutoff/GetIntensity/GetColor`;
  `SetColorValue` is protected — pipelines only read color/intensity.
- **Old radius formula** (`src/Light.cpp` `CalculateLightRadius`):
  `((8.0F * sqrt(length(tint)) * intensity) + 1.0F) / 2.0F`.
- **Transform convention**: `mRotate` uniform = `NormalMatrix`
  (inverse-scale rotation), normals only. `Mesh::Draw` (line 108) sets
  `mRotate`/`gWorld`, instance attributes, then `material.UseWithShader(...)`
  or `material.Use(...)` (lines 116/118) and
  `glUniform1i(bindings.instanced, instanceBuffer != 0)` (line 119).
- **Exposure**: `ExposureScale(camera) = 2^(-EV100)` pre-scales each deferred
  light, emissive, the forward sum and the sky. Demo: 100,000 lx sun,
  800 lm room lamp, 100 lm accent, 1000 cd spot, EV100 14.
- **Occlusion**: stored in base-color `.a` only; it affects background/ambient
  light (step 6), not direct light — the light shaders say so in comments.
- **Mechapunk** breaks in steps 4 and 5 (light/material APIs); it consumes
  NEE as a submodule pinned at `a746b89`, so nothing breaks until the pin is
  bumped. The bump must be coordinated/prepared but **not applied without
  confirmation**. Do not touch the sibling repository without asking.
- **PowerShell** on this system does not accept `&&`; use `;`.

## Step 5 — remaining work (in order)

1. **Rewrite `shaders/DSGeometryPass.fsh`**: reduce 6 outputs to 5 (drop
   texCoord; repurpose the specular slot for packed metal.roughness); write
   PBR data with Russian comments — base color sRGB-decoded by the sampler
   into `.rgb` + AO in `.a`; packed metal/roughness; pre-exposed emissive;
   add `occlusionTexSampler` at unit 4. Current file is still the
   Blinn-Phong-era 6-output version.
2. **Redesign the G-buffer** (`include/GBuffer.hpp`, `src/GBuffer.cpp`):
   five targets with the per-attachment formats/filters above; update the
   enum (drop TEXCOORD/SPECULAR, add BASECOLOR/METALLIC_ROUGHNESS), draw
   buffers, and keep `CopyEmissiveToLight` working. Note:
   `include/ShadowMapFBO.hpp` lines 25–29 also contain a stale
   `GBUFFER_TEXTURE_TYPE` enum (POSITION/DIFFUSE/NORMAL/TEXCOORD) — check
   whether it is dead code and clean it up if so.
3. **Enable `GL_FRAMEBUFFER_SRGB` around geometry-pass draws only**
   (`DeferredPipeline::GeometryPass`, line 147; enable before the draw loop,
   disable after).
4. **Material glTF API** (`include/Material.hpp`, `src/Material.cpp`):
   `SetBaseColor`, `SetBaseColorTexture`, `SetMetallicRoughnessTexture`,
   `SetMetallic`, `SetRoughness`, `SetOcclusionTexture`, `SetNormalTexture`,
   `SetEmissive`; remove `SetSpecularTexture` and the specular map outright;
   hardwire `occlusionTexSampler` to unit 4; shift custom units to
   5..emissive-1; fix required defaults (drop `specular.tga`); add
   metallic/roughness factor uniforms (via `SetVector` or dedicated
   uniforms — watch the mocked-uniform constraint); update `SetTexture`
   validation to reject `num <= 4`; rework `BindTextures()` per the
   unit-4 conflict resolution above. Current validation is at lines
   148–161 (`num <= 3`), `BindTextures` at lines 70–81, `UseWithShader` at
   line 93 (it re-queries sampler locations per draw — keep in sync).
5. **Deferred uniform plumbing** (`src/DeferredPipeline.cpp`): send
   `pointLightRadius` in `PointLightPass` (line 254, currently missing);
   replace `sLightCutoff` with `sLightRadius`, `sLightInnerCos`,
   `sLightOuterCos` in `SpotLightPass` (lines 314–315). `BindGBufferTextures`
   (line 248) already loops `GBUFFER_NUM_TEXTURES` and adapts by itself.
6. **Forward rewrite**: create `include/ForwardLightBuffer.hpp` (+ src) with
   an SSBO light array; update `src/ForwardPipeline.cpp` (constructor lines
   36–58 queries per-kind uniforms; `PrepareLighting` lines 108–187 uses
   `FirstLit`) and `include/ForwardPipeline.hpp` (uniform members lines
   48–62); rewrite `shaders/fragmentShader.fsh` (currently old Blinn-Phong
   with `fL`/`pL`/`sR` varyings and `dLightCol`/`pLightCol`/`sLightCol`
   uniforms) to Cook-Torrance over storage-buffer lights — keep the
   `opacity` output, emissive handling, and TBN from `fN`/`fT`/`fB`. Remove
   dead `gLightVC` setup.
7. **Debug views / RenderMode**: `include/RenderMode.hpp` (enum lines 8–16,
   `kRenderModes` lines 23–32 — replace `TextureCoordinateBuffer` /
   `DiffuseBuffer` naming, add `MetallicRoughnessBuffer`);
   `include/GBufferDebugPass.hpp` + `src/GBufferDebugPass.cpp` (view→texture
   mapping lines 13–27 — replace `TextureCoordinates` with
   `MetallicRoughness`); `app/main.cpp` switch at lines 298–313.
8. **Tests**:
   - `tests/MaterialTextureOwnershipTests.cpp`: mocks return 16 texture units
     (`glGetIntegerv`), so emissive unit = 15 and custom units become 5..14.
     Shift the tests at units 4/5 to 5/6 (lines 81–82, 102, 119, 136); unit-15
     rejection stays; update `SetTexture` validation expectations
     (`num <= 4` rejected).
   - `tests/OpenGLRenderTests.cpp`: asset loader list (lines 184–186) drops
     `textures/specular.tga`; `PassShaderPreservesPerInstanceSurfaceMaterials`
     (~line 573; its inline shader at line 592 declares `specTexSampler`,
     line 597 reads it, line 617 calls `SetSpecularTexture`) — rename to
     `metalRoughTexSampler` / new API; pixel tests (line 1677+,
     `SetSpecularTexture` at line 1688, `pow(..., 300.0F)` Blinn-Phong
     expectation) — rewrite for Cook-Torrance with expectations derived from
     `PbrReflectance`; `SrgbTexelShowsAsTheSameValue` and
     `SwitchedOffLightsLeaveTransparentMeshesFinite` (line 1642) affected by
     the forward rewrite; parity tests for forward-vs-deferred with lights;
     keep `PbrShaderComputesWhatPbrReflectanceComputes` (line 1289) in sync
     if `pbr.glsl`/`Pbr.cpp` are ever touched (they should not be).
9. **Textures**: download Poly Haven `forrest_ground_01` (CC0) into
   `textures/`: `diff`, `nor_gl`, `rough`, `AO` at 2k/4k/8k from
   `https://dl.polyhaven.org/file/ph-assets/Textures/jpg/{res}/forrest_ground_01/forrest_ground_01_{type}_{res}.jpg`
   (API validated; all four types exist at all three resolutions).
10. **Demo scene** (`app/main.cpp`): distinct PBR materials for ground,
    spheres and teapot; UV tiling on the 30×30 m ground via the material's
    `uvScale` vector (`SetVector("uvScale", ...)`); `InitScene` at line 432+,
    demo scene at lines 449–615, `SetEmissiveColor` at line 592.
11. **Build + test + iterate**: `cmake --build build/build/Release`;
    `ctest --test-dir build/build/Release --output-on-failure`; executable
    `build/build/Release/NEE.exe`. Expect a fix-iterate cycle on the pixel
    tests. Capture screenshots of deferred + forward + debug views.
12. **Docs on completion**: update `docs/pbr-plan.md` (step 5 checkboxes)
    and this file.

## Gotchas

- **Mechapunk** (the game) breaks in steps 4 and 5 (light and material APIs);
  each needs a matching game change ready when the engine change merges. It
  consumes NEE as a submodule pinned at `a746b89`, so API changes do not
  touch it until the pin is bumped — coordinate the bump with step 5. The
  step 4 breakage, surveyed 14 December 2026: in `app/CityLights.cpp`,
  `app/GameRenderer.cpp` and `app/BuildingLab.cpp`, `DirectionalLight` and
  `SpotLight` gain an intensity argument (compile error), `PointLight` takes
  `LuminousIntensity` with an explicit constructor so a bare float no longer
  converts (compile error), and `kExposure = 1.0F` (GameRenderer.cpp)
  silently doubles in brightness once the tonemap shader switched to
  `pow(2, exposure)` — not a compile error, so watch for it. Mechapunk also
  has uncommitted WIP in `docs/tasks/S6-inside-view.md`; do not touch the
  sibling repository without asking.
- **Mechapunk step 5 breakage beyond compile errors** (found in review of
  PR #82): `InteriorWindowLook.cpp` binds its room atlas with
  `SetTexture(atlas_, kAtlasUnit)` at unit 4, now the occlusion map, and
  `SetTexture` throws `std::out_of_range` below unit 5. Move the atlas to
  unit 5 and read it as `gSampler5` in `InteriorWindow.fsh`. That shader
  also writes the old six-target G-buffer: specular in `fColor4` now lands
  in the emissive target (windows would glow). Rewrite its outputs to the
  five-target layout (base color + AO, normal, metal/rough in `fColor3`,
  emissive in `fColor4`) and use the material vectors `baseColorFactor` /
  `metallicRoughnessFactor`.
- Never rely on NaN/UB in shaders: clamp before `sqrt`, wrap sqrt arguments
  in `max(..., 0.0)`. GL tests run on llvmpipe in CI and on a GPU locally.
- Pixel tests with literal expectations move at every step; derive them from
  the CPU reference instead of literals.
- Sunlit values overflow the `RGBA16F` light target (max 65504), so light,
  emissive and sky shaders must pre-expose.
- **User-defined literals and dots**: a numeric literal followed by `.` lexes
  as one pp-number, so `400_cd.Get()` is parsed as suffix `_cd.Get`. Put
  parentheses around the literal before a member access: `(400_cd).Get()`.
  clang and GCC are both correct here (standard pp-number maximal munch).
- The main tree's `CMakeUserPresets.json` once had three Conan includes, two
  of which both defined `conan-release` ("Duplicate preset" configure error).
  Fixed on 14 December 2026 by dropping the
  `build/vulkan/build/Release/generators/CMakePresets.json` include (the file
  is ignored by Git). A future `conan install` may rewrite it and bring the
  duplicate back; the fix is documented in `AGENTS.md`.
- Shader comments are English (the house switched from Russian on
  18 December 2026); preserve existing comments.

## How the work is executed

Scoped task prompts go to a coding agent; each carried an exact file list
("no others"), exact formulas/API, exact tests with tolerances, and "do not
run cmake, the build, or Git". The orchestrating session reviews, builds,
runs `ctest`, and commits. Every shader formula gets a C++ twin and a GL
pixel-agreement test. One step per stacked branch, one PR per step.

## Where the raw history went

The 13 December session's raw artifacts (task prompts, agent transcripts,
commit messages, PR bodies) were recovered from a temp scratchpad
(`...\Temp\claude\s\344348020882\scratchpad`), consolidated into
`docs/pbr-plan.md`, and the copies under `docs/pbr-history/` were deleted on
14 December 2026 at the user's request. Everything worth keeping is in the
plan; treat the temp scratchpad as gone.

## Shadows initiative — state (17 December 2026)

> Shadow-casting for scene lights (plan: `docs/shadows-plan.md`). **Done —
> all seven subtasks complete on disk, uncommitted; 184/184 tests pass.**
> Subtask 7: CPU reference pixel test
> `DirectionalShadowShowsWhatTheCpuReferenceComputes` (the darkening test's
> scene; both pixels sit far enough from the shadow's edge that
> shadow.glsl's 3×3 PCF resolves wholly to 0 or 1 — blocked reads the zero
> emissive blit, open reads `PbrReflectance` over the 4-lux sun, 0.44 % off
> the render); app wiring verified by inspection (the sun is a
> `DirectionalLight` with shadows on by default, point/spot ship off, both
> pipelines run the shadow pass every frame — no `app/` change); stale
> subtask references swept (one fixed in `LightShadowMatrices.hpp`; the
> `spdlog::info` lines in the FBO files match the GBuffer convention and
> stayed).

As built (details in `docs/shadows-plan.md`, revised decision 7):

- `ForwardLightData` grew a fifth vec4 `shadowInfo` (flag, array layer,
  source index, point face-matrix base) → `static_assert` 5×vec4 = 80
  bytes. The light-space matrices ride uniform arrays set once per frame in
  `ForwardPipeline::PrepareLighting` (`forwardDirLightVP[2]`,
  `forwardSpotLightVP[2]`, `forwardCubeLightVP[12]`).
- All shadow maps fold into one `GL_TEXTURE_2D_ARRAY` (4096²,
  `ShadowPass::GetResolution()`) on texture unit 3, refreshed per frame via
  `glCopyImageSubData`. Unit 3 is the only unit that survives
  `Material::Use()`'s per-draw rebinding with a sampler type of its own:
  `BindTextures()` binds 2D targets only and cannot displace a 2D_ARRAY
  binding. Layout: directional layers `[0,2)`, spot layers `[2,4)`, six
  layers per point slot after; the 1024² cube faces land in each layer's
  corner, the layers pre-fill to depth 1.0, the shader scales face UVs by
  `shadowFaceScale = 0.25`.
- Slot caps: 2 directional, 2 spot, 2 point
  (`ForwardPipeline::k*ShadowSlots`); overflow renders unshadowed, logged
  once per kind.
- Standalone `ForwardPipeline::Render` owns a lazy internal `ShadowPass`;
  `RenderTransparent(scene, const ShadowPass&)` takes the maps
  from the caller (the deferred path passes its own).
- `shadow.glsl` refactored: four parameterized cores (2D, 2D-array, cube,
  cube-array) behind `kShadowCoresOnly`; the existing wrappers delegate
  unchanged, so the deferred shadow tests stay bit-identical.
- Tests: `tests/GatherForwardLightsTests.cpp` (9 CPU tests) plus three GPU
  tests in `tests/OpenGLRenderTests.cpp` (forward directional shadows,
  texture-unit survival, forward/deferred parity with spot + point
  shadows). The forward/deferred parity tolerance tightened from 3 % to
  1.5 % now that forward shadows exist.

Gotchas found while building it:

- `glClearTexImage` with `(GL_DEPTH_COMPONENT, GL_FLOAT)` fails on NVIDIA
  driver 621.47; initialize depth layers with per-layer
  `glTextureSubImage3D` uploads of `0xFFFFFF` (24-bit depth 1.0).
- `PointLight`/`SpotLight` are move-only: no `std::vector<T>{...}`
  initializer lists in tests; use `push_back`/`emplace_back` or factory
  lambdas (the existing shadow tests' pattern).
- This glm build has no `.xyz` swizzle on `vec4`: use
  `glm::vec3(v.x, v.y, v.z)`.
- `-Wdangling-assignment-gsl` catches assigning spans from temporary
  vectors; name the vector first, then assign its span.
- A material's constant emissive term dilutes red-channel shadow ratios:
  check shadow darkening on a channel the emissive does not touch.

## Cascaded shadows — state (18 December 2026)

> The directional light's shadow splits into four cascades of the camera's
> depth range (plan: `docs/cascaded-shadows-plan.md`). **All six subtasks
> are committed on branch `engine-cascaded-shadows` — `e0fc903` (matrix
> math), `46eb979` (per-cascade maps), `80711e4` (deferred sampling),
> `3cf1968` (forward cascades), `7601203` (English shader comments),
> `92d4267` (snap verification) — stacked on the plan commit `9863a4a`
> (PR #85, merged 18 December); 185/185 tests pass.** The branch is pushed
> as draft PR #86 against `master`.

As built (details in the plan's as-built section):

- `DirectionalShadowCascadeMatrices(light, camera, resolution)` fits each
  cascade's ortho box to its frustum slice and snaps the edges outward
  onto the texel grid anchored at the light-space origin, so a static
  world point keeps its texel while the camera moves. The single-map path
  keeps `kShadowFitRadius` for its own tests.
- `ShadowPass` renders four maps per casting directional light;
  `DirectionalShadow` carries the arrays and the accessors take the
  cascade index. `shadow.glsl` gained `ShadowCascadeSelection` and
  `kShadowCascadeFadeFraction 0.15`; both pipelines upload
  `shadowSplits` and a `cameraForward` uniform for the view depth.
- Forward directional layers are `[i * 4, i * 4 + 4)`;
  `ShadowArrayDepth()` is 22 (8 + 2 + 12); `forwardDirLightVP` is
  `[2 × 4]`.
- Subtask 5 pinned the snap with two CPU tests (orbit poses, translation
  steps; tolerance 5e-2 texel against a measured 0.014-texel round-trip
  noise floor; removing the snap fails them decisively). The fade band stays at
  0.15 and the bias stays global — both wait for a human eyeball pass on
  the running demo.
- Follow-ups on the same branch (18 December): the near-ground shadow loss
  fix (`70b3a27`, boxes reach sun-side past their slices), then the
  fade-band widening — each cascade's fit slice covers the shader's ±0.15
  bands around its splits, so receivers inside a band stay inside both
  straddling cascades (`FadeBandReceiversStayInsideBothStraddlingCascades`;
  GPU before/after at the demo's fitted pose shows the diluted band
  darken while the static scene stays pixel-identical elsewhere). The demo
  gained capture tooling: `--cam x,y,z,yaw,pitch` starts at a pose
  (keeping the scene's EV100 exposure) and `--shot [path]` saves a
  screenshot a few frames after init, then exits.
