# Async Loading Plan

Goal: load scene assets on background threads while the current scene keeps
rendering and animating, so the frame loop never blocks on disk or decode.
Users build an async load from the engine API; the three use cases:

1. **Startup**: a minimal scene renders from frame one while the real scene
   loads behind a status bar ("loading textures", "loading models") and an
   animated progress ring.
2. **Menu preload**: the menu stays responsive while the chosen level
   loads; play unlocks when it is done.
3. **Region preload**: interiors and regions stream in ahead of the player.

## Current state (surveyed 2026-12-18)

- The demo's loading screen is fake progress: `Application::PreInitScene`
  draws "Loading..." once, and `Application::InitRender(window, message)`
  (`app/main.cpp`) redraws a status line between the synchronous steps of
  `InitScene`. The window is frozen between those swaps and cannot animate.
- Threading idioms already exist: `SimulationThread`
  (`include/SimulationThread.hpp`) is a jthread + `stop_token` worker with
  mutex-guarded commands, timing published for the render thread, and
  failures kept as `std::exception_ptr`; `SnapshotBuffer` hands continuous
  simulation values across threads. The loader should read like its sibling.
- Asset pipelines split cleanly in principle but not in API:
  - `ModelLoader.hpp`: `LoadModel(path, ModelData&)` is pure CPU (no GL);
    only the `Mesh` constructor glues it to `glNamedBufferStorage`
    (`src/Mesh.cpp`).
  - `Texture2D::Load` (`src/Texture.cpp`) fuses `stbi_load` decode and the
    GL upload in one call.
  - `Shader`/`CreateShader` compiles on the calling thread.
- All dependencies are present: stb (decode), assimp (models), glaze (JSON,
  only if scene descriptions ever move into files), imgui (status UI). No
  new dependencies; C++23 provides `std::jthread`/`std::stop_token`.
- The demo has no main menu or region system yet; use cases 2 and 3 target
  app structure that does not exist, so v1 ships the mechanism plus use
  case 1.

## Design decisions

1. **Two-phase loading, forced by GL**: OpenGL calls must run on the thread
   that owns the context. Workers do I/O, parsing and decode and produce
   plain CPU data (`ModelData`, decoded pixels); every GL call — buffer
   storage, texture upload, shader compile — stays on the main thread. A
   worker task never touches an object that holds a GL handle.
2. **`AsyncAssetLoader`** (`include/AsyncAssetLoader.hpp`, `src/`): a small
   worker pool in the `SimulationThread` idiom. All public methods are
   called from the main thread; workers only touch internals under the
   mutex.
   - `Enqueue(label, task, onDone)`: `task` is a pure-CPU callable
     returning a payload; `onDone` receives the payload (or the failure)
     and runs on the main thread from `Poll`. Templated on the payload
     type — the queue stores bound delivery closures, no `std::any`. An
     exception thrown by `onDone` propagates out of `Poll`: an app
     callback bug stays loud instead of being swallowed.
   - `Poll(budget)`: called once per frame from the render loop, before
     rendering; processes up to `budget` finished tasks. Callbacks mutate
     scene data exactly like ordinary app code, on the main thread.
   - `GetStatus()`: `{label, done, total}` — `label` is the oldest pending
     task's label, feeding the status line. `done`/`total` are completion
     counts while `label` follows FIFO order, so under out-of-order
     completion the two can disagree; that is fine for a status line.
   - `Cancel()` discards pending tasks and queued results — a cancelled
     task's `onDone` never runs, so stale assets cannot reach a new
     scene's callbacks. In-flight tasks cannot be interrupted (stb and
     assimp do not check the stop token), so cancellation takes effect at
     task boundaries and the destructor's join may still wait for a
     running decode. The loader stays reusable: `Enqueue` works again
     after `Cancel()`, which is what a menu re-pick needs.
   - Pool size is `std::min(4, hardware_concurrency)`: decode is
     CPU-bound and more workers do not help past a few. Tests never
     depend on the pool size.
   - Started-but-undelivered tasks are capped (twice the pool size): the
     pool stops starting new tasks until `Poll` drains results, so a
     stalled render loop cannot pile decoded 4K textures (64 MB each) up
     in the queue.
