#include "MeshInstanceRenderer.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>

#include "SkinPalette.hpp"

MeshInstanceRenderer::~MeshInstanceRenderer() {
    if (buffer_ != 0) glDeleteBuffers(1, &buffer_);
}

RenderStatistics MeshInstanceRenderer::Render(
    std::span<const MeshRenderCommand> commands,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    Shader* passShader) {
    static_assert(sizeof(InstanceData) == 2 * sizeof(glm::mat4));
    RenderStatistics counts;
    visible_.clear();
    for (const MeshRenderCommand& command : commands) {
        if (!frustum.Intersects(command.worldBounds)) {
            ++counts.meshesCulled;
            continue;
        }
        visible_.emplace_back(command);
    }
    counts.meshesDrawn = visible_.size();
    std::ranges::stable_sort(
        visible_, [](const MeshRenderCommand& a, const MeshRenderCommand& b) {
            const auto* meshA = &a.mesh.get();
            const auto* meshB = &b.mesh.get();
            if (meshA != meshB) return std::less<const Mesh*>{}(meshA, meshB);
            const auto* materialA = a.material.get();
            const auto* materialB = b.material.get();
            if (materialA != materialB)
                return std::less<const Material*>{}(materialA, materialB);
            return a.part < b.part;
        });
    for (std::size_t begin = 0; begin < visible_.size();) {
        std::size_t end = begin + 1;
        const MeshRenderCommand& first = visible_[begin];
        // Each skinned mesh has a pose of its own, so they draw one by one.
        while (!first.skin && end < visible_.size() &&
               !visible_[end].get().skin &&
               &visible_[end].get().mesh.get() == &first.mesh.get() &&
               visible_[end].get().material == first.material &&
               visible_[end].get().part == first.part)
            ++end;
        // A command without a material, as the depth list's have, draws with
        // the pass's shader.
        if (first.material == nullptr) {
            passShader->Use();
        } else if (passShader != nullptr) {
            first.material->UseWithShader(*passShader, 1.0F);
        } else {
            first.material->Use(1.0F);
        }
        if (end - begin == 1 || bindings.instanceWorld < 0 ||
            bindings.instanceRotation < 0 || bindings.instanced < 0) {
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& command = visible_[index];
                first.mesh.get().DrawGeometry(command.world, command.normal,
                                              bindings, 0, 1, command.skin,
                                              first.part);
                ++counts.drawCalls;
            }
        } else {
            instances_.clear();
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& command = visible_[index];
                instances_.push_back({command.world, command.normal});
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
            first.mesh.get().DrawGeometry(
                first.world, first.normal, bindings, buffer_,
                static_cast<GLsizei>(instances_.size()), std::nullopt,
                first.part);
            ++counts.drawCalls;
        }
        begin = end;
    }
    return counts;
}

RenderStatistics MeshInstanceRenderer::RenderBatches(
    std::span<const std::reference_wrapper<const MeshBatch>> batches,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    Shader* passShader) {
    RenderStatistics counts;
    for (const MeshBatch& batch : batches) {
        if (batch.GetCount() == 0) continue;
        if (!frustum.Intersects(batch.GetBounds())) {
            ++counts.batchesCulled;
            continue;
        }
        if (!batch.Draw(bindings, passShader)) continue;
        ++counts.batchesDrawn;
        counts.batchInstancesDrawn += batch.GetCount();
        ++counts.drawCalls;
    }
    return counts;
}
