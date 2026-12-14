# PBR migration — session memory (NEE)

> Quick ramp-up context for a future agent session continuing NEE's physically
> based rendering (PBR) migration. The full plan and status are in
> `docs/pbr-plan.md`. This file is the short version — read the plan for detail.

_Last updated: 14 December 2026._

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

- Steps 1–3 are **merged into `master`**: stacked PRs #77, #78 and #79 merged
  in order, tail PR #80 brought steps 2–3 onto the default branch
  (`origin/master` at `26bff34`); CI green (Build `49275285655`, Lint
  `49275285553`). The docs ride inside step 1's PR.
- Step 4 is **complete** on branch `engine-photometric-units` (cut from
  `origin/master`): **t10 done** — `include/PhotometricUnits.hpp` with strong
  photometric types, literals and exposure conversions, plus 8 unit tests
  (commit `c431c50`); **t11 done** — lights quote candela/lux with their RGB
  tint kept, `vec3` color uniforms, camera `Exposure` pre-exposes light,
  emissive and sky, tone-mapping exposure becomes an EV correction (commit
  `ee41e37`); **t12 done** — sky bodies quote lux illuminance with a tint,
  sky output and emissive colors are nits, `DrawSky` uploads tint ×
  illuminance pre-multiplied (commit `200d7fe`); **t13 done, demo half** —
  the demo is a daylight scene: 100,000 lx sun aligned with the sky sun,
  lamps quoting lumens via `IntensityFromPower`, camera EV100 14, ACES tone
  mapping, atmosphere sky, LDR cubemap skybox retired (commit `4360cec`);
  **GL tests done** — a point light of known candela at known distance matches
  a CPU twin of `DSPointLight.fsh` pre-exposed by the camera, and the demo's
  daylight sky stays finite in the half-float target (commit `9277e31`); full
  suite 134/134.
- Next: PR #81 is open against `master` (CI running); once it merges, the
  Mechapunk submodule bump (prepared, not applied — see Gotchas). Steps 5–8
  not started.
- Step 5 is the first visible change; steps 1–4 are groundwork only.

## Branches (14 December 2026)

- The step 1–3 stack is merged; its branches are deleted. `origin/master` is
  at `26bff34` ("Merge pull request #80").
- `engine-photometric-units` — step 4, cut from `origin/master`; t10 committed
  as `c431c50`, t11 as `ee41e37`, t12 as `200d7fe`, t13 (demo) as `4360cec`,
  GL tests as `9277e31`. Step 4 complete; the branch is pushed and PR #81 is
  open, so the Mechapunk submodule can point at it once the PR merges.
- Local `master` is 1 commit **ahead** of `origin/master` (unpushed `928cf0e`
  "Disable flat skybox"). Base step 4 work on `origin/master`, not local
  `master`.
- Cleanup of 14 December 2026: 42 stale branches deleted; `vulkan-backend`
  kept (recent WIP, unpushed commit); branches of open PRs #49 and #53 kept.
  All worktrees removed; small WIP from two `agents/*` worktrees backed up
  under `.git/wip-backup-worktrees/` (deletable once the user confirms).

## Loose end (resolved)

- The `app/main.cpp` skybox edit was resolved by reverting: the file is
  byte-identical to HEAD and the `scene.SetSkybox(...)` call (line 533) is
  active again. Nothing pending.

## Next actions (in order)

1. ~~Build + `ctest` each branch of the stack~~ — done 14 December 2026.
2. ~~Resolve the `app/main.cpp` skybox loose end~~ — resolved by revert.
3. ~~Push the branches~~ — done 14 December 2026.
4. ~~Open PRs in stack order~~ — done; docs PR #76 closed, docs ride with step 1.
5. ~~Review and merge the stack~~ — done: #77, #78, #79 merged, tail #80 onto
   `master`; CI green.
6. ~~Start step 4 with task t10~~ — done on `engine-photometric-units`
   (commit `c431c50`, 131/131 tests).
