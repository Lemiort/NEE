#include "MeshInstanceRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <glm/geometric.hpp>
#include <limits>
#include <optional>
#include <stdexcept>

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
}  // namespace

MeshInstanceRenderer::~MeshInstanceRenderer() {
    if (buffer_ != 0) glDeleteBuffers(1, &buffer_);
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
        // Each skinned mesh has a pose of its own, so they draw one by one.
        while (!command.skin && end < visible_.size() &&
               !visible_[end].command.get().skin &&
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
                command.mesh.get().DrawGeometry(
                    single.world, single.normal, bindings, 0, 1, single.skin,
                    command.part, visible_[index].lod);
                ++counts.drawCalls;
                counts.trianglesDrawn += command.mesh.get().GetNumFaces(
                    visible_[index].lod, command.part);
            }
        } else {
            instances_.clear();
            for (std::size_t index = begin; index < end; ++index) {
                instances_.push_back({visible_[index].command.get().world,
                                      visible_[index].command.get().normal});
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
            command.mesh.get().DrawGeometry(
                command.world, command.normal, bindings, buffer_,
                static_cast<GLsizei>(instances_.size()), std::nullopt,
                command.part, first.lod);
            ++counts.drawCalls;
            counts.trianglesDrawn +=
                command.mesh.get().GetNumFaces(first.lod, command.part) *
                instances_.size();
        }
        begin = end;
    }
    return counts;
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
