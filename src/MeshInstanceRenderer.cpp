#include "MeshInstanceRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <glm/geometric.hpp>
#include <limits>
#include <optional>
#include <stdexcept>

#include "BakedClips.hpp"
#include "SkinPalette.hpp"

namespace {
// The distance from a point to the nearest point of a box; 0 when the point
// lies inside or the box is empty.
float DistanceTo(const Bounds& bounds, const glm::vec3& point) {
    if (bounds.IsEmpty()) return 0.0F;
    glm::vec3 closest;
    for (int axis = 0; axis < 3; ++axis) {
        closest[axis] =
            std::clamp(point[axis], bounds.min[axis], bounds.max[axis]);
    }
    return glm::length(point - closest);
}

// The level an object draws at: the error budget in model units, worked out
// from the screen error the pass allows, then `simplerBy` levels simpler. At
// distance 0, or without a scale to speak of, the full mesh draws.
std::size_t PickLod(const Mesh& mesh, const Bounds& worldBounds, float scale,
                    const LodSettings& settings) {
    const float distance = DistanceTo(worldBounds, settings.cameraPosition);
    if (distance <= 0.0F || scale <= 0.0F) {
        return 0;
    }
    const std::size_t lod =
        mesh.SelectLod(settings.errorPerUnit * distance / scale);
    return std::min(lod + settings.simplerBy, mesh.GetNumLods());
}

float LargestScale(const Transform& transform) {
    return std::max({std::abs(transform.scale.x), std::abs(transform.scale.y),
                     std::abs(transform.scale.z)});
}

// The pose a command draws with: a skin palette, the baked clips, or none.
// Commands with different pose sources never share a draw.
const void* PoseSource(const MeshRenderCommand& command) {
    if (command.skin) return static_cast<const void*>(&command.skin->get());
    if (command.baked)
        return static_cast<const void*>(&command.baked->clips.get());
    return nullptr;
}

// The pose of one baked command: the two frames its time falls between and
// how far in. From level 4 on the mesh is small enough that the frames need
// not blend.
InstancePose BakedPoseOf(const MeshRenderCommand& command, std::size_t lod) {
    const BakedClips& clips = command.baked->clips.get();
    InstancePose pose =
        clips.SamplePose(command.baked->clip, command.baked->seconds);
    if (lod >= 4) pose.blend = 0.0F;
    return pose;
}
}  // namespace

MeshInstanceRenderer::~MeshInstanceRenderer() {
    if (buffer_ != 0) glDeleteBuffers(1, &buffer_);
    if (poseBuffer_ != 0) glDeleteBuffers(1, &poseBuffer_);
}

