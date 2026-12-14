# Physically based rendering: implementation plan and status

This is the single living plan for moving NEE to physically based rendering.
It consolidates the original proposal and the recovered history of the
13 December 2026 session. The raw artifacts of that session (task prompts,
agent transcripts, commit messages, PR bodies) were absorbed into this
document and then deleted on 14 December 2026; nothing here depends on them.

**Status, 14 December 2026.** Steps 1–3 are code-complete, **verified (each
builds clean and passes its full test suite: 102/102, 107/107, 123/123)** and
**pushed with PRs open in stack order** (the stack was rebased onto the plan
branch before pushing). Steps 4–8 have not been started. Nothing on screen
changes until step 5. The immediate next action is review and merge of the
stack — see *Resume checklist* at the end.

## Goal

Real PBR materials: the glTF 2.0 metallic-roughness model, lit by lights in
physical units, seen through a physical camera exposure, identical in the
deferred and the forward pipeline.

## Status at a glance

- [x] **Step 1** — one HDR frame path for both pipelines *(code done, build + 102/102 tests pass; pushed, PR in stack)*
- [x] **Step 2** — linear color: sRGB textures, sRGB-encoded final pass *(code done, build + 107/107 tests pass; pushed, PR in stack)*
- [x] **Step 3** — shader `#include` support + CPU/GLSL PBR BRDF reference *(code done, build + 123/123 tests pass; pushed, PR in stack)*
- [ ] **Step 4** — physical units and camera exposure
- [ ] **Step 5** — the PBR switch *(the first visible change)*
- [ ] **Step 6** — ambient light from the sky
- [ ] **Step 7** — materials loaded from model files
- [ ] **Step 8** — demo grid and documentation

## The 13 December 2026 session, in brief

One Claude Code session (≈14:00–18:05) did three things:

