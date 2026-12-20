# Screen Space Reflections Plan

Goal: the city's glass towers and its rain-wet streets reflect their
surroundings — other towers, street lamps, emissive signs, the sky — via a
screen-space ray march over the deferred G-buffer, with the analytic sky as
the fallback wherever the march finds nothing on screen. The consumer is
Mechapunk: procedurally generated towers whose glass panes and (while it
rains) roughness-dropped streets are the showcase.

## Current state (surveyed 2026-12-18)

- The deferred pipeline's pass order (`src/DeferredPipeline.cpp:140-177`):
  geometry pass, then stencil plus point/spot light passes, then directional
  light passes, then the sky and skybox, then transparent meshes, then
  present. Light accumulates into one RGBA16F target
  (`GBuffer::GetLightTexture`), seeded with the geometry pass's emissive by
  `CopyEmissiveToLight`, so every light pass adds on top of it.
- The G-buffer (`include/GBuffer.hpp`) already holds everything a screen-space
  technique needs: world position (RGBA32F), linear base colour with ambient
  occlusion in `.a` (SRGB8_ALPHA8), world normal (RGBA16F), metallic `.r` /
  roughness `.g` (RGBA8), pre-exposed emissive (RGBA16F), and the depth
  texture.
- The PBR BRDF (`shaders/pbr.glsl`) lights direct lights only. Master has no
  environment specular term at all: glass reflects nothing today.
- PR #84 (`engine-sky-ambient`, draft) adds sky ambient: SH irradiance
  integrated from `SkyRadiance` plus the Karis analytic environment BRDF,
  through a full-screen `DSAmbient.fsh` pass in the deferred pipeline
  (optional via `DeferredPipelineResources::ambientShader`). It is sky-only
  light — its reflections contain no tower silhouettes.
- `SkyRadiance(sky, direction)` (`include/Sky.hpp`) computes atmosphere
  radiance on the CPU (`src/Sky.cpp`); its GLSL twin lives inside
  `shaders/sky.fsh` (`Scatter`, `Gradient`, `Disc`, `Star` plus the ~20
  atmosphere uniforms), kept in step with the CPU by hand. Shared GLSL chunks
  already exist and are resolved by `Shader`: `pbr.glsl`, `shadow.glsl`.
  Shaders are `#version 460 core`.
- `PostProcess::GetSky()` (`include/PostProcess.hpp:63`) returns the current
  `SkySettings`, so a reflection pass can read the same sky the sky pass
  draws from.
- Mechapunk (downstream app, separate repository) is already staged for this:
  `MaterialPalette::SetWetness` drives a `wetness` uniform, and
  `assets/shaders/Textured.fsh:75-81` darkens sky-facing surfaces as it
  rains and drops their roughness toward 0.2
  (`roughness = mix(roughness, min(roughness, 0.2), wet)`), written
  straight into the G-buffer's metallic/roughness target. Weather's rain
  (0-100) feeds it. The glass panes are opaque from outside with window
  textures; rain particles draw in the transparent pass.
- Tests: GoogleTest with `nee_add_test`; GL tests render to off-screen
  targets and compare channels against C++ references (the pattern of
  `PbrShaderComputesWhatPbrReflectanceComputes`).

## Design decisions

1. **Deferred pipeline only, v1.** SSR needs position, normal, roughness and
   depth from the G-buffer; the forward pipeline has none. Mechapunk's city
   draws deferred, and the forward pipeline keeps whatever ambient it has.
   Forward support waits for a second consumer that needs it.
2. **Reflect what is already lit.** The G-buffer stores no lighting, so the
   march cannot re-light a hit surface from scratch. Instead the ray marches
   in world space (position texture, reprojected per step through the
   inverse view-projection), and on a depth hit the pass samples the light
   accumulation target at the hit pixel: the hit surface exactly as it
   appears on screen, sunlit, lamp-lit and emissive included. Consequence:
   reflections show the city as rendered, not an approximation of it.
3. **A scratch target, never a feedback loop.** The march samples the light
   target while the pass must write, and reading a texture bound as the draw
   buffer is undefined. SSR renders its result into a half-float scratch
   target it owns (sized with the G-buffer), then one additive full-screen
   blend folds it into the light target. The pass runs after the last light
   pass and before `DrawSky`, so sky still overwrites its own pixels and the
   transparent pass is untouched.
4. **One specular environment term: SSR owns it, the sky is the fallback.**
   The reflection is `PbrReflectance` Fresnel times either the lit hit colour
   or `SkyRadiance` along the reflection vector, times the fades below. On
   master the pass is purely additive — no environment term exists yet. When
   PR #84 lands, its ambient specular lobe is gated off by a uniform while
   SSR is enabled (diffuse ambient stays), so the two never double-count.