7. ~~Continue step 4 with t11 (lights and camera in physical units)~~ — done
   on `engine-photometric-units` (commit `ee41e37`, 131/131 tests).
8. ~~Continue step 4 with t12 (sky and materials in lux/nits)~~ — done on
   `engine-photometric-units` (code commit `200d7fe`, 132/132 tests).
9. ~~Continue step 4 with t13 (demo + Mechapunk physical values)~~ — demo
   half done on `engine-photometric-units` (commit `4360cec`, 132/132 tests);
   the Mechapunk half is prepared but not applied (see Gotchas).
10. ~~Continue step 4 with the GL tests bullet~~ — done (commit `9277e31`,
    134/134 tests). Step 4 is complete.
11. ~~Push the branch and open step 4's PR~~ — done: PR #81 against `master`.
    Bump the Mechapunk submodule once it merges (or coordinate with step 5,
    which also breaks Mechapunk).

## How the work is executed

Scoped task prompts go to a coding agent; each carried an exact file list
("no others"), exact formulas/API, exact tests with tolerances, and "do not run
cmake, the build, or Git". The orchestrating session reviews, builds, runs
`ctest`, and commits. Every shader formula gets a C++ twin and a GL
pixel-agreement test. One step per stacked branch, one PR per step.

## Gotchas

- **Mechapunk** (the game) breaks in steps 4 and 5 (light and material APIs);
  each needs a matching game change ready when the engine change merges. It
  consumes NEE as a submodule pinned at `a746b89`, so t11's API changes do not
  touch it until the pin is bumped — coordinate the bump with step 5. The
  step 4 breakage, surveyed 14 December 2026: in `app/CityLights.cpp`,
  `app/GameRenderer.cpp` and `app/BuildingLab.cpp`, `DirectionalLight` and
  `SpotLight` gain an intensity argument (compile error), `PointLight` takes
  `LuminousIntensity` with an explicit constructor so a bare float no longer
  converts (compile error), and `kExposure = 1.0F` (GameRenderer.cpp) silently
  doubles in brightness once the tonemap shader switched to `pow(2, exposure)`
  — not a compile error, so watch for it. Mechapunk also has uncommitted WIP
  in `docs/tasks/S6-inside-view.md`; do not touch the sibling repository
  without asking.
- Never rely on NaN/UB in shaders: clamp before `sqrt`, wrap sqrt arguments in
  `max(..., 0.0)`. GL tests run on llvmpipe in CI and on a GPU locally.
- Pixel tests with literal expectations move at every step; derive them from
  the CPU reference instead of literals.
- Sunlit values overflow the `RGBA16F` light target (max 65504), so light,
  emissive and sky shaders must pre-expose.
- **User-defined literals and dots**: a numeric literal followed by `.` lexes
  as one pp-number, so `400_cd.Get()` is parsed as suffix `_cd.Get`. Put
  parentheses around the literal before a member access: `(400_cd).Get()`.
  clang and GCC are both correct here (standard pp-number maximal munch).
- The main tree's `CMakeUserPresets.json` once had three Conan includes, two of
  which both defined `conan-release` ("Duplicate preset" configure error).
  Fixed on 14 December 2026 by dropping the
  `build/vulkan/build/Release/generators/CMakePresets.json` include (the file
  is ignored by Git). A future `conan install` may rewrite it and bring the
  duplicate back; the fix is documented in `AGENTS.md`.

## Where the raw history went

The 13 December session's raw artifacts (task prompts, agent transcripts,
commit messages, PR bodies) were recovered from a temp scratchpad
(`...\Temp\claude\s\344348020882\scratchpad`), consolidated into
`docs/pbr-plan.md`, and the copies under `docs/pbr-history/` were deleted on
14 December 2026 at the user's request. Everything worth keeping is in the
plan; treat the temp scratchpad as gone.
