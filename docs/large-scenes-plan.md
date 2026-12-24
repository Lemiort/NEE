# Large Scenes Plan

Goal: draw very many objects, static and skinned, from street level up to a
bird's-eye view. Targets on an RTX 5070 Ti at 1080p: 60 FPS with 100,000
visible characters first, 180 FPS (5.6 ms a frame) later; 1 million visible,
mostly as dots, as the upper limit.

The engine only draws what the game gives it. Moving characters, spawning
them, outfits and city blocks are the game's job and **out of scope**.

## How to work through this plan

1. Do one step at a time, in order. Each step is one branch off an up-to-date
   `master` and one pull request. Do not start a step before the one it needs
   is merged.
2. Read every file a step names before editing it. If the code no longer
   matches what the step says, stop and ask; do not guess.
3. Do only what the step lists. No extra features, no renames, no reformatting
   of lines you did not change.
4. After every numbered task: build, then run all tests. Fix failures before
   going on. Never weaken or delete a test to make it pass.
5. Follow `AGENTS.md`. Write comments only for what the code does not show.
6. A step is done when everything under its "is done when" is true. Tick its box
   under "Progress" in the same pull request.

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```

## Progress

- [x] Step 1. Cheaper drawing of ordinary meshes
- [ ] Step 2. LODs for all meshes
- [ ] Step 3. Baked animations and instanced skinned meshes
- [ ] Step 4. Culling and LOD choice on the GPU
- [ ] Step 5. Dots as the last LOD

## Current state (measured 2026-12-24, RTX 5070 Ti, Release)

| Scene                                   | CPU time per frame |
| --------------------------------------- | ------------------ |
| 10,000 static meshes, no shadows        | 5 ms               |
| 10,000 static meshes, sun shadows       | 19 ms              |
| 1,000 mannequins, 10 materials, shadows | 80-89 ms           |
| 1,000 mannequins, 1 material, shadows   | 8-9 ms             |
| Posing 1,000 mannequins on one thread   | 8 ms               |

Why:

- `MeshInstanceRenderer::Render` runs for the camera and again for each of the
  four shadow cascades. Every run rebuilds each object's matrices. Building
  them takes 3.6 ms per 10,000 objects, about three quarters of a run, because
  `Transform::RotationMatrix` multiplies three `glm::rotate` matrices.
- The shadow pass draws every material part on its own, although
  `shaders/shadowDepth.fsh` is empty.
- Skinned meshes are never instanced: each has its own `SkinPalette` buffer.
- There are no LODs. On the GPU, triangles are the main cost of a character;
  skinning itself is almost free (0.93 ms against 0.82 ms per 1,000
  characters), so dropping bones at a distance is **not** worth doing.

## Shader storage bindings

| Binding | Used for                      | Since  |
| ------- | ----------------------------- | ------ |
| 0       | Forward lights                | exists |
| 1       | Joint matrices                | exists |
| 2       | Which pose each instance uses | Step 3 |
| 3       | Instances of a group          | Step 4 |
| 4       | Visible instances, by level   | Step 4 |
| 5       | Indirect draw commands        | Step 4 |

---

## Step 1. Cheaper drawing of ordinary meshes

Needs: nothing. The public API stays source-compatible. This step was tried on
a copy of the repository: all 258 tests passed, and 10,000 static meshes with
shadows went from 18.9 ms to 3.2 ms (1.8 submitting, 1.3 rendering).

### 1.1 Build matrices once, without `glm::rotate`

File: `include/Transform.hpp`. Replace the body of `RotationMatrix`, and let
callers that need both matrices share one rotation:

```cpp
[[nodiscard]] glm::mat4 RotationMatrix() const {
    // The product of the three axis rotations, multiplied out.
    const glm::vec3 angles = glm::radians(rotationDegrees);
    const glm::vec3 s = glm::sin(angles);
    const glm::vec3 c = glm::cos(angles);
    return {glm::vec4(c.y * c.z, c.y * s.z, -s.y, 0.0F),
            glm::vec4(s.x * s.y * c.z - c.x * s.z,
                      s.x * s.y * s.z + c.x * c.z, s.x * c.y, 0.0F),
            glm::vec4(c.x * s.y * c.z + s.x * s.z,
                      c.x * s.y * s.z - s.x * c.z, c.x * c.y, 0.0F),
            glm::vec4(0.0F, 0.0F, 0.0F, 1.0F)};
}

