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

- Steps 1–3 are code-complete, **verified** (each branch builds clean and
  passes its full test suite: 102/102, 107/107, 123/123 via ctest) and
  **pushed, with PRs open in stack order** (14 December 2026): #77 (step 1,
  base `master`, carries the docs commits), #78 (step 2), #79 (step 3). A
  separate docs PR (#76) was closed the same day — the docs ride with step 1.
  Steps 4–8 not started.
- Step 5 is the first visible change; steps 1–4 are groundwork only.

## Branches (pushed 14 December 2026; PRs open in stack order)

- The stack is linear on top of `origin/master` (`0daf97b`); the docs commits
  ride inside it, so `engine-hdr-frame-path` carries the plan docs plus step 1.
- `engine-hdr-frame-path` — step 1 + docs; PR #77 → `master`
- `engine-linear-color` — step 2; PR #78 → `engine-hdr-frame-path`
- `engine-pbr-reference` — step 3; PR #79 → `engine-linear-color` — checked out
  in worktree `NEE-pbr`
- Commit hashes move with every rebase — read them from the branch log instead
  of recording them here.
- Local `master` is 27 commits behind `origin/master`; base everything on
  `origin/master`.

## Loose end (resolved)

- The `app/main.cpp` skybox edit was resolved by reverting: the file is
  byte-identical to HEAD and the `scene.SetSkybox(...)` call (line 533) is
  active again. Nothing pending.

## Next actions (in order)

1. ~~Build + `ctest` each branch of the stack~~ — done 14 December 2026:
   all three branches build clean; 102/102, 107/107 and 123/123 tests pass
   (step 3 ran in the `NEE-pbr` worktree).
2. ~~Resolve the `app/main.cpp` skybox loose end~~ — resolved by revert; the
   file matches HEAD, skybox call active.
3. ~~Push the branches~~ — done 14 December 2026 (the no-push hold was lifted
   by the user).
4. ~~Open PRs in stack order~~ — done: #77 (step 1, base `master`, carries the
   docs), #78, #79; the separate docs PR #76 was closed — docs don't need
   their own review.
5. Review and merge the stack (#77 first, then #78, #79), then start step 4
   with task t10 (`include/PhotometricUnits.hpp`).

## How the work is executed

Scoped task prompts go to a coding agent; each carried an exact file list
("no others"), exact formulas/API, exact tests with tolerances, and "do not run
cmake, the build, or Git". The orchestrating session reviews, builds, runs
`ctest`, and commits. Every shader formula gets a C++ twin and a GL
pixel-agreement test. One step per stacked branch, one PR per step.

## Gotchas

- **Mechapunk** (the game) breaks in steps 4 and 5 (light and material APIs);
  each needs a matching game change ready when the engine change merges.
- Never rely on NaN/UB in shaders: clamp before `sqrt`, wrap sqrt arguments in
  `max(..., 0.0)`. GL tests run on llvmpipe in CI and on a GPU locally.
- Pixel tests with literal expectations move at every step; derive them from
  the CPU reference instead of literals.
- Sunlit values overflow the `RGBA16F` light target (max 65504), so light,
  emissive and sky shaders must pre-expose.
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
