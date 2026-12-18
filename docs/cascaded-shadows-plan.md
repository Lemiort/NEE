# Cascaded Shadows Plan

Goal: cover the camera's whole depth range with the sun's shadow map without
giving up near-field detail — split the directional shadow into cascades,
each fitted to its slice of the camera frustum. Supersedes the v1 single-map
scheme of `docs/shadows-plan.md`, whose decision 2 deferred cascades on
purpose.

## Current state (surveyed 2026-12-17)

- One orthographic fit per directional light: `DirectionalLightShadowMatrix`
  (`include/LightShadowMatrices.hpp`) centres on the camera, covers its eight
  frustum corners and clamps every axis to `kShadowFitRadius` (50 m) —
  geometry beyond the clamp "falls off the map and casts no shadow".
- The demo camera has a 30° fov, near 0.1, far 1000 (`app/Main.hpp`): most
  of the visible depth range sits past the 50 m clamp and is unshadowed
  today.
- `ShadowPass` (`include/ShadowPass.hpp`, `src/ShadowPass.cpp`) renders one
  `ShadowMapFBO` per casting directional light, keyed by light index, and
  exposes the `DirectionalShadow{map, matrix}` bundle through
  `GetDirectionalMap`/`GetDirectionalMatrix`/`GetDirectionalShadow`;
  `GetResolution()` defaults to 4096².
- Deferred: `DirectionalLightPass` binds one `lightVP` and
  `shadowTexSampler` to `shaders/DSDirectionalLight.fsh`, whose
  `ShadowAttenuation()` wrapper in `shaders/shadow.glsl` delegates to the
  `ShadowAtten2D` core (slope and constant bias, 3×3 PCF).
- Forward: `ForwardPipeline::UpdateShadowArray` folds every map into one
  `GL_TEXTURE_2D_ARRAY`, directional layers `[0, kDirectionalShadowSlots)`
  (2 slots); `GatherForwardLights` (`src/ForwardLightBuffer.cpp`) writes the
  layer base into `shadowInfo.y`; `LightShadow()` in
  `shaders/fragmentShader.fsh` samples `forwardDirLightVP[source]` at that
  layer. `ShadowArrayDepth()` totals 2 + 2 + 12 = 16 layers at 4096².
- Tests: CPU matrix probes (`tests/LightShadowMatrixTests.cpp`), layer-base
  and define-consistency checks (`tests/GatherForwardLightsTests.cpp`), GPU
  shadow tests (`tests/OpenGLRenderTests.cpp`):
  `DirectionalShadowsDarkenWhatTheOccluderBlocks`,
  `DirectionalShadowShowsWhatTheCpuReferenceComputes`,
  `ForwardShadowsDarkenWhatTheOccluderBlocks`,
  `ForwardAndDeferredAgreeWithEveryShadowKind`.
- The debug view (`RenderMode::ShadowMap`, `DeferredPipeline::RenderShadowDebug`)
  shows the first usable 2D map — directional before spot.

## Design decisions

1. **Four cascades, camera-biased splits**: `kDirectionalShadowCascades = 4`
   in `LightShadowMatrices.hpp`. Cascade boundaries are fractions of the
   camera's view-space depth range (`Camera::GetZNear()`..`GetZFar()`): a
   constexpr ratios array `{0, 0.03, 0.1, 0.3, 1}` puts most texels near the
   camera — the demo camera (0.1..1000 m) splits at ≈ 0.1 / 30 / 100 / 300 /
   1000 m. Logarithmic splits are the fallback if the depth range changes.
2. **Per-cascade ortho fits, no world-radius clamp**: each cascade's box is
   the light-space AABB of the eight frustum corners between its two
   boundaries — `DirectionalLightShadowMatrix`'s corner fit factored into a
   slice helper. `kShadowFitRadius` and `kShadowNearClip` stay on the
   single-map path (its tests remain); cascades cover the full depth range,
   so distant geometry starts casting. A zero light direction still yields
   identity matrices.
3. **Texel snapping per cascade**: each frame every cascade's light-space
   box snaps to its texel grid — the box center shifts along the light
   camera's right and up axes by whole texel counts — so shadows do not
   shimmer while the camera moves. The snap lives in the matrix helper, so
   it is CPU-testable.
4. **One map per cascade in `ShadowPass`**: a casting directional light
   renders `kDirectionalShadowCascades` maps; `DirectionalShadow` carries
   arrays of maps and matrices, and the accessors take a cascade index.
   Spot and point lights are untouched. The debug view shows cascade 0 of
   the first directional light.
5. **Selection and cross-fade in `shadow.glsl`**: a cores-only helper maps
   view depth to a cascade pair and a blend weight from the splits
   parameter (the includer defines the cascade count, the
   `kShadowCubeMatrixCount` pattern). The includer samples the pair through
   the existing `ShadowAtten2D`/`ShadowAtten2DArray` cores and mixes by
   weight over a band around the boundary — default 15% of each
   neighbouring cascade's span. The existing cores stay untouched.