[[nodiscard]] glm::mat4 ModelMatrix(const glm::mat4& rotation) const {
    return {rotation[0] * scale.x, rotation[1] * scale.y,
            rotation[2] * scale.z, glm::vec4(position, 1.0F)};
}
```

- Add `NormalMatrix(const glm::mat4& rotation)` the same way: the columns
  divided by the scale. Keep the existing check for a scale near zero, which
  returns the rotation.
- `ModelMatrix()` and `NormalMatrix()` stay and call the new overloads with
  `RotationMatrix()`.

### 1.2 Work matrices and bounds out when submitting

Files: `include/RenderQueue.hpp`, `src/RenderQueue.cpp`.

- Add to `MeshRenderCommand`: `glm::mat4 world`, `glm::mat4 normal` and
  `Bounds worldBounds`.
- Fill them in every `Submit...Mesh` function through one helper in the
  anonymous namespace. The bounds are the skin's when there is a skin, else the
  mesh's, moved by `world`.
- For opaque meshes, skip null materials here instead of in the renderer.
- Say in the comment above `MeshRenderCommand` that a skin must be updated
  before it is submitted, because its bounds are now read then.

### 1.3 A separate list for shadows

Files: the same two, and `src/ShadowPass.cpp`.

- Add `GetDepthMeshes()`, backed by a new vector `depthMeshes_`. Its commands
  have no material.
- A mesh submitted with one material per part adds **one** command without a
  part when no material is null; otherwise one command per part that has a
  material.
- Clear the vector in `Clear()`.
- `ShadowPass::RenderDepthScene` uses `GetDepthMeshes()` instead of
  `GetOpaqueMeshes()`.

### 1.4 Draw from the prepared matrices

Files: `include/Mesh.hpp`, `src/Mesh.cpp`, `src/MeshInstanceRenderer.cpp` and
its header.

- Split `Mesh::Draw`: everything after choosing the material moves to a new
  public `DrawGeometry(world, normal, bindings, instanceBuffer, instanceCount,
skin, part)`, which draws in the shader already in use. `Draw` sets the
  material, then calls it.
- In `MeshInstanceRenderer::Render`, cull with `command.worldBounds`, keep a
  `std::vector<std::reference_wrapper<const MeshRenderCommand>>` of the visible
  commands, and sort it by mesh, material and part.
- Set the material once per group of equal commands: `passShader->Use()` when
  the command has no material, `UseWithShader` with a pass shader, else `Use`.
- Fill the instance buffer from `command.world` and `command.normal`.

### 1.5 Tests and benchmark

- `tests/MathMigrationTests.cpp`: for several angles and scales, including
  negative ones, the new matrices equal the `glm::rotate` product to within
  `1e-5`.
- `tests/OpenGLRenderTests.cpp`: a mesh with two parts adds one depth command;
  with one null material it adds one command for the other part.
- Add `DISABLED_BenchmarkStaticMeshes` next to them. GoogleTest compiles tests
  named `DISABLED_` but does not run them by default. It submits and renders
  1,000, 10,000 and 100,000 small spheres in 9 materials, with and without sun
  shadows, and prints the median CPU time over 30 frames. Call `glFinish()`
  before each timed frame. Run it with:

```bash
cd build/build/Release
./tests/opengl_render_tests.exe --gtest_also_run_disabled_tests \
  --gtest_filter='*DISABLED_Benchmark*'