1. **Merged three pre-PBR pull requests**:
   - #73 *Let materials draw with their own geometry-pass shader* (`4c53ef3`) —
     lets Mechapunk draw interior-mapped building windows; adds
     `Material::SetGeometryPassShader` and `Material::SetVector`.
   - #74 *Turn off assimp's 3MF exporter to drop kuba-zip* (`2dd43e0`) — CI had
     been dead because GitHub regenerated the kuba-zip v0.3.0 archive (hash
     mismatch, conan-io/conan-center-index#31536).
   - #75 *Keep NaN out of the sky shader's ray-sphere tests* (`59e1a04`) —
     llvmpipe rendered the sunset too dark; clamp the discriminant before
     `sqrt` in `HitGround`/`LeaveSphere`.
2. **Committed the PBR plan** — `6aba2ca` on `docs-pbr-plan`, `docs/pbr-plan.md`.
3. **Executed plan steps 1–3** by dispatching nine tightly scoped task prompts
   to a Qwen coding agent and committing each batch (see *Done: steps 1–3*).

## Key decisions

| Topic | Decision |
| --- | --- |
| Material model | glTF 2.0 metallic-roughness: base color, metallic, roughness, occlusion, normal, emissive. |
| Specular texture | `Material::SetSpecularTexture` and the specular map are removed outright; Mechapunk updated in the same step. |
| Light units | Physical, settable in several units that convert into each other. |
| Forward rendering | Kept and brought up to date: same HDR target, post-processing, exposure, lighting and materials as deferred. |
| Verification | Every shader formula has a C++ CPU twin; GL tests compare pixels with it on a GPU and on llvmpipe (`tools/mesa`). |

## Done: steps 1–3

> Each of these was written by a coding agent that was told *not to run cmake,
> the build or git*; the orchestrating session then built and tested them on
> 14 December 2026. All three branches build clean and pass their full test
> suites (102/102, 107/107, 123/123). They are pushed, with PRs open in stack
> order.

### Step 1 — one HDR frame path for both pipelines

Branch `engine-hdr-frame-path` (`396150c`, parent `0daf97b`). Tasks t1–t4.

- [x] Extract the sky pass, bloom and tone mapping out of `DeferredPipeline` into a shared `PostProcess` class (`include/PostProcess.hpp`, `src/PostProcess.cpp`); same GL calls in the same order. — t1
- [x] Move `app/main.cpp` and the tests onto `PostProcess` (six setter/getter call sites). — t2
- [x] `ForwardPipeline::Render` draws into the G-buffer's light texture and presents through `PostProcess`, so forward mode gains sky, bloom and tone mapping; parity test `ForwardPipelineDrawsTheSameUnlitFrameAsDeferred`. — t3
- [x] README sentences that named the old `DeferredPipeline` setters now name `PostProcess`. — t4
- [x] Build + `ctest` — clean build, 102/102 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR open, base `docs-pbr-plan`.

### Step 2 — linear color

Branch `engine-linear-color` (`9cd5ec1`, parent `396150c`). Tasks t5–t6.

- [x] `include/ColorSpace.hpp` (`ColorSpace::Srgb/Linear`, `LinearToSrgb`, `SrgbToLinear`); color textures load as `GL_SRGB8_ALPHA8` (base color, billboards, skybox faces, glow), data textures stay linear; `shaders/tonemap.fsh` ends with the exact sRGB transfer function. — t5
- [x] Render tests decode window pixels with `Linear8` instead of changing expected values; new `tests/ColorSpaceTests.cpp`. — t6
- [x] Build + `ctest` — clean build, 107/107 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR open, base `engine-hdr-frame-path`.

### Step 3 — shader includes and the CPU BRDF reference

Branch `engine-pbr-reference` (`e06727b`, parent `9cd5ec1`). Tasks t7–t9.

- [x] `#include "file"` for shader sources: `ExpandShaderIncludes`/`ReadShaderSource` in `Shader`, resolved next to the including file, `#line` directives, cycle safe; new `tests/ShaderIncludeTests.cpp`. — t7
- [x] `shaders/pbr.glsl`: the glTF 2.0 metallic-roughness BRDF (GGX, height-correlated Smith visibility, Schlick Fresnel over Lambert; `kMinPbrRoughness = 0.045`, `kDielectricReflectance = 0.04`). — t9
- [x] `include/Pbr.hpp` + `src/Pbr.cpp`: the same functions in C++; `tests/PbrTests.cpp` checks physics (GGX normalization, Fresnel limits, no light from below, reciprocity, white-furnace bound, roughness clamp). — t8
- [x] GL test `PbrShaderComputesWhatPbrReflectanceComputes`: renders the BRDF to a 1×1 `RGBA32F` target for 30 cases and compares every channel with the C++ reference. — t9
- [x] Build + `ctest` — clean build, 123/123 tests pass (14 December 2026).
- [x] Push + open PR — pushed 14 December 2026; PR open, base `engine-linear-color`.
- Note: **no light shader includes `pbr.glsl` yet** — nothing draws with the BRDF, no pixel changes ("no visual change yet", per the plan).

## Where everything lives

Branch stack — pushed 14 December 2026, PRs open in stack order. The stack was
rebased onto the plan branch on 14 December 2026, so it is linear on top of it:

```
origin/master (0daf97b)
   └─ docs-pbr-plan  the plan doc + session memory (rebase base: dde10f4)
        └─ engine-hdr-frame-path  (4f19a41)  step 1
             └─ engine-linear-color  (0a486b6)  step 2
                  └─ engine-pbr-reference  (f0d2896)  step 3   ← worktree NEE-pbr
```

- `engine-pbr-reference` is checked out in the worktree `C:\Users\lemio.BEHEMOTH\Projects\NEE-pbr`.
- The local `master` branch is 27 commits behind `origin/master`. Base everything on `origin/master` (`0daf97b`), not local `master`.
- The `app/main.cpp` skybox loose end was resolved by reverting: the file matches HEAD and the skybox call is active.

## How the work is done (the recipe that worked)

- One step per branch, stacked on the previous; one PR per step; each PR builds, passes CI (including llvmpipe OpenGL tests) and leaves both render paths working.
- Delegate to the coding agent as one tightly scoped task prompt per change. Each prompt carried: an exact file list ("no others"), exact formulas/API, exact tests with tolerances, and "do not run cmake, the build, or git".
- The orchestrating session reviews each reply, builds, runs `ctest`, writes the commit message, and commits the batch.
- Every shader formula gets a C++ twin, and a GL test compares rendered pixels with the twin (the sky precedent; now also `pbr.glsl` vs `Pbr.cpp`).
- Prepare the matching Mechapunk change for every step that breaks its API (steps 4 and 5).

## Forward plan

### Step 4 — physical units and exposure

- [ ] **t10** `include/PhotometricUnits.hpp`: strong types with user-defined literals — `LuminousPower` (`_lm`), `LuminousIntensity` (`_cd`), `Illuminance` (`_lx`), `Luminance` (`_nit`), `Exposure` (EV100 / aperture / shutter / ISO) — and conversions. Hand-written, not mp-units. Tests: 800 lm = 63.66 cd, lux ↔ foot-candles, EV100 ↔ aperture/shutter/ISO round trips.
- [ ] **t11** Lights and camera: point/spot lights store candela, directional lux; light colors become `vec3` uniforms instead of the `mat4` scale matrix; the camera holds an `Exposure`; light, emissive and sky shaders **pre-expose** (sunlit values overflow the half-float target otherwise); the tone-mapping exposure setting becomes EV compensation.
- [ ] **t12** Sky and materials: the sky takes the sun's illuminance in lux and outputs luminance in nits; `Material::SetEmissive` takes nits.
- [ ] **t13** Demo and Mechapunk move to physical values (a lamp of 800 lm, the sun at ~100,000 lx, EV100 ≈ 14 for daylight). ⚠️ Needs the matching Mechapunk change.
- [ ] GL tests: a surface lit by a light of known intensity at a known distance shows the expected pre-exposed value; the sun-lit sky stays finite in the half-float target.

### Step 5 — the PBR switch (one coordinated change; the visible payoff)

Done together, because any one alone leaves a renderer that doesn't work.

- [ ] Material API: `SetBaseColor`, `SetBaseColorTexture`, `SetMetallicRoughnessTexture`, `SetMetallic`, `SetRoughness`, `SetOcclusionTexture`, `SetNormalTexture`, `SetEmissive`; `SetSpecularTexture` and the specular map are removed outright.
- [ ] G-buffer rebuilt to five targets, ~44 bytes a pixel instead of 96: world position (`RGBA32F`), base color + occlusion (`SRGB8_ALPHA8`), normal (`RGBA16F`), metallic + roughness (`RGBA8`), exposed emissive (`RGBA16F`); debug views and `RenderMode` entries follow.
- [ ] Deferred lights: Cook-Torrance from `pbr.glsl`, smooth radius falloff (inverse square times a smooth window), inner and outer spot cones.
- [ ] Forward: same lighting, all lights from a storage buffer instead of the first of each kind.
- [ ] Mechapunk updated in a matching change. ⚠️
- [ ] Tests: one sphere under one light compared with `Pbr.cpp` at several pixels (dielectric and metal, low and high roughness) in both pipelines; forward-vs-deferred parity with lights; on llvmpipe and on a GPU.

### Step 6 — ambient light from the sky

- [ ] Nine spherical-harmonic coefficients of irradiance integrated from `SkyRadiance` when the sky changes; a constant ambient luminance for scenes without a sky.
- [ ] A full-screen ambient pass in the deferred path and the same term in the forward shader (diffuse irradiance plus the Karis analytic environment-BRDF approximation), scaled by occlusion.
- [ ] Tests: the SH projection of a constant sky gives that constant; a sphere under a uniform sky with no lights matches the CPU result.

### Step 7 — materials from model files

- [ ] `ModelLoader` returns each mesh's material: glTF metallic-roughness factors and texture paths through assimp's material keys, with sRGB for the color textures.
- [ ] Test: a small glTF test asset with known factors and textures.

### Step 8 — demo and documentation

- [ ] A grid of spheres in the demo, metallic across and roughness up, with ImGui controls for exposure, sun and lights in their units.
- [ ] A README section on materials, units and exposure.

## Risks

- **Visual change in every step from 2 on.** Pixel tests with literal expectations move; derive expectations from the CPU reference instead of literals so later steps move them less.
- **Mechapunk breaks in steps 4 and 5** (light and material APIs); each needs the matching game change ready when the engine change merges.
- **Driver differences.** Never rely on NaN or undefined behavior in shaders (the PR #75 precedent — clamp before `sqrt`, wrap sqrt arguments in `max(..., 0.0)`); every GL test runs on llvmpipe in CI and on a GPU locally.

## Resume checklist — do these first

- [x] Build and test each branch of the stack in order — done 14 December 2026: all three build clean, 102/102, 107/107 and 123/123 tests pass (step 3 ran in the `NEE-pbr` worktree).
- [x] Resolve the `app/main.cpp` skybox loose end — resolved by revert; the file matches HEAD and the skybox call is active.
- [x] Back up the work — pushed 14 December 2026 (the no-push hold was lifted by the user).
- [x] Open the PRs in stack order — the stack was rebased onto `docs-pbr-plan` first; PRs: plan branch → `master`, then each step branch targeting the previous one.
- [ ] Start step 4 with task t10 using the recipe above (after the stack merges).

## Source material

- The raw artifacts of the 13 December session were recovered from `C:\Users\lemio.BEHEMOTH\AppData\Local\Temp\claude\s\344348020882\scratchpad` and consolidated into this document on 14 December 2026. The copies under `docs/pbr-history/` were then deleted at the user's request; everything worth keeping is in the sections above. The temp scratchpad itself may still exist until the system cleans it, but treat it as gone.
- No markdown linter config is in the repo; Super-linter runs with defaults on changed files only. Existing docs carry lines longer than 80 columns. If MD013 ever fires when these branches are pushed, wrapping the offending lines is the fix.