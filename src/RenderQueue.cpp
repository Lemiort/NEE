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
void FillWork(MeshRenderCommand& command) {
    const glm::mat4 rotation = command.transform.RotationMatrix();
    command.world = command.transform.ModelMatrix(rotation);
    command.normal = command.transform.NormalMatrix(rotation);
    const Bounds* bounds;
    if (command.skin) {
        bounds = &command.skin->get().GetBounds();
    } else if (command.baked) {
        const BakedClips& clips = command.baked->clips.get();
        if (command.baked->clip >= clips.GetClipCount()) {
            throw std::out_of_range("The baked clips have no such clip");
        }
        bounds = &clips.GetClipBounds(command.baked->clip);
    } else {
        bounds = &command.mesh.get().GetBounds();
    }
    command.worldBounds = bounds->Transformed(command.world);
}
}  // namespace

void RenderQueue::SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                                   std::shared_ptr<const Material> material,
                                   SkinRef skin) {
    SubmitWhole({.mesh = mesh,
                 .transform = transform,
                 .material = std::move(material),
                 .skin = skin});
}

void RenderQueue::SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                                   std::shared_ptr<const Material> material,
                                   BakedPose pose) {
    SubmitWhole({.mesh = mesh,
                 .transform = transform,
                 .material = std::move(material),
                 .baked = pose});
}

void RenderQueue::SubmitOpaqueMesh(
    const Mesh& mesh, const Transform& transform,
    std::span<const std::shared_ptr<const Material>> materials, SkinRef skin) {
    SubmitParts({.mesh = mesh, .transform = transform, .skin = skin},
                materials);
}

void RenderQueue::SubmitOpaqueMesh(
    const Mesh& mesh, const Transform& transform,
    std::span<const std::shared_ptr<const Material>> materials,
    BakedPose pose) {
    SubmitParts({.mesh = mesh, .transform = transform, .baked = pose},
                materials);
}

void RenderQueue::SubmitWhole(MeshRenderCommand command) {
    if (command.material == nullptr) return;
    FillWork(command);
    opaqueMeshes_.push_back(command);
    command.material = nullptr;
    depthMeshes_.push_back(std::move(command));
}

void RenderQueue::SubmitParts(
    MeshRenderCommand command,
    std::span<const std::shared_ptr<const Material>> materials) {
    if (materials.size() != command.mesh.get().GetParts().size()) {
        throw std::invalid_argument("A mesh takes one material per part");
    }
    FillWork(command);
    // The depth shader ignores materials: the whole mesh casts shadows in
    // one command when every part has a material, and only the parts that
    // do otherwise.
    const bool wholeCastsShadow =
        std::ranges::find(materials, nullptr) == materials.end();
    if (wholeCastsShadow) depthMeshes_.push_back(command);
    for (std::size_t part = 0; part < materials.size(); ++part) {
        if (materials[part] == nullptr) continue;
        command.part = part;
        if (!wholeCastsShadow) depthMeshes_.push_back(command);
        opaqueMeshes_.push_back(command);
        opaqueMeshes_.back().material = materials[part];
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
    FillWork(transparentMeshes_.back());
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
