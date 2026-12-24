#include "RenderQueue.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "Bounds.hpp"
#include "Mesh.hpp"

namespace {
// The work matrices and world bounds every pass reads: the bounds of the
// pose — a skin's or a baked clip's — else the mesh's, moved by the world
// matrix. One rotation serves both matrices.
void FillWork(MeshRenderCommand& command, const Mesh& mesh,
              const Transform& transform) {
    const glm::mat4 rotation = transform.RotationMatrix();
    command.world = transform.ModelMatrix(rotation);
    command.normal = transform.NormalMatrix(rotation);
    const Bounds* bounds;
    if (command.skin) {
        bounds = &command.skin->get().GetBounds();
    } else if (command.baked) {
        bounds = &command.baked->clips.get().GetClipBounds(command.baked->clip);
    } else {
        bounds = &mesh.GetBounds();
    }
    command.worldBounds = bounds->Transformed(command.world);
}
}  // namespace

void RenderQueue::SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                                   std::shared_ptr<const Material> material,
                                   SkinRef skin) {
    if (material == nullptr) return;
    opaqueMeshes_.push_back({.mesh = mesh,
                             .transform = transform,
                             .material = std::move(material),
                             .skin = skin});
    FillWork(opaqueMeshes_.back(), mesh, transform);
    // The depth command repeats the one just worked out without the
    // material.
    depthMeshes_.push_back(opaqueMeshes_.back());
    depthMeshes_.back().material = nullptr;
}

void RenderQueue::SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                                   std::shared_ptr<const Material> material,
                                   BakedPose pose) {
    if (material == nullptr) return;
    if (pose.clip >= pose.clips.get().GetClipCount()) {
        throw std::out_of_range("The baked clips have no such clip");
    }
    opaqueMeshes_.push_back({.mesh = mesh,
                             .transform = transform,
                             .material = std::move(material),
                             .baked = pose});
    FillWork(opaqueMeshes_.back(), mesh, transform);
    // The depth command repeats the one just worked out without the
    // material.
    depthMeshes_.push_back(opaqueMeshes_.back());
    depthMeshes_.back().material = nullptr;
}

void RenderQueue::SubmitOpaqueMesh(
    const Mesh& mesh, const Transform& transform,
    std::span<const std::shared_ptr<const Material>> materials, SkinRef skin) {
    if (materials.size() != mesh.GetParts().size()) {
        throw std::invalid_argument("A mesh takes one material per part");
    }
    const std::size_t opaqueFirst = opaqueMeshes_.size();
    bool everyPartHasMaterial = true;
    for (std::size_t part = 0; part < materials.size(); ++part) {
        if (materials[part] == nullptr) {
            everyPartHasMaterial = false;
            continue;
        }
        opaqueMeshes_.push_back({.mesh = mesh,
                                 .transform = transform,
                                 .material = materials[part],
                                 .skin = skin,
                                 .part = part});
        FillWork(opaqueMeshes_.back(), mesh, transform);
    }
    // The depth shader ignores materials: the whole mesh casts shadows in
    // one command when every part has a material, and only the parts that
    // do otherwise. Each depth command repeats an opaque one above without
    // the material.
    if (everyPartHasMaterial) {
        depthMeshes_.push_back(opaqueMeshes_.back());
        depthMeshes_.back().material = nullptr;
        depthMeshes_.back().part = std::nullopt;
    } else {
        std::size_t opaque = opaqueFirst;
        for (std::size_t part = 0; part < materials.size(); ++part) {
            if (materials[part] == nullptr) continue;
            depthMeshes_.push_back(opaqueMeshes_[opaque++]);
            depthMeshes_.back().material = nullptr;
        }
    }
}

