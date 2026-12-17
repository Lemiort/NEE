# Physically based rendering: implementation plan and status

This is the single living plan for moving NEE to physically based rendering.
It consolidates the original proposal and the recovered history of the
13 December 2026 session. The raw artifacts of that session (task prompts,
agent transcripts, commit messages, PR bodies) were absorbed into this
document and then deleted on 14 December 2026; nothing here depends on them.

**Status, 14 December 2026.** Steps 1–5 are **merged into `master`**
(PRs #77–#80, #81 for step 4, #82 for step 5). Step 6 (ambient light from the
sky) is done on branch `engine-sky-ambient`. The Mechapunk change for steps
4–5 is still pending, and steps 7–8 have not been started. `PBR-MEMORY.md`
records the design decisions — read it before continuing.

## Goal

Real PBR materials: the glTF 2.0 metallic-roughness model, lit by lights in
physical units, seen through a physical camera exposure, identical in the
deferred and the forward pipeline.

## Status at a glance

- [x] **Step 1** — one HDR frame path for both pipelines _(merged 14 December 2026; PR #77)_
- [x] **Step 2** — linear color: sRGB textures, sRGB-encoded final pass _(merged 14 December 2026; PR #78, onto `master` via #80)_
- [x] **Step 3** — shader `#include` support + CPU/GLSL PBR BRDF reference _(merged 14 December 2026; PR #79, onto `master` via #80)_
- [x] **Step 4** — physical units and camera exposure _(merged 14 December 2026; PR #81)_
- [x] **Step 5** — the PBR switch _(merged 14 December 2026; PR #82; the Mechapunk change is still pending — see `PBR-MEMORY.md`)_
- [x] **Step 6** — ambient light from the sky _(done on `engine-sky-ambient`, 147/147 tests pass)_
- [ ] **Step 7** — materials loaded from model files
- [ ] **Step 8** — demo grid and documentation

## The 13 December 2026 session, in brief

One Claude Code session (≈14:00–18:05) did three things:

1. **Merged three pre-PBR pull requests**:
   - #73 _Let materials draw with their own geometry-pass shader_ (`4c53ef3`) —
     lets Mechapunk draw interior-mapped building windows; adds
     `Material::SetGeometryPassShader` and `Material::SetVector`.
   - #74 _Turn off assimp's 3MF exporter to drop kuba-zip_ (`2dd43e0`) — CI had
     been dead because GitHub regenerated the kuba-zip v0.3.0 archive (hash
     mismatch, conan-io/conan-center-index#31536).
   - #75 _Keep NaN out of the sky shader's ray-sphere tests_ (`59e1a04`) —
     llvmpipe rendered the sunset too dark; clamp the discriminant before
     `sqrt` in `HitGround`/`LeaveSphere`.
2. **Committed the PBR plan** — commit `6aba2ca`, `docs/pbr-plan.md`.
3. **Executed plan steps 1–3** by dispatching nine tightly scoped task prompts
   to a Qwen coding agent and committing each batch (see _Done: steps 1–3_).

## Key decisions

| Topic             | Decision                                                                                                          |
| ----------------- | ----------------------------------------------------------------------------------------------------------------- |
| Material model    | glTF 2.0 metallic-roughness: base color, metallic, roughness, occlusion, normal, emissive.                        |
| Specular texture  | `Material::SetSpecularTexture` and the specular map are removed outright; Mechapunk updated in the same step.     |
| Light units       | Physical, settable in several units that convert into each other.                                                 |
| Forward rendering | Kept and brought up to date: same HDR target, post-processing, exposure, lighting and materials as deferred.      |
| Verification      | Every shader formula has a C++ CPU twin; GL tests compare pixels with it on a GPU and on llvmpipe (`tools/mesa`). |

## Done: steps 1–3

> Each of these was written by a coding agent that was told _not to run cmake,
> the build or Git_; the orchestrating session then built and tested them on
> 14 December 2026. All three branches build clean and pass their full test
> suites (102/102, 107/107, 123/123). They are pushed, with PRs open in stack
> order.

### Step 1 — one HDR frame path for both pipelines

Branch `engine-hdr-frame-path`. Tasks t1–t4.

- [x] Extract the sky pass, bloom and tone mapping out of `DeferredPipeline` into a shared `PostProcess` class (`include/PostProcess.hpp`, `src/PostProcess.cpp`); same GL calls in the same order. — t1
- [x] Move `app/main.cpp` and the tests onto `PostProcess` (six setter/getter call sites). — t2
- [x] `ForwardPipeline::Render` draws into the G-buffer's light texture and presents through `PostProcess`, so forward mode gains sky, bloom and tone mapping; parity test `ForwardPipelineDrawsTheSameUnlitFrameAsDeferred`. — t3
- [x] User-facing docs updated: sentences that named the old `DeferredPipeline` setters now name `PostProcess`. — t4
- [x] Build + `ctest` — clean build, 102/102 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR #77, base `master` (this PR carries the docs commits).

### Step 2 — linear color

Branch `engine-linear-color`. Tasks t5–t6.

- [x] `include/ColorSpace.hpp` (`ColorSpace::Srgb/Linear`, `LinearToSrgb`, `SrgbToLinear`); color textures load as `GL_SRGB8_ALPHA8` (base color, billboards, skybox faces, glow), data textures stay linear; `shaders/tonemap.fsh` ends with the exact sRGB transfer function. — t5
- [x] Render tests decode window pixels with `Linear8` instead of changing expected values; new `tests/ColorSpaceTests.cpp`. — t6
- [x] Build + `ctest` — clean build, 107/107 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR #78, base `engine-hdr-frame-path`.

### Step 3 — shader includes and the CPU BRDF reference

Branch `engine-pbr-reference`. Tasks t7–t9.

- [x] `#include "file"` for shader sources: `ExpandShaderIncludes`/`ReadShaderSource` in `Shader`, resolved next to the including file, `#line` directives, cycle safe; new `tests/ShaderIncludeTests.cpp`. — t7
- [x] `shaders/pbr.glsl`: the glTF 2.0 metallic-roughness BRDF (GGX, height-correlated Smith visibility, Schlick Fresnel over Lambert; `kMinPbrRoughness = 0.045`, `kDielectricReflectance = 0.04`). — t9
- [x] `include/Pbr.hpp` + `src/Pbr.cpp`: the same functions in C++; `tests/PbrTests.cpp` checks physics (GGX normalization, Fresnel limits, no light from below, reciprocity, white-furnace bound, roughness clamp). — t8
- [x] GL test `PbrShaderComputesWhatPbrReflectanceComputes`: renders the BRDF to a 1×1 `RGBA32F` target for 30 cases and compares every channel with the C++ reference. — t9
- [x] Build + `ctest` — clean build, 123/123 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR #79, base `engine-linear-color`.
- Note: **no light shader includes `pbr.glsl` yet** — nothing draws with the BRDF, no pixel changes ("no visual change yet", per the plan).

## Where everything lives

The step 1–3 stack merged into `master` on 14 December 2026: PRs #77, #78
and #79 in order, then tail PR #80 (the docs ride inside step 1's PR). Step 4
merged through PR #81 (`03bcb87`); step 5 continues on a new branch:

```text
origin/master (03bcb87, steps 1–4 merged)
   └─ engine-pbr-switch    step 5 (engine done, Mechapunk pending)
```

- A docs-only PR (#76) was opened first and closed the same day: the docs ride
  with step 1's PR instead.
- The local `master` branch is 1 commit ahead of `origin/master` (unpushed
  `928cf0e` "Disable flat skybox"); the step 4 branch is based on
  `origin/master` (`26bff34`), not local `master`.
- The stale-branch and worktree sweep of 14 December 2026 removed all merged
  branches and worktrees; `vulkan-backend` (recent WIP with an unpushed
  commit) and the branches of open PRs #49 and #53 were kept. WIP from two
  removed `agents/*` worktrees is backed up under `.git/wip-backup-worktrees/`.
- The `app/main.cpp` skybox loose end was resolved by reverting: the file matches HEAD and the skybox call is active.

## How the work is done (the recipe that worked)

- One step per branch, stacked on the previous; one PR per step; each PR builds, passes CI (including llvmpipe OpenGL tests) and leaves both render paths working.
- Delegate to the coding agent as one tightly scoped task prompt per change. Each prompt carried: an exact file list ("no others"), exact formulas/API, exact tests with tolerances, and "do not run cmake, the build, or Git".
- The orchestrating session reviews each reply, builds, runs `ctest`, writes the commit message, and commits the batch.
- Every shader formula gets a C++ twin, and a GL test compares rendered pixels with the twin (the sky precedent; now also `pbr.glsl` vs `Pbr.cpp`).
- Prepare the matching Mechapunk change for every step that breaks its API (steps 4 and 5).

## Forward plan

### Step 4 — physical units and exposure

- [x] **t10** `include/PhotometricUnits.hpp`: strong types with user-defined literals — `LuminousPower` (`_lm`), `LuminousIntensity` (`_cd`), `Illuminance` (`_lx`), `Luminance` (`_nit`), `Exposure` (EV100 / aperture / shutter / ISO) — and conversions. Hand-written, not mp-units. Tests: 800 lm = 63.66 cd, lux ↔ foot-candles, EV100 ↔ aperture/shutter/ISO round trips.
      _(Done 14 December 2026 on `engine-photometric-units`, commit `c431c50`; 8/8 new tests, 131/131 total. Note for later tasks: a numeric literal followed by a dot lexes as one pp-number, so member access on a literal needs parentheses — `(800.0_lm).Get()`, not `800.0_lm.Get()`.)_
- [x] **t11** Lights and camera: point/spot lights store candela, directional lux; light colors become `vec3` uniforms instead of the `mat4` scale matrix; the camera holds an `Exposure`; light, emissive and sky shaders **pre-expose** (sunlit values overflow the half-float target otherwise); the tone-mapping exposure setting becomes EV compensation.
      _(Done 14 December 2026 on `engine-photometric-units`, commit `ee41e37`; 131/131 tests. Lights keep their RGB tint as a multiplier and
      gain a photometric intensity — point and spot in candela, directional in lux — and `radius_` is recomputed from it for the deferred
      stencil volume. Light color uniforms are `vec3` now, with new intensity uniforms in both pipelines. The camera's `Exposure` (EV100,
      default 0) drives `2^(-EV100)`, which pre-exposes the forward light sum, each deferred light, the geometry-pass emissive term and the
      sky, keeping sunlit values inside the half-float target. `ToneMapping.exposure` is an EV correction in stops (default 0, factor 1, so
      nothing changes visually yet); the tonemap shader scales by `2^exposure`, so the net factor on radiance is `2^(EVcorr - EV100)`. The
      demo keeps its pre-HDR look — tints unchanged, lights quoted at 1.0 cd / 1.0 lx, the exposure slider now spans -4..+4 EV. The exposure
      test was rewritten in EV semantics; `ToneMappingOperatorsCompressLight` needed no change because the new default factor `2^0` equals
      the old linear `1.0`. Mechapunk pins the submodule at `a746b89`, so it is unaffected until the bump; coordinate that with t13.)_
- [x] **t12** Sky and materials: the sky takes the sun's illuminance in lux and outputs luminance in nits; `Material::SetEmissive` takes nits.
      _(Done 14 December 2026 on `engine-photometric-units`, commit `200d7fe`; 132/132 tests. `SkyBody` follows the t11 light pattern: `color` becomes a
      white tint by default and a new `Illuminance illuminance` (lux) carries the light — 0 leaves the body out. `PostProcess::DrawSky` uploads tint ×
      illuminance pre-multiplied, so `sky.fsh`'s math is unchanged and its CPU twin `src/Sky.cpp` stays in step through a new `BodyLight` helper.
      `SkyRadiance` is documented as luminance in nits and `LightThroughSky` as illuminance in lux; the gradient colors, stars, cloud color and horizon
      glow are nits now, values unchanged. `Material::SetEmissiveColor` keeps its `vec3` signature with components documented as nits — the rename to
      `SetEmissive` rides with step 5. The demo keeps its pre-HDR look: sun 20 lx (atmosphere) / 8 lx warm white (gradient), moon 1 lx / 0.6 lx. New test
      `Sky.RealSunlightLevelsMakeRealSkyBrightness`: a 100,000 lx sun makes a zenith of thousands of nits and still lights the ground with tens of
      thousands of lux. The tests' helper `Luminance` was renamed `LuminanceOf` to avoid clashing with the `Luminance` type from `PhotometricUnits.hpp`.)_
- [x] **t13** Demo and Mechapunk move to physical values (a lamp of 800 lm, the sun at ~100,000 lx, EV100 ≈ 14 for daylight). ⚠️ Needs the matching Mechapunk change.
      _(Done 14 December 2026 on `engine-photometric-units`, commit `4360cec`, 132/132 tests — the demo half; the Mechapunk half is prepared but not applied, see the
      resume checklist. The demo is a daylight scene now: the sun is a directional light of 100,000 lx travelling away from the sky sun — both placed by
      `SunDirection(skySunDegrees_)`, and the sun-height slider now steers the scene light too — the lamps quote lumens through `IntensityFromPower` (800 lm room,
      100 lm accent), the spot 1000 cd in its beam, the glowing spheres are LED nits, the camera exposes at EV100 14, and the scene tone maps with ACES because a
      plain clamp overflows. The LDR cubemap skybox is retired — it drew over the atmosphere sky anyway — and the exposure correction slider widens to -8..+16 EV
      so the lamps (≈ +8 at a metre) and a moonlit scene (≈ +16) can be opened up from the daylight exposure.)_
- [x] GL tests: a surface lit by a light of known intensity at a known distance shows the expected pre-exposed value; the sun-lit sky stays finite in the half-float target.
      _(Done 14 December 2026 on `engine-photometric-units`, commit `9277e31`; 134/134 tests. `PointLightAtKnownDistanceShowsTheExpectedPreExposedValue` puts a 4 cd white point
      light on the cube's face normal, with known solids standing in for the material's textures (white diffuse, flat normal map, black specular), and compares the half-float light
      target's center pixel against a CPU twin of `DSPointLight.fsh` pre-exposed at EV100 1 — at one metre and two metres, pinning both the absolute value and the quartered ratio.
      `SunlitSkyStaysFiniteInTheHalfFloatTarget` renders the demo's daylight sky — Atmosphere model, a 100,000 lx sun, EV100 14 — over an empty scene and asserts every texel of the
      light texture is finite and one is positive: unpre-exposed, the disc's 100,000 nits would overflow the half float. With this bullet, step 4 is complete.)_

### Step 5 — the PBR switch (one coordinated change; the visible payoff)

Done together, because any one alone leaves a renderer that doesn't work.
_Engine change done 14 December 2026 on `engine-pbr-switch`
(136/136 tests pass at the engine commit); every design decision (G-buffer formats, sampler-unit
layout, uniform contracts, test shifts) is recorded in `PBR-MEMORY.md`._

- [x] Material API: `SetBaseColor`, `SetBaseColorTexture`, `SetMetallicRoughnessTexture`, `SetMetallic`, `SetRoughness`, `SetOcclusionTexture`, `SetNormalTexture`; `SetSpecularTexture` and the specular map are removed outright. _(Emissive keeps `SetEmissiveColor`/`SetEmissiveTexture`, in nits; no `SetEmissive` rename.)_
- [x] G-buffer rebuilt to five targets, ~44 bytes a pixel instead of 96: world position (`RGBA32F`), base color + occlusion (`SRGB8_ALPHA8`), normal (`RGBA16F`), metallic + roughness (`RGBA8`), exposed emissive (`RGBA16F`); debug views and `RenderMode` entries follow.
- [x] Deferred lights: Cook-Torrance from `pbr.glsl`, smooth radius falloff (inverse square times a smooth window), inner and outer spot cones. _(Spot range is the slant length `distance / cos(cutoff)`, and the stencil cone is that long; the inner cone is at 0.8 × cutoff.)_
- [x] Forward: same lighting, all lights from a storage buffer instead of the first of each kind. _(`ForwardLightBuffer`, std430 at binding 0.)_
- [x] Demo scene: distinct PBR materials (gold, copper, red plastic, chalk spheres; a pale blue teapot), Poly Haven `forrest_ground_01` (2k, CC0: `diff`, `nor_gl` and the packed `arm` map, which is already glTF's occlusion/roughness/metal layout) tiled ten times on the ground via `uvScale`. _(Unlit sides stay black until step 6 brings sky light.)_
- [ ] Mechapunk updated in a matching change. ⚠️
- [x] Tests: one sphere under one light compared with `Pbr.cpp` at several pixels (dielectric and metal, low and high roughness) in both pipelines; forward-vs-deferred parity with lights; on llvmpipe and on a GPU.

### Step 6 — ambient light from the sky

- [x] Nine spherical-harmonic coefficients of irradiance integrated from `SkyRadiance` when the sky changes; a constant ambient luminance for scenes without a sky. _(`include/SkyLighting.hpp`: `SkyIrradiance`, `ProjectIrradiance` over a 32×64 equal-area grid, `SkyIrradianceOf`, `UniformIrradiance`. `PostProcess::SetSky` recomputes it — a few milliseconds, so the demo does it only when the sky controls change — and `PostProcess::SetAmbientLuminance` sets the constant used while the sky is off.)_
- [x] A full-screen ambient pass in the deferred path and the same term in the forward shader (diffuse irradiance plus the Karis analytic environment-BRDF approximation), scaled by occlusion. _(`shaders/ambient.glsl` with its CPU twin `AmbientRadiance`; `shaders/DSAmbient.fsh` runs after the directional lights when `DeferredPipelineResources::ambientShader` is set (null leaves it out); the forward shader now samples the occlusion map. The specular part reads the irradiance around the reflected view direction, bent toward the normal by roughness², divided by π — a blurry sky reflection, sharp mirrors wait for prefiltered environment maps. The Karis fit's bias dips a few thousandths below zero, so the specular reflectance is clamped at 0.)_
- [x] Tests: the SH projection of a constant sky gives that constant; a sphere under a uniform sky with no lights matches the CPU result. _(`tests/SkyLightingTests.cpp`: constant and half skies, the atmosphere sky, the white furnace, the environment-BRDF range. GL test `AmbientLightShowsWhatAmbientRadianceComputes`: the cube face, white dielectric and metal, under a constant ambient and a gradient sky, in both pipelines within 1.5%. `SkyFillsOnlyWhatNoSurfaceCovers` no longer expects a black cube in front of the sky.)_

### Step 7 — materials from model files

- [ ] `ModelLoader` returns each mesh's material: glTF metallic-roughness factors and texture paths through assimp's material keys, with sRGB for the color textures.
- [ ] Test: a small glTF test asset with known factors and textures.

### Step 8 — demo and documentation

- [ ] A grid of spheres in the demo, metallic across and roughness up, with ImGui controls for exposure, sun and lights in their units.
- [ ] A readme section on materials, units and exposure.

## Risks

- **Visual change in every step from 2 on.** Pixel tests with literal expectations move; derive expectations from the CPU reference instead of literals so later steps move them less.
- **Mechapunk breaks in steps 4 and 5** (light and material APIs); each needs the matching game change ready when the engine change merges.
- **Driver differences.** Never rely on NaN or undefined behavior in shaders (the PR #75 precedent — clamp before `sqrt`, wrap sqrt arguments in `max(..., 0.0)`); every GL test runs on llvmpipe in CI and on a GPU locally.

## Resume checklist — do these first

- [x] Build and test each branch of the stack in order — done 14 December 2026: all three build clean, 102/102, 107/107 and 123/123 tests pass.
- [x] Resolve the `app/main.cpp` skybox loose end — resolved by revert; the file matches HEAD and the skybox call is active.
- [x] Back up the work — pushed 14 December 2026 (the no-push hold was lifted by the user).
- [x] Open the PRs in stack order — #77 (step 1, base `master`, carries the docs), #78 (step 2), #79 (step 3). The separate docs PR #76 was closed the same day: the docs ride with step 1.
- [x] Merge the stack — #77, #78, #79 merged in order, tail PR #80 onto `master`; CI green (Build `49275285655`, Lint `49275285553`).
- [x] Clean up branches and worktrees — 42 stale branches deleted, all worktrees removed, `vulkan-backend` kept per the user's decision.
- [x] Start step 4 with task t10 — done on `engine-photometric-units` (commit `c431c50`, 131/131 tests).
- [x] Task t11 (lights and camera in physical units) — done (commits `ee41e37` and docs `5c29db0`, 131/131 tests).
- [x] Task t12 (sky and emissive in lux/nits) — done (code commit `200d7fe`, 132/132 tests).
- [x] Task t13, demo half (physical values, ACES, atmosphere sky) — done (commit `4360cec`, 132/132 tests).
- [x] GL tests bullet — done (commit `9277e31`, 134/134 tests); step 4 is complete; PR #81 merged it into `master` on 14 December 2026.
- [ ] Mechapunk submodule bump — prepared, not applied. Push the NEE branch first; the bump breaks `app/CityLights.cpp`, `app/GameRenderer.cpp`
      and `app/BuildingLab.cpp`: `DirectionalLight` and `SpotLight` gain an intensity argument, `PointLight` takes `LuminousIntensity` with no implicit
      float conversion, and `kExposure = 1.0F` silently doubles once the tonemap shader switched to `pow(2, exposure)`.

## Source material

- The raw artifacts of the 13 December session were recovered from
  `C:\Users\lemio.BEHEMOTH\AppData\Local\Temp\claude\s\344348020882\scratchpad`
  and consolidated into this document on 14 December 2026. The copies under
  `docs/pbr-history/` were then deleted at the user's request; everything worth
  keeping is in the sections above. The temp scratchpad itself may still exist
  until the system cleans it, but treat it as gone.
- Super-linter runs on changed files only, with default rules: Markdown lines
  stay under 400 characters, fenced code blocks name a language, Prettier
  formats the docs, and textlint checks terminology (write "Git", "Markdown",
  "repository"). The doc fixes of 14 December 2026 satisfy all of these.