3. **Budget counts payloads, not milliseconds**: a fixed completion count
   per `Poll` keeps behaviour deterministic and testable; a time budget
   would make tests timing-dependent. The default budget is 2: a task can
   mean a large GL upload, and two per frame bounds the hitch.
4. **Failures degrade per asset**: a throwing task lands in the result
   queue as `std::exception_ptr` and its `onDone` sees it — the same
   pattern as `SimulationThread::GetFailure`. The app decides per asset
   (missing texture → default material, as `LoadDemoTexture` does today).
5. **Asset seams** (small refactors, behaviour unchanged):
   - `Texture2D`: split `Load` into `DecodeImage(path, colorSpace)` (CPU,
     stb) and a `Texture2D(DecodedImage)` upload constructor; `Load`
     composes the two.
   - `Mesh`: a `Mesh(material, ModelData)` constructor keeps validation
     and upload; the path constructor becomes
     `Mesh(material, LoadModelData(path))`.
   - `MeshBatch`: `BuildMeshBatchData(bounds, transforms)` computes the
     instance matrices and bounds (CPU); a `MeshBatch(mesh, material,
     MeshBatchData)` constructor uploads them.
   - Each task owns its decoder/importer instance (stb decode is
     independent; assimp importers are safe per instance).
6. **Shaders stay main-thread, staggered**: a compile or two per frame
   during loading; GLSL compile is rarely the bottleneck. Parallel shader
   compile (`GL_PARALLEL_SHADER_COMPILE`) is a later optimization if it
   ever matters.
7. **Scene composition stays app-side in v1**: the loader deals in assets,
   not scenes. An engine `LoadScene(description)` helper (glaze JSON when
   level authors need files) comes with the second consumer, not before.
8. **`SnapshotBuffer` is not the vehicle** for one-shot results — it hands
   continuous simulation values; finished assets want a plain FIFO.
9. **Status UI**: the progress ring animates from frame time (no thread
   involvement); the status line reads `GetStatus()`. Drawn through the
   existing `ImGuiOverlay`.
10. **Use cases differ only in commit timing**: startup commits when the
    last asset lands; the menu unlocks play on completion; regions commit
    at the player's threshold and fall back to the synchronous path if the
    player arrives first.
11. **Commit is an app-side counter in v1**: the loader exposes no when-all
    primitive; the app watches `GetStatus().done == total` (or keeps its
    own counter) and assembles the scene there. A `when_all`-style helper
    arrives with the second consumer, not before.

## Subtasks (sequential; each must build clean and pass ctest)

- [x] **1. `AsyncAssetLoader` core (no GL)** — pool, `Enqueue`/`Poll`/
      `GetStatus`/`Cancel`, per-task failure delivery, join-by-declaration
      order like `SimulationThread`; CPU tests with fake tasks (new
      `tests/AsyncAssetLoaderTests.cpp` + `nee_add_test`): completion
      order independent of worker interleaving, progress counts, failure
      delivery, cancel stops the workers.
- [x] **2. Asset seams** — the `Texture2D` decode/upload split and
      `Mesh(material, ModelData)` per decision 5; the existing `Load` and
      path constructors compose the new pieces unchanged; GL tests in
      `tests/OpenGLRenderTests.cpp` pin that an async-built asset matches
      the synchronous one: pixel equality for `Texture2D(DecodedImage)`
      versus `Load`, render equality for the mesh.
- [x] **3. Demo boot screen (use case 1)** — replace the fake progress in
      `PreInitScene`/`InitScene` with a live boot scene: the render loop
      runs from frame one, the demo's models and textures load through the
      loader, the status line and progress ring read `GetStatus()`, and the
      scene assembles from the app-side completion counter (decision 11).
      Boot is self-checking: the demo counts failed tasks, and a required
      asset's failure shows an error line on the boot screen instead of
      silently assembling a half-built scene. The `--shot` capture then
      proves the assembled scene. Full build + ctest green.
- [ ] **4. Menu preload and region streaming (use cases 2-3)** — deferred
      until the app grows a menu and region triggers; the loader API
      already covers both (cancel-and-re-enqueue on a re-pick, several
      loads in flight, synchronous fallback on early arrival).

## Build / test commands (from AGENTS.md)

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```