void RenderQueue::SubmitOpaqueMesh(
    const Mesh& mesh, const Transform& transform,
    std::span<const std::shared_ptr<const Material>> materials,
    BakedPose pose) {
    if (materials.size() != mesh.GetParts().size()) {
        throw std::invalid_argument("A mesh takes one material per part");
    }
    if (pose.clip >= pose.clips.get().GetClipCount()) {
        throw std::out_of_range("The baked clips have no such clip");
    }
    const std::size_t opaqueFirst = opaqueMeshes_.size();
    bool everyPartHasMaterial = true;
    for (std::size_t part = 0; part < materials.size(); ++part) {
        if (materials[part] == nullptr) {
            everyPartHasMaterial = false;
            continue;
        }
        opaqueMeshes_.push_back({.mesh = mesh,
                                 .transform = transform,
                                 .material = materials[part],
                                 .baked = pose,
                                 .part = part});
        FillWork(opaqueMeshes_.back(), mesh, transform);
    }
    // The depth shader ignores materials: the whole mesh casts shadows in
    // one command when every part has a material, and only the parts that
    // do otherwise. Each depth command repeats an opaque one above without
    // the material.
    if (everyPartHasMaterial) {
        depthMeshes_.push_back(opaqueMeshes_.back());
        depthMeshes_.back().material = nullptr;
        depthMeshes_.back().part = std::nullopt;
    } else {
        std::size_t opaque = opaqueFirst;
        for (std::size_t part = 0; part < materials.size(); ++part) {
            if (materials[part] == nullptr) continue;
            depthMeshes_.push_back(opaqueMeshes_[opaque++]);
            depthMeshes_.back().material = nullptr;
        }
    }
}

void RenderQueue::SubmitTransparentMesh(
    const Mesh& mesh, const Transform& transform,
    std::shared_ptr<const Material> material, float opacity, SkinRef skin) {
    transparentMeshes_.push_back({.mesh = mesh,
                                  .transform = transform,
                                  .material = std::move(material),
                                  .layer = RenderLayer::Transparent,
                                  .opacity = std::clamp(opacity, 0.0F, 1.0F),
                                  .skin = skin});
    FillWork(transparentMeshes_.back(), mesh, transform);
}

void RenderQueue::SubmitBillboard(const Billboard& billboard,
                                  const glm::vec3& position) {
    billboards_.push_back({.billboard = billboard, .position = position});
}

void RenderQueue::SubmitOpaqueBatch(const MeshBatch& batch) {
    opaqueBatches_.emplace_back(batch);
}

void RenderQueue::SubmitInstances(const InstanceGroup& group, float seconds) {
    instances_.push_back({group, seconds});
}

void RenderQueue::SubmitParticles(const ParticleSystem& particles) {
    particles_.push_back({.particles = particles});
}

void RenderQueue::SubmitText(FontLine2d text) {
    text_.push_back({.text = std::move(text)});
}

void RenderQueue::SubmitDebugLine(const DebugLineRenderCommand& line) {
    debugLines_.push_back(line);
}

void RenderQueue::Clear() noexcept {
    opaqueMeshes_.clear();
    transparentMeshes_.clear();
    depthMeshes_.clear();
    billboards_.clear();
    particles_.clear();
    opaqueBatches_.clear();
    instances_.clear();
    text_.clear();
    debugLines_.clear();
}

void RenderQueue::ClearText() noexcept { text_.clear(); }

void RenderQueue::ClearDebugLines() noexcept { debugLines_.clear(); }

std::span<const MeshRenderCommand> RenderQueue::GetOpaqueMeshes()
    const noexcept {
    return opaqueMeshes_;
}

std::span<const MeshRenderCommand> RenderQueue::GetTransparentMeshes()
    const noexcept {
    return transparentMeshes_;
}

std::span<const MeshRenderCommand> RenderQueue::GetDepthMeshes()
    const noexcept {
    return depthMeshes_;
}

std::span<const BillboardRenderCommand> RenderQueue::GetBillboards()
    const noexcept {
    return billboards_;
}

std::span<const std::reference_wrapper<const MeshBatch>>
RenderQueue::GetOpaqueBatches() const noexcept {
    return opaqueBatches_;
}

std::span<const InstanceGroupCommand> RenderQueue::GetInstances()
    const noexcept {
    return instances_;
}

std::span<const ParticleRenderCommand> RenderQueue::GetParticles()
    const noexcept {
    return particles_;
}

std::span<const TextRenderCommand> RenderQueue::GetText() const noexcept {
    return text_;
}

std::span<const DebugLineRenderCommand> RenderQueue::GetDebugLines()
    const noexcept {
    return debugLines_;
}