```

### Step 1 is done when

- All tests pass and the demo looks the same as before.
- 10,000 static meshes with shadows take less than 5 ms of CPU time, submitting
  included. Put before and after numbers in the pull request.

---

## Step 2. LODs for all meshes

Needs: step 1.

### Step 2 design

- A LOD is a second, shorter list of indices over the **same vertices**. It
  works for static and skinned meshes alike and costs only index memory.
- LODs are built **once, when the model loads**, on the loader thread, by the
  meshoptimizer library. Nothing is simplified while the game runs. All four
  levels of the mannequin take about 25 ms.
- The builder reports each level's error: how far, in model units, it strays
  from the original. A level is good enough when that error covers less than
  one pixel:

```text
pixelsPerUnit = 0.5 * viewportHeight * projection[1][1]
errorOnScreen = error * largestScale * pixelsPerUnit / distance
use the simplest level with errorOnScreen <= lodPixelError   (default 1)
```

- This is the "height on screen" rule with the limits worked out per model. For
  the mannequin it switches at about 150, 65, 15 and 6 pixels of height.
- `distance` runs from the camera to the nearest point of the object's world
  bounds, not along the view direction, so turning the camera changes nothing.
  At distance 0 use the full mesh.
- No fading and no memory of the last level: a switch changes at most a pixel.

### 2.1 Add meshoptimizer

- `conanfile.py`: `self.requires("meshoptimizer/1.3")` under the engine
  internals.
- `CMakeLists.txt`: `find_package(meshoptimizer CONFIG REQUIRED)` and
  `meshoptimizer::meshoptimizer` in the `PRIVATE` libraries of `nee`.
- Run `conan install` again as in `AGENTS.md`, with `-pr:a mingw`.

### 2.2 Build the levels

New files `include/MeshLod.hpp` and `src/MeshLod.cpp`, with one function:
`void BuildLods(ModelData& model)`. In `include/ModelLoader.hpp` add:

```cpp
struct IndexRange {
    std::uint32_t firstIndex{};
    std::uint32_t indexCount{};
};

// A simpler version of a model over the same vertices.
struct ModelLod {
    // How far it strays from the original, in the model's units.
    float error{};
    // One range per part of the model, in the same order.
    std::vector<IndexRange> parts;
};
```

and `std::vector<ModelLod> lods;` to `ModelData`: simpler and simpler, without
the original. This function was tested on seven of the repository's models:

```cpp
constexpr std::array kLodRatios{0.5F, 0.25F, 0.05F, 0.007F};
// No level may stray from the original by more than this share of its size.
constexpr float kLargestLodError = 0.2F;
// A level must save at least this share of the level before it.
constexpr float kSmallestLodSaving = 0.2F;

