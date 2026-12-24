# NEE: New Experience Engine

[![CMake and Conan 2 CI](https://github.com/Lemiort/NEE/actions/workflows/build.yaml/badge.svg)](https://github.com/Lemiort/NEE/actions/workflows/build.yaml)

## Overview

NEE is a C++23 graphics engine using OpenGL 4.6 core and Conan 2.
Running it requires a desktop driver supporting OpenGL 4.6 and GLSL 4.60.
The system OpenGL implementation on macOS does not meet this requirement.

## Project layout

The engine builds as the static library target `nee` (alias `nee::nee`) from
`src/` and `include/`. Its public include directory, compile definitions, and
header-level dependencies (GLAD, GLM, gsl-lite) propagate to anything linking
it. The demo executable `NEE` lives in `app/`, and the unit tests in `tests/`
link the same library instead of compiling engine sources themselves.

## OpenGL resource setup

The renderer uses [Direct State Access](https://wikis.khronos.org/opengl/Direct_State_Access)
to configure named textures, buffers, framebuffers, vertex arrays, and transform
feedback objects without temporary bindings. Static mesh data is uploaded
directly from interleaved model vertices into immutable buffer storage. Mesh
vertex layouts are cached and reused for individual and instanced draws;
text, debug lines, billboards, skyboxes, and fullscreen passes own their VAOs.

Textures use sized immutable storage with explicit mip levels. Resizing render
targets creates replacement storage. Material textures bind in batches with
`glBindTextures`, and material uniforms use `glProgramUniform*` to address their
program directly. Text and instance streams retain resizable storage through
`glNamedBufferData`.

Texture uploads, texture queries, and framebuffer setup leave existing bindings unchanged.
Rendering still binds its VAO, program, render target, and texture units.
Texture `Bind` methods accept `GL_TEXTURE0 + unit` as before; they now select
the unit directly without changing the active texture selector.

## Coordinates and units

The world is right handed: +X is right, +Y is up, and the default camera looks
along -Z. Positive rotations follow the right hand rule. Front faces use
counterclockwise winding, and OpenGL clip depth is -1 to +1. Camera FOV,
object Euler angles, and spotlight cutoff are specified in degrees at the engine
API; GLM calculations use radians internally. Treat one world unit as one meter
when authoring scene values. Imported model coordinates are used as stored.

## Simulation thread

Simulation runs on its own thread at a fixed rate, so its results do not
depend on frame rate and a slow simulation step never stalls rendering.

- `FixedStepClock` turns elapsed real time into a whole number of fixed steps.
  It supports pausing, single-stepping and a time scale, caps the steps run at
  once, and clamps long gaps such as a debugger break. It reads no time source
  itself, so it is unit-tested on the CPU.
- `SimulationThread` runs a step function on a worker thread, paced by the
  clock. The step function receives only the step index and duration. Pause,
  single-step and time-scale commands are thread-safe, and an exception thrown
  by a step stops the worker and is kept for the owner to report.
- `SnapshotBuffer<T>` passes immutable snapshots from the simulation to the
  renderer. Publish one after each step; each frame, sample it one step behind
  `SimulationThread::GetTiming().estimatedSeconds` and interpolate between the
  two snapshots it returns.

The demo animates its spheres on a 20 Hz simulation thread and interpolates
the rendered rotation. P pauses or resumes the simulation and N advances it one
step while paused.

## Materials from model files

A model file with several materials becomes one mesh with a part for each.
`ModelPart::material` (`include/ModelLoader.hpp`) has the factors and texture
paths of its glTF metallic-roughness material; textures stored inside the file
are not supported. `RenderQueue::SubmitOpaqueMesh` takes one `Material` per part,
or a single one for the whole mesh.

## Sharing textures

`TextureCache` (`include/TextureCache.hpp`) loads an image once per color space
and gives the same `Texture2D` to everything that asks for it, so materials and
models can share textures by path.

- `Load` returns the texture, loading it if needed.
- `LoadAsync` decodes on an `AsyncAssetLoader` worker; `Find` returns the texture
  once it has arrived.
- `ReleaseUnused` deletes the textures nothing else holds, for example after a
  scene change.

To share a whole material, submit several meshes with the same
`std::shared_ptr<Material>`.

## Skeletal animation

`LoadSkinnedModelData` (`include/Mesh.hpp`) imports a model with its skeleton
and the animation clips its file has, if any, from glTF or any other format
assimp reads. `LoadAnimationClipData` reads clips for that skeleton from another
file, which needs no mesh. Neither makes GL calls, so both can run on a loader
thread. Animation runs on the CPU (`include/Animation.hpp`), skinning in the
vertex shader, in both pipelines and in every shadow map.

```cpp
SkinnedModelData model = LoadSkinnedModelData("models/Mannequin.glb");
// Only for clips in a file of their own.
model.animations.clips = LoadAnimationClipData("models/MannequinClips.glb",
                                               model.animations.skeleton);
Mesh mesh(material, std::move(model.mesh));
auto animations =
    std::make_shared<const AnimationSet>(std::move(model.animations));

// One of each per character; mesh and animations are shared.
Animator animator(animations);
SkinPalette palette;
animator.Play(animations->FindClip("Dance_Loop").value());

// Every frame:
animator.Advance(seconds);
palette.Update(mesh, ComputeJointMatrices(animations->skeleton,
                                          animator.GetPose()));
queue.SubmitOpaqueMesh(mesh, transform, material, palette);
```

- Clips from another file find their bones by name and are not retargeted:
  export both files from the same rig, in the same format and with the same
  settings. A model without clips stays in its rest pose.
- Empty nodes under a bone are kept as nodes of the skeleton.
- `Animator::Play` takes a fade time to blend over from the clip before it, and
  whether the clip loops.
- With a simulation thread, publish the `Pose` in a `SnapshotBuffer` and mix the
  two snapshots with `BlendPoses`.
- The queue borrows the palette, so keep it alive until the frame is drawn. The
  mesh is culled by the box around its current pose.
- Each vertex follows up to four joints. Cubic spline keys are interpolated
  linearly, and morph targets are not supported.
- A material's own geometry-pass shader poses meshes only if its vertex shader
  uses `shaders/skinning.glsl`, as `DSGeometryPass.vsh` does. It draws an
  `InstanceGroup` only if it also uses `shaders/instancing.glsl`.

## Sky

`PostProcess::SetSky` draws a procedural sky wherever no opaque mesh covers
the screen, before transparent meshes and particles. The deferred and forward
pipelines share one `PostProcess`, so its sky, bloom and tone-mapping
settings apply to whichever renders. `SkySettings`
(`include/Sky.hpp`) picks one of two models:

- **Atmosphere**: the sun's and moon's light scattered once by air (Rayleigh)
  and haze (Mie) and absorbed by ozone, marched through a spherical
  atmosphere with the planet's shadow (Earth's air by default, after
  Bruneton 2017). Blue by day, red toward the sun at dawn and dusk, a glow
  where the sun set, dark at night.
- **Gradient**: colors given by the application, from the horizon up to the
  zenith, with a glow around the sun.

Both add the sun and moon discs, stars that fade where the sky is bright, a
glow over the horizon (such as a city's light) and a cloud cover. The engine
has no clock: the application moves the sun and moon. `SkyRadiance` and
`LightThroughSky` compute the same model on the CPU, for lighting a scene by
its sky and its sun. The sky is off, and the background black, until enabled.

## Debug UI with Dear ImGui

`ImGuiOverlay` draws [Dear ImGui](https://github.com/ocornut/imgui) on top of
the engine's frames with ImGui's GLFW and OpenGL 3 backends. Create it after
your own GLFW callbacks (ImGui forwards events to them), call `BeginFrame()`
each frame before any ImGui calls and `Render()` after the scene. While
`WantsMouse()` or `WantsKeyboard()` is true, the cursor or keyboard belongs to
the UI and the application should ignore that input.

Between the two, use ImGui's own API directly (`ImGui::Begin`,
`ImGui::BeginTable`, ...). `imgui.h` is available to anything that links
`nee`.

The demo shows a debug window with FPS, the render mode, and pause, step and
time-scale controls for its animation, and picks the mannequin's animation clip.

`NEE --crowd 100000` adds that many animated mannequins beside the scene, as one
`InstanceGroup`, and starts high above them. Hold the right mouse button and
press W, with Shift to go faster, to fly down to them.

## Runtime diagnostics

The application writes logs to `NEE.log` beside the executable and to standard
error.

`SaveScreenshot` (`include/Screenshot.hpp`) writes the current framebuffer to
a PNG or JPEG file; the demo saves one to `screenshots/` when you press F12.

![Screenshot 22.08.2015](screenshots/demo_screenshot_26-08-2015.jpg)

## Building

Resolve dependencies and build Release with an LLVM-MinGW Conan profile:

```bash
conan install . --output-folder=build --build=missing -pr:a mingw
cmake --preset conan-release -DBUILD_TESTING=ON
cmake --build --preset conan-release
ctest --test-dir build/build/Release -C Release --output-on-failure
```

`conanfile.py` explicitly generates GLAD for OpenGL 4.6 core. Re-run Conan
when updating an existing checkout so the loader matches the renderer.

The `mingw` profile lives in `~/.conan2/profiles/mingw`; create it once:

```ini
[settings]
os=Windows
arch=x86_64
compiler=clang
compiler.version=22
compiler.libcxx=libc++
compiler.cppstd=23
build_type=Release

[buildenv]
CC=<llvm-mingw>/bin/clang.exe
CXX=<llvm-mingw>/bin/clang++.exe
PATH=+(path)<llvm-mingw>/bin

[conf]
tools.cmake.cmaketoolchain:generator=Ninja
```

Replace `<llvm-mingw>` with your LLVM-MinGW install directory. LLVM-MinGW ships
libc++ only, so a profile with `compiler.libcxx=libstdc++11` makes Conan
rebuild every dependency from source, and that build fails.

Run the executable from the CMake binary directory so it can find the copied
`shaders`, `textures`, `models`, `fonts`, and `config` directories.

## Using NEE in a game

NEE is a Conan package, `nee/0.1.0`. A game requires it and gets the
engine library and headers plus the libraries the engine exposes: GLM, GLAD,
gsl-lite and Dear ImGui (in NEE's own headers), GLFW for the window and
spdlog for logging. Its other dependencies (assimp, stb, glaze) stay inside
the engine. The engine's runtime assets (`shaders`, `fonts`, `models`,
`textures`) are the package's resource directory.

```python
def requirements(self):
    self.requires("nee/0.1.0")
```

```cmake
find_package(nee REQUIRED CONFIG)
target_link_libraries(my_game PRIVATE nee::nee)
```

To work on the engine and a game together, register a NEE checkout (for
example a Git submodule) as an editable package, and let Conan build it in
place:

```bash
conan editable add path/to/NEE
conan install . --build=missing --build=editable -pr:a mingw
```

Headers and assets then come straight from the checkout and the library from
its build tree (`build/Release`); rebuild that tree after editing the engine.
`conan create . -pr:a mingw` builds the package into the Conan cache and runs
`test_package`, a small program that builds against it the way a game does.