RenderStatistics MeshInstanceRenderer::Render(
    std::span<const MeshRenderCommand> commands,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    const LodSettings& lodSettings, Shader* passShader) {
    static_assert(sizeof(InstanceData) == 2 * sizeof(glm::mat4));
    RenderStatistics counts;
    visible_.clear();
    for (const MeshRenderCommand& command : commands) {
        if (!frustum.Intersects(command.worldBounds)) {
            ++counts.meshesCulled;
            continue;
        }
        visible_.push_back(
            {command, PickLod(command.mesh.get(), command.worldBounds,
                              LargestScale(command.transform), lodSettings)});
    }
    counts.meshesDrawn = visible_.size();
    std::ranges::stable_sort(visible_, [](const auto& a, const auto& b) {
        const auto* meshA = &a.command.get().mesh.get();
        const auto* meshB = &b.command.get().mesh.get();
        if (meshA != meshB) return std::less<const Mesh*>{}(meshA, meshB);
        const auto* materialA = a.command.get().material.get();
        const auto* materialB = b.command.get().material.get();
        if (materialA != materialB)
            return std::less<const Material*>{}(materialA, materialB);
        if (a.command.get().part != b.command.get().part)
            return a.command.get().part < b.command.get().part;
        return a.lod < b.lod;
    });
    for (std::size_t begin = 0; begin < visible_.size();) {
        std::size_t end = begin + 1;
        const VisibleCommand& first = visible_[begin];
        const MeshRenderCommand& command = first.command;
        const void* poseSource = PoseSource(command);
        // A skin palette holds one character's matrices, so palette commands
        // draw one by one; commands with the same baked clips share a draw,
        // whatever clips and times they play.
        while (!command.skin && end < visible_.size() &&
               PoseSource(visible_[end].command) == poseSource &&
               &visible_[end].command.get().mesh.get() == &command.mesh.get() &&
               visible_[end].command.get().material == command.material &&
               visible_[end].command.get().part == command.part &&
               visible_[end].lod == first.lod)
            ++end;
        // A command without a material, as the depth list's have, draws with
        // the pass's shader.
        if (command.material == nullptr) {
            passShader->Use();
        } else if (passShader != nullptr) {
            command.material->UseWithShader(*passShader, 1.0F);
        } else {
            command.material->Use(1.0F);
        }
        if (end - begin == 1 || bindings.instanceWorld < 0 ||
            bindings.instanceRotation < 0 || bindings.instanced < 0) {
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& single = visible_[index].command;
                const bool baked = single.baked.has_value();
                if (baked) {
                    poses_.clear();
                    poses_.push_back(BakedPoseOf(single, visible_[index].lod));
                    BindPoses(single.baked->clips.get());
                }
                command.mesh.get().DrawGeometry(
                    single.world, single.normal, bindings, 0, 1, single.skin,
                    command.part, visible_[index].lod, baked);
                ++counts.drawCalls;
                counts.trianglesDrawn += command.mesh.get().GetNumFaces(
                    visible_[index].lod, command.part);
            }
        } else {
            instances_.clear();
            poses_.clear();
            const BakedClips* clips =
                command.baked ? &command.baked->clips.get() : nullptr;
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& instance = visible_[index].command;
                instances_.push_back({instance.world, instance.normal});
                // The poses follow the matrices, in the same order.
                if (clips != nullptr)
                    poses_.push_back(BakedPoseOf(instance, first.lod));
            }
            if (instances_.size() > static_cast<std::size_t>(
                                        std::numeric_limits<GLsizei>::max()) ||
                instances_.size() >
                    static_cast<std::size_t>(
                        std::numeric_limits<GLsizeiptr>::max()) /
                        sizeof(InstanceData))
                throw std::length_error(
                    "Mesh instance batch exceeds GPU limits");
            if (buffer_ == 0) {
                glCreateBuffers(1, &buffer_);
                if (buffer_ == 0)
                    throw std::runtime_error(
                        "Cannot create mesh instance buffer");
            }
            glNamedBufferData(buffer_,
                              static_cast<GLsizeiptr>(instances_.size() *
                                                      sizeof(InstanceData)),
                              instances_.data(), GL_STREAM_DRAW);
            if (clips != nullptr) BindPoses(*clips);
            command.mesh.get().DrawGeometry(
                command.world, command.normal, bindings, buffer_,
                static_cast<GLsizei>(instances_.size()), std::nullopt,
                command.part, first.lod, clips != nullptr);
            ++counts.drawCalls;
            counts.trianglesDrawn +=
                command.mesh.get().GetNumFaces(first.lod, command.part) *
                instances_.size();
        }
        begin = end;
    }
    return counts;
}

void MeshInstanceRenderer::BindPoses(const BakedClips& clips) {
    clips.Bind();
    if (poseBuffer_ == 0) {
        glCreateBuffers(1, &poseBuffer_);
        if (poseBuffer_ == 0)
            throw std::runtime_error("Cannot create mesh pose buffer");
    }
    glNamedBufferData(
        poseBuffer_,
        static_cast<GLsizeiptr>(poses_.size() * sizeof(InstancePose)),
        poses_.data(), GL_STREAM_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kPoseBinding, poseBuffer_);
}

RenderStatistics MeshInstanceRenderer::RenderBatches(
    std::span<const std::reference_wrapper<const MeshBatch>> batches,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    const LodSettings& lodSettings, Shader* passShader) {
    RenderStatistics counts;
    for (const MeshBatch& batch : batches) {
        if (batch.GetCount() == 0) continue;
        if (!frustum.Intersects(batch.GetBounds())) {
            ++counts.batchesCulled;
            continue;
        }
        // One level for the whole batch: the nearest point of its bounds,
        // and the largest scale its instances carry.
        const std::size_t lod = PickLod(batch.GetMesh(), batch.GetBounds(),
                                        batch.GetLargestScale(), lodSettings);
        if (!batch.Draw(bindings, passShader, lod)) continue;
        ++counts.batchesDrawn;
        counts.batchInstancesDrawn += batch.GetCount();
        ++counts.drawCalls;
        counts.trianglesDrawn +=
            batch.GetMesh().GetNumFaces(lod) * batch.GetCount();
    }
    return counts;
}
