#include "RenderQueue.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "Mesh.hpp"

void RenderQueue::SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                                   std::shared_ptr<const Material> material,
                                   const SkinPalette* skin) {
    opaqueMeshes_.push_back({.mesh = mesh,
                             .transform = transform,
                             .material = std::move(material),
                             .skin = skin});
}

void RenderQueue::SubmitOpaqueMesh(
    const Mesh& mesh, const Transform& transform,
    std::span<const std::shared_ptr<const Material>> materials,
    const SkinPalette* skin) {
    if (materials.size() != mesh.GetParts().size()) {
        throw std::invalid_argument("A mesh takes one material per part");
    }
    for (std::size_t part = 0; part < materials.size(); ++part) {
        opaqueMeshes_.push_back({.mesh = mesh,
                                 .transform = transform,
                                 .material = materials[part],
                                 .skin = skin,
                                 .part = part});
    }
}

void RenderQueue::SubmitTransparentMesh(
    const Mesh& mesh, const Transform& transform,
    std::shared_ptr<const Material> material, float opacity,
    const SkinPalette* skin) {
    transparentMeshes_.push_back({.mesh = mesh,
                                  .transform = transform,
                                  .material = std::move(material),
                                  .layer = RenderLayer::Transparent,
                                  .opacity = std::clamp(opacity, 0.0F, 1.0F),
                                  .skin = skin});
}

void RenderQueue::SubmitBillboard(const Billboard& billboard,
                                  const glm::vec3& position) {
    billboards_.push_back({.billboard = billboard, .position = position});
}

void RenderQueue::SubmitOpaqueBatch(const MeshBatch& batch) {
    opaqueBatches_.emplace_back(batch);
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
    billboards_.clear();
    particles_.clear();
    opaqueBatches_.clear();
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

std::span<const BillboardRenderCommand> RenderQueue::GetBillboards()
    const noexcept {
    return billboards_;
}

std::span<const std::reference_wrapper<const MeshBatch>>
RenderQueue::GetOpaqueBatches() const noexcept {
    return opaqueBatches_;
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