5. **Roughness gate, not blur.** v1 gives SSR only to surfaces below a
   roughness threshold, faded over a band (full weight at 0.45, none at
   0.75 by default) rather than cut hard, to avoid a visible seam between
   finishes. Dry asphalt (roughness 0.85 in Mechapunk's Matte finish) stays
   matte; wet streets (dropped to 0.2 by the rain shader) and glass get the
   full term. A blurred SSR would need prefiltered environment radiance the
   G-buffer cannot provide anyway; the analytic sky covers the rough rest.
6. **The march: fixed screen-space steps, binary refinement.** Up to
   `kMaxReflectionSteps` (~48) steps; each step advances a constant
   screen-space distance, so the world step grows with distance; depth is
   compared against the G-buffer depth texture with a thickness bias, and a
   hit is refined with a few binary subdivision steps. No jitter and no
   temporal accumulation in v1: the result is deterministic and testable,
   and shimmer on the smoothest surfaces under motion is a recorded v1 limit
   (temporal stabilisation is the later fix). Amendment (the coherence
   plan's PR 2): v1's determinism was a testing choice, and the shimmer
   recorded as a v1 limit is what the temporal pass fixes. The pass is
   opt-in via `temporalEnabled` and defaults to off; the single-frame
   march remains the default.
7. **Fades hide the limits.** Reflection weight fades to zero with distance
   (by `maxDistance`) and near the screen edges, where rays cannot resolve
   what lies off-frame; a miss falls back to the sky per decision 4. The
   ambient occlusion in the base colour's `.a` attenuates the reflection, so
   crevices reflect less. Grazing street-level views toward the horizon —
   SSR's weakest geometry — are covered by the distance fade plus the sky
   fallback.
8. **A shared sky radiance chunk.** The radiance half of `sky.fsh` —
   atmosphere scattering, sun and moon discs, horizon glow — moves into
   `shaders/skyRadiance.glsl` with its atmosphere uniforms; `sky.fsh` and
   the SSR fallback both include it. Stars and clouds stay out of the chunk:
   they are high-frequency and alias badly in a reflection. The CPU twin in
   `src/Sky.cpp` keeps the keep-in-step discipline for the shared part, and
   `PostProcess::GetSky()` feeds the uniforms.
9. **API surface.** `include/ScreenSpaceReflections.hpp` and
   `src/ScreenSpaceReflections.cpp`: a pass object the `DeferredPipeline`
   owns like `shadowPass_`, its shader optional in
   `DeferredPipelineResources` (the `ambientShader` pattern of PR #84), and a
   settings struct (`enabled`, `maxSteps`, `maxDistance`, roughness band)
   with a setter on the pipeline. The app opts in per scene; the engine demo
   grows a showcase (glossy floor, coloured panels) so `--shot` proves the
   reflection without Mechapunk.
10. **What v1 does not reflect** (recorded, accepted): transparent surfaces
    and rain particles (not in the G-buffer), the skybox mesh, anything
    off-screen (the sky fallback covers those pixels), and the reflecting
    surface's own reflection. Reflection probes for true off-screen quality
    are a later option that slots onto the async loader's boot; they are not
    a subtask here.

## Subtasks (sequential; each must build clean and pass ctest)

- [x] **1. Shared sky radiance chunk** — extract the atmosphere radiance half
      of `shaders/sky.fsh` (scattering, sun/moon discs, horizon glow — no
      stars, no clouds) into `shaders/skyRadiance.glsl` with the atmosphere
      uniforms; `sky.fsh` includes it and draws pixel-identically. A GL test
      renders the chunk's radiance for a set of directions into an RGBA32F
      target and compares against the CPU `SkyRadiance` within tolerance,
      with directions chosen so the excluded features cannot dominate; the
      existing sky tests stay green.
- [x] **2. SSR pass core** — `ScreenSpaceReflections` with
      `shaders/DSScreenSpaceReflections.fsh`: the world-space march,
      reprojection, depth compare and binary refinement of decision 6, the
      scratch target and additive blend of decision 3, the Fresnel-times-
      fallback term of decision 4 and the fades and roughness band of
      decisions 5 and 7. CPU unit tests pin the pure maths (reflection
      vector, reprojection, fade curve, roughness weight) in a new
      `tests/ScreenSpaceReflectionsTests.cpp`; a GL test builds a
      mirror-like floor reflecting a known-coloured panel above it and
      compares the reflection pixels against the expected radiance, the
      pattern of `PbrShaderComputesWhatPbrReflectanceComputes`.
- [x] **3. Pipeline wiring and demo** — `DeferredPipeline` owns the pass and
      runs it after the last light pass, before `DrawSky` (decision 3); the
      settings setter and the optional resource land per decision 9; the
      fallback reads `PostProcess::GetSky()`. If PR #84 has landed by then,
      its ambient specular lobe is gated off while SSR is enabled (decision
      4); if not, the pass stands alone additively on master. The demo grows
      the glossy-floor showcase and `--shot` proves the reflection. Full
      build + ctest green.
- [ ] **4. Later, not scheduled** — half-resolution march with upsample,
      temporal accumulation against the moving camera, forward-pipeline
      support, and reflection probes for off-screen quality. Triggers:
      visible shimmer or a frame-time problem in Mechapunk, or off-screen
      reflections becoming a requirement. The trace family (reflections
      shattering into stretched fragments on glossy surfaces) is scoped in
      `docs/screen-space-reflections-coherence-plan.md`: PR 1 marches
      coherently, PR 2 is the temporal half of this subtask.

Downstream, in Mechapunk (separate repository, not a subtask here): give the
glass pieces low roughness so they enter the gate, keep the rain-driven
roughness drop that already feeds the G-buffer (wet streets reflect with no
material work), and optionally perturb normals with a small ripple scaled by
`wetness` while it rains, so the mirror reads as water. The submodule pointer
bumps with the engine merge.

## Build / test commands (from AGENTS.md)

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```
