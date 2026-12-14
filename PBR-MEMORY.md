# PBR migration — session memory (NEE)

> Quick ramp-up context for a future agent session continuing NEE's physically
> based rendering (PBR) migration. The full plan and status are in
> `docs/pbr-plan.md`. This file is the short version — read the plan for detail.

*Last updated: 14 December 2026.*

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

- Steps 1–3 are code-complete **and verified**: each branch builds clean and
  passes its full test suite (102/102, 107/107, 123/123 via ctest, 14 December
  2026). They are still local only — **not pushed, no PRs** (user instruction).
  Steps 4–8 not started.
- Step 5 is the first visible change; steps 1–4 are groundwork only.

## Branches (all local, none pushed, no PRs)

- `docs-pbr-plan` = `d4cff8c` (plan + memory + doc pointers; parent `6aba2ca`, whose parent is `0daf97b`; NOT an ancestor of the stack)
- `engine-hdr-frame-path` = `396150c` (step 1; parent `0daf97b`)
- `engine-linear-color` = `9cd5ec1` (step 2; parent `396150c`)
- `engine-pbr-reference` = `e06727b` (step 3; parent `9cd5ec1`) — checked out in worktree `NEE-pbr`
- `origin/master` = `0daf97b`. The stack is linear on top of it.
- Local `master` is 27 commits behind `origin/master`; base everything on `origin/master`.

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
3. Push the branches (or `git bundle`) to a remote — they are local only.
   **On hold per user instruction: do not push yet.**
4. Open PRs in stack order (plan branch first, or rebase the stack onto it).
5. Start step 4 with task t10 (`include/PhotometricUnits.hpp`).

## How the work is executed

Scoped task prompts go to a coding agent; each carried an exact file list
("no others"), exact formulas/API, exact tests with tolerances, and "do not run
cmake, the build, or git". The orchestrating session reviews, builds, runs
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
  is git-ignored). A future `conan install` may rewrite it and bring the
  duplicate back; the fix is documented in `AGENTS.md`.

## Where the raw history went

The 13 December session's raw artifacts (task prompts, agent transcripts,
commit messages, PR bodies) were recovered from a temp scratchpad
(`...\Temp\claude\s\344348020882\scratchpad`), consolidated into
`docs/pbr-plan.md`, and the copies under `docs/pbr-history/` were deleted on
14 December 2026 at the user's request. Everything worth keeping is in the
plan; treat the temp scratchpad as gone.