6. **View depth from a camera-forward uniform**: view depth is the distance
   along the camera's forward axis; the forward shader (which has
   `s_vCamPos` and `fPosition`) and the deferred directional pass (whose
   `fE` is the camera position, the fragment position comes from the
   G-buffer) each compute it from a world-space camera-forward uniform they
   gain.
7. **Forward array layout**: directional layers become
   `kDirectionalShadowSlots * kDirectionalShadowCascades` deep (8 at two
   slots), so `ShadowArrayDepth()` totals 8 + 2 + 12 = 22 layers.
   `GatherForwardLights` gives directional light `i` the base
   `i * kDirectionalShadowCascades`; the spot and point bases shift with
   it. `shadowInfo` keeps its meaning (y = the light's first cascade layer).
   `forwardDirLightVP` grows to `[kForwardDirShadowSlots *
kForwardDirShadowCascades]`; the shader keeps `kForwardDirShadowSlots 2`
   (light count) and adds `kForwardDirShadowCascades 4`. The array keeps
   its 4096² layers — one texture cannot mix layer sizes and the spot maps
   share it — at the cost of six more D24 layers and four times the sun's
   depth draws per frame.
8. **Bias stays global for now**: `kShadowConstantBias` and
   `kShadowSlopeBias` are in map-depth units, so one pair of constants
   covers different world distances in cascades with different depth
   ranges. Start shared; scale the bias by the cascade's depth range if the
   GPU tests show per-cascade acne or peter-panning.
9. Comments follow local style: English in C++ and in shaders.

## Subtasks (sequential; each must build clean and pass ctest)

- [x] **1. Cascade matrix math** — `LightShadowMatrices` gains
      `kDirectionalShadowCascades`, the split ratios and the frustum-slice fit
      helper; `DirectionalShadowCascadeMatrices(light, camera)` returns
      `std::array<glm::mat4, kDirectionalShadowCascades>` with texel snapping,
      and `DirectionalLightShadowMatrix` delegates to the slice helper
      unchanged. CPU tests: every cascade box holds its slice's corners, splits
      stay ordered inside `[near, far]`, snapped translations land on the texel
      grid.
- [x] **2. ShadowPass cascade maps** — render `kDirectionalShadowCascades`
      maps per casting directional light, bundle the arrays in
      `DirectionalShadow`, cascade-index the accessors, point
      `RenderShadowDebug` at cascade 0. The existing GPU shadow tests pass
      unchanged.
- [x] **3. Deferred cascade sampling** — the selection helper in
      `shadow.glsl`, `lightVP[kShadowCascadeCount]` plus splits and the
      camera-forward uniform in `DSDirectionalLight.fsh`, wiring in
      `DirectionalLightPass`. New GPU test: an occluder past the old 50 m clamp
      casts; `DirectionalShadowShowsWhatTheCpuReferenceComputes` mirrors the
      cascade math on the CPU.
- [x] **4. Forward cascades** — array depth and copy-loop stride,
      `ForwardShadowState` layout and `GatherForwardLights` layer bases,
      `forwardDirLightVP` `[2 × 4]`, `LightShadow()` selection and cross-fade.
      CPU tests: layer bases, array depth, define consistency
      (`kForwardDirShadowSlots`, `kForwardDirShadowCascades`). GPU tests:
      darkening and forward/deferred parity within 1.5%.
- [x] **5. Shimmer and blend tuning** — texel snapping verified on a camera
      orbit, boundary band width tuned, per-cascade bias if artifacts appear;
      full ctest green.
- [x] **6. Docs** — as-built notes into this plan, a pointer from
      `docs/shadows-plan.md` decision 2 to the cascade scheme.

## As built (branch `engine-cascaded-shadows`, 18 December 2026)

Subtasks 1–5 landed as `e0fc903`, `46eb979`, `80711e4`, `3cf1968` and
`92d4267`, stacked on the plan commit `9863a4a` (with the
shader-comment convention commit `7601203` between). The facts the code
now holds:

- `LightShadowMatrices` gained `kDirectionalShadowCascades` (4),
  `kShadowSplitRatios {0, 0.03, 0.1, 0.3, 1}` and
  `DirectionalShadowCascadeMatrices(light, camera, resolution)`:
  `FitFrustumSlice` fits each cascade's orthographic box to its slice's
  frustum corners, and `SnapAxisToTexelGrid` snaps in absolute
  light-space coordinates — the grid's zero sits at the light-space
  origin, the low edge falls to its grid line and the high edge rises to
  its, so the box keeps holding the slice — with the texel size the
  unsnapped span implies. `DirectionalLightShadowMatrix` delegates to the
  same slice helper, unchanged; `kShadowFitRadius` and `kShadowNearClip`
  stay on the single-map path.
- Each cascade's box reaches sun-side past its slice: an occluder always
  sits between its receiver and the sun, so it can lie behind the camera,
  outside every frustum corner, and a corner-fitted box drops it there —
  the receiver samples an empty texel and the shadow vanishes, most
  visibly when the camera nears the ground. The box therefore extends
  toward the sun by the slice's own light-space reach, doubling its depth
  range; the far edge needs none, no occluder sits beyond its receiver.
  `EveryCascadeBoxExtendsSunSidePastItsSlice` pins the extension on every
  cascade and sun direction; `NearTheGroundShadowsKeepTheirOccluders`
  replays the demo's sphere-and-ground chain at the heights where the
  symptom appeared. The doubled depth range doubles the world-space size
  of the global bias constants, so the eyeball pass tunes them against
  the extended ranges.
- Fit slices widen to cover the shader's fade bands: a receiver inside a
  band can lie past the minority cascade's plain slice, where that
  cascade reports fully lit and the blend dilutes the shadow away. The
  fit reproduces the band selection (`CascadeFitLowRatio` /
  `CascadeFitHighRatio`, ±0.15 of the neighbouring spans, clamped to the
  near/far range); `FadeBandReceiversStayInsideBothStraddlingCascades`
  samples every internal boundary's band at the demo's pose and fails
  without the widening. The pipelines keep uploading the plain splits:
  the shader needs them to compute its own bands.
- `ShadowPass` renders `kDirectionalShadowCascades` maps per casting
  directional light; `DirectionalShadow` carries the map and matrix
  arrays, `GetDirectionalMap`/`GetDirectionalMatrix` take the cascade
  index (out-of-range guards to 0 / identity) and `GetDirectionalShadow`
  hands out the bundle. `RenderShadowDebug` shows cascade 0.
- `shadow.glsl` gained the cores-only `ShadowCascadeSelection` (view
  depth and splits in; cascade pair and fade weight out) and
  `kShadowCascadeFadeFraction 0.15`; the includer defines
  `kShadowCascadeCount` (default 4), the `kShadowCubeMatrixCount`
  pattern. Both pipelines upload `shadowSplits` — the ratios against the
  camera's near/far — and a `cameraForward` uniform; view depth is the
  fragment's offset along that axis.
- Forward: directional light `i` owns layers `[i * 4, i * 4 + 4)`, spot
  and point bases shift after the directional block, `ShadowArrayDepth()`
  totals 8 + 2 + 12 = 22, and `forwardDirLightVP` grows to
  `[kForwardDirShadowSlots * kForwardDirShadowCascades]`; `LightShadow()`
  cross-fades the selected pair through `ShadowAtten2DArray`.
- Snap verification:
  `EveryCameraPoseSnapsCascadeEdgesOntoTheWorldTexelGrid` (eight orbit
  and translation poses keep every snapped edge on whole-texel counts of
  the one world grid) and
  `TranslatingTheCameraSlidesCascadeEdgesInWholeTexels` (sub-metre camera
  steps move each edge by whole texels), both in
  `tests/LightShadowMatrixTests.cpp`. The tolerance is 5e-2 of a texel
  against a measured 0.014-texel float round-trip noise floor; with the
  snap removed the tests fail 445/512 and 182/192 checks. The fade band
  stays at 0.15 and the bias stays global: both wait for a human eyeball
  pass on the running demo.
- GPU coverage: `DirectionalShadowReachesPastTheOldFitRadiusClamp` (an
  occluder past the old 50 m clamp casts), the cascade math mirrored on
  the CPU in `DirectionalShadowShowsWhatTheCpuReferenceComputes`, and
  `ForwardAndDeferredAgreeWithEveryShadowKind` at 1.5 % parity.

## As built (branch `engine-shadow-cascade-splits`, 18 December 2026)

Linear split fractions gave way to runtime-computed geometric depths:
`kShadowSplitRatios` is gone and `CascadeSplitDepths(nearZ, farZ)` returns
the `kDirectionalShadowCascades + 1` boundary view depths of a geometric
progression from the near to the far plane, `near * (far/near)^(i/4)`.
Linear fractions handed the closest cascade a slice a fixed fraction of
the far plane wide - 15 m of depth at a 500 m far plane - so the cascade
holding a close receiver was fitted to a box tens of metres across and
its shadow edges pixelised into ~8-10 px staircase steps. The geometric
progression ties each cascade's span to its distance instead;
`CloseReceiversKeepShadowStepsUnderThreePixels` pins the close-case step
at 4096² under three pixels (measured ~2.7 px, where linear gave ~7.9 px).

The rest of the scheme is unchanged, with two corrections to the notes
above: the fit helpers are `CascadeFitLowDepth` / `CascadeFitHighDepth`
and take the split depths (not ratios), and both pipelines upload the
split depths - not ratios against near/far - via `glUniform1fv`. The
shader's `ShadowCascadeSelection` already consumed boundary depths, so
`shaders/shadow.glsl` is untouched.

## Build / test commands (from AGENTS.md)

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```