void BuildLods(ModelData& model) {
    if (!model.lods.empty() || model.vertices.empty()) {
        return;
    }
    std::vector<IndexRange> parts;
    for (const ModelPart& part : model.parts) {
        parts.push_back({part.firstIndex, part.indexCount});
    }
    if (parts.empty()) {
        parts.push_back({0, static_cast<std::uint32_t>(model.indices.size())});
    }
    const float* positions = model.vertices.front().position.data();
    const float* normals = model.vertices.front().normal.data();
    constexpr std::array kNormalWeights{0.5F, 0.5F, 0.5F};
    // Permissive lets hard edges and texture seams go; without it most models
    // barely shrink.
    constexpr unsigned int kOptions =
        meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute |
        meshopt_SimplifyPermissive;
    const std::size_t vertexCount = model.vertices.size();
    const float size =
        meshopt_simplifyScale(positions, vertexCount, sizeof(ModelVertex));

    std::size_t previousCount = model.indices.size();
    float previousError = 0.0F;
    for (const float ratio : kLodRatios) {
        ModelLod lod{.error = previousError};
        std::vector<std::uint32_t> levelIndices;
        for (const IndexRange& part : parts) {
            std::vector<std::uint32_t> simplified(part.indexCount);
            // The target must be whole triangles.
            const std::size_t target =
                static_cast<std::size_t>(
                    static_cast<float>(part.indexCount / 3) * ratio) * 3;
            float error = 0.0F;
            simplified.resize(meshopt_simplifyWithAttributes(
                simplified.data(), model.indices.data() + part.firstIndex,
                part.indexCount, positions, vertexCount, sizeof(ModelVertex),
                normals, sizeof(ModelVertex), kNormalWeights.data(),
                kNormalWeights.size(), nullptr, target, size, kOptions,
                &error));
            lod.error = std::max(lod.error, error);
            lod.parts.push_back(
                {static_cast<std::uint32_t>(model.indices.size() +
                                            levelIndices.size()),
                 static_cast<std::uint32_t>(simplified.size())});
            levelIndices.append_range(simplified);
        }
        if (levelIndices.empty() || lod.error > kLargestLodError * size ||
            static_cast<float>(levelIndices.size()) >
                static_cast<float>(previousCount) *
                    (1.0F - kSmallestLodSaving)) {
            break;
        }
        previousCount = levelIndices.size();
        previousError = lod.error;
        model.indices.append_range(levelIndices);
        model.lods.push_back(std::move(lod));
    }
}
```

Traps:

- The target must be a multiple of 3. With other values meshoptimizer dropped
  whole parts of the mannequin.
- Without `meshopt_SimplifyPermissive` the mannequin stops at about 2,000
  triangles, and models with hard edges do not shrink at all.
- Very simple models, such as the cube, get no levels. That is correct.

### 2.3 Use them in `Mesh`

Files: `include/Mesh.hpp`, `src/Mesh.cpp`.

- Keep the levels in the mesh, with level 0 being the original. Check their
  ranges like those of the parts.
- `GetNumFaces()` and drawing the whole mesh must now cover **level 0 only**.
  Today both use every index in the buffer. Update the comment on
  `ModelData::parts` that says the parts cover all indices.
- Each level's parts lie next to each other, so a whole level is one draw.
- Add `std::size_t lod = 0` to `DrawGeometry`.
- Add `SelectLod(float allowedError)`, returning the last level whose error is
  not larger.

### 2.4 Choose the level per object

- `include/SceneView.hpp`: add `float lodPixelError{1.0F}` as the last member.
  0 switches LODs off; larger values trade quality for speed.
- `MeshInstanceRenderer::Render` takes a small struct with the camera position
  and `lodPixelError / pixelsPerUnit`. After culling, choose each command's
  level and add it to the sort key and to the check for equal commands.
- The shadow pass uses the **camera's** position too, not the light's. Use the
  same level as the camera in the first two cascades and one level simpler in
  the others.
- A `MeshBatch` gets one level for the whole batch, from its bounds.
- Transparent meshes stay at level 0.
- `RenderStatistics`: add `trianglesDrawn`.

### 2.5 Demo and tests

- Demo: call `BuildLods` in the loader tasks in `app/main.cpp`, and add a
  slider for `lodPixelError` and the triangle count to the debug window.
- New `tests/MeshLodTests.cpp`: every level of the mannequin has fewer triangles
  and no smaller error than the one before, no empty parts, and ranges inside
  the index buffer; the cube gets no levels.
- `tests/OpenGLRenderTests.cpp`: a near mesh draws all triangles, a far one
  fewer, and with `lodPixelError = 0` both draw all; two objects at different
  levels are not merged into one draw.

### Step 2 is done when

- Tests pass, and screenshots of the demo with `lodPixelError` 0 and 1 show no
  visible difference. Look closely at gaps between body parts, which are
  simplified separately, and at shadows on simplified meshes.

---

## Step 3. Baked animations and instanced skinned meshes

Needs: step 2.

### Step 3 design

- **Baking** means sampling each clip 30 times a second at load and storing the
  joint matrices in one GPU buffer that all characters share. The mannequin's
  four clips take 586 KB and under 2 ms.
- Each character stores only a clip and a time. Characters with the same mesh
  and material are drawn together, whatever they play, so large groups and rare
  animations cost the same.
- `Animator` and `SkinPalette` stay for characters that need free blending.

### 3.1 Bake

New files `include/BakedClips.hpp` and `src/BakedClips.cpp`.

- A CPU function that turns an `AnimationSet` into matrices plus, per clip, its
  first frame, frame count and duration. Use `SampleClip` and
  `ComputeJointMatrices`.
- Clip `i` has `frames = max(1, ceil(duration * 30))`; frame `f` is sampled at
  `f * duration / frames`. The last frame then blends into the first.
- A class `BakedClips` that owns the buffer and, per clip, the box around the
  mesh in all its frames, from `Mesh::GetPosedBounds`.

### 3.2 Let instances choose their pose

File: `shaders/skinning.glsl`. Every mesh shader includes it, so this is the
only shader to change.

```glsl
struct InstancePose {
    uint firstJoint;   // where the current frame starts in jointMatrices
    uint secondJoint;  // where the next frame starts
    float blend;       // 0 shows only the current frame
    float padding;
};
layout(std430, binding = 2) readonly buffer InstancePoses {
    InstancePose instancePoses[];
};
```

- `SkinMatrix()` reads `instancePoses[gl_BaseInstance + gl_InstanceID]`, adds
  `firstJoint` to each joint index, and mixes in the second frame only when
  `blend > 0.0`.
- A mesh drawn with a `SkinPalette` binds a buffer holding one pose of zeros, so
  the shader has a single path.

### 3.3 Submit and draw

- `struct BakedPose { std::reference_wrapper<const BakedClips> clips;
std::size_t clip; float seconds; };` and `SubmitOpaqueMesh` overloads taking
  it instead of a `SkinRef`. The command's bounds are the clip's.
- In `MeshInstanceRenderer`, commands with the same `BakedClips` may share a
  draw. Fill and bind the pose buffer in the same order as the matrices.
- Animation LOD: from level 2 on, set `blend` to 0. Nothing else is needed.

### 3.4 Tests

- A baked frame equals `ComputeJointMatrices` of the same time; time wraps
  around at the end of a clip.
- Two characters in different clips draw the same image as the same two drawn
  with `SkinPalette`, in one draw call, in both pipelines and in the shadows.
- `DISABLED_BenchmarkSkinnedMeshes`: 1,000 and 10,000 mannequins in all four
  clips with different times.

### Step 3 is done when

- Tests pass, and 1,000 mannequins in one material use one draw call per level
  and pass.

---

## Step 4. Culling and LOD choice on the GPU

Needs: step 3. Steps 1 to 3 still handle every object on the CPU, which is fine
for thousands but not for 100,000.

### Step 4 design

- The game puts many copies of one mesh into an `InstanceGroup`. The CPU then
  submits **one** item, and a compute shader decides for every copy whether it
  is visible and at which level.
- One instance is 32 bytes. With `startSeconds`, animation needs no upload per
  frame:

```cpp
struct GroupInstance {
    glm::vec3 position;
    float scale;
    std::array<std::int16_t, 4> rotation;  // quaternion, 32767 is 1
    std::uint32_t clip;
    float startSeconds;
};
static_assert(sizeof(GroupInstance) == 32);
```

### 4.1 Compute shaders in `Shader`

- Add `ShaderType::Compute` and `computeSource_`; handle it in `AddShader` and
  `CompileAndAttachShaders`.
- Include it in `ShaderFingerprint`, in **both** places that call it. Otherwise
  every compute shader loads the same wrong program from the cache.

### 4.2 `InstanceGroup`

New files `include/InstanceGroup.hpp` and `src/InstanceGroup.cpp`.

- Made from a mesh, one material per part and, optionally, `BakedClips`.
- `Update(std::span<const GroupInstance>)` replaces all instances.
- `RenderQueue::SubmitInstances(const InstanceGroup&, float seconds)`. The
  queue borrows the group.
- Throw `std::length_error` when a buffer would exceed
  `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`.

### 4.3 The culling shader

New file `shaders/cullInstances.csh`. For each instance:

1. Make a bounding sphere from the group's bounds, position, rotation and scale.
2. Stop if it is outside one of the six frustum planes.
3. Choose the level with the formula of step 2.
4. Add 1 to that level's instance count with `atomicAdd`, and write the
   instance's index to that level's part of the visible list.

Rules:

- `layout(local_size_x = 256) in;`. Only 65,535 work groups are guaranteed, so
  with 64 the limit would be 4 million instances.
- The visible list has room for every instance at every level.
- The commands use the layout of `glDrawElementsIndirect`, one per level and
  part. All parts of a level share its count, so after culling a second small
  dispatch copies the count into their commands.
- `baseInstance` is where the level's part of the visible list starts.
- After the dispatch call `glMemoryBarrier(GL_COMMAND_BARRIER_BIT |
GL_SHADER_STORAGE_BARRIER_BIT)`.

### 4.4 Draw

- New `shaders/instancing.glsl` with `WorldMatrix()` and `NormalMatrix()`,
  included by `DSGeometryPass.vsh`, `vertexShader.vsh` and `shadowDepth.vsh` in
  place of their `instanced ? ... : ...` lines. For a group they read
  `visible[gl_BaseInstance + gl_InstanceID]` and build the matrix from the
  instance.
- For a group, `skinning.glsl` works the pose out from clip, start time and the
  frame's time.
- For each view (the camera, then each shadow map): cull, barrier, draw. The
  views can reuse the same buffers one after another.
- The CPU must never read the counts back during a frame; that would make it
  wait for the GPU. Tests may read them.

### 4.5 Tests

- A group draws the same image as its instances submitted one by one, static
  and skinned, in both pipelines and in shadows.
- Read back in a test: instances behind the camera are not counted, and every
  visible one is counted at exactly one level.
- An empty group, and one with more than 256 instances, work.
- `DISABLED_BenchmarkInstanceGroups`: 100,000 and 1,000,000 mannequins in one
  material, seen from the ground and from above, with shadows. Time the GPU
  with `GL_TIMESTAMP` queries.

### Step 4 is done when

- Tests pass, also with Mesa's software renderer in CI.
- 100,000 mannequins with shadows run at 60 FPS or better. If not, report the
  time of each pass instead of adding features.

---

## Step 5. Dots as the last LOD

Needs: step 4. In a prototype without lighting, 10 million instances seen from
above took 1.4 ms of GPU time with `GL_POINTS`.

### 5.1 Draw dots

- In the culling shader, instances less than 4 pixels high go to one more list,
  drawn by `glDrawArraysIndirect` with `GL_POINTS`.
- New `shaders/DSDots.vsh` and `shaders/DSDots.fsh`. They write the same five
  outputs as `DSGeometryPass.fsh`, so dots are lit like everything else: world
  position, average color with occlusion 1, normal straight up, metal 0 and
  roughness 1, no emission.
- Enable `GL_PROGRAM_POINT_SIZE` for the draw and disable it after.
- Dots cast no shadows. The forward pipeline has none: there the simplest mesh
  is used instead.

### 5.2 Match the meshes they replace

- The average color is worked out once per group: each part's base color times
  the smallest mip level of its texture, weighted by the part's area.
- With `h` as the height in pixels, the dot is `s = 0.55 * h` pixels wide.
  Below one pixel, draw it 1 pixel wide but keep only the share `s * s` of the
  dots, chosen by a hash of the instance's index. The crowd then keeps its
  brightness, and the same dots stay visible from frame to frame.
- 0.55 is a starting value. Adjust it until the edge between meshes and dots
  cannot be seen in a screenshot.

### 5.3 Tests

- A group far away covers about as many pixels, in about the same color, as its
  simplest mesh does.
- Nothing is drawn both as a mesh and as a dot.
- Extend the benchmark with 10,000,000 instances seen from above.

### Step 5 is done when

- Tests pass, and a slow zoom from above down to the ground shows no line where
  dots begin and no flicker while the camera stands still.

---

## Not planned

- City blocks, spawning, movement, outfits: the game's job.
- Fewer bones at a distance: skinning is almost free.
- Fading between levels: only if switching turns out to be visible.
- Hiding objects behind others (occlusion culling): only if the benchmark of
  step 4 shows it is needed.
- Posing `Animator` characters on several threads: only if a game needs
  hundreds of them.
