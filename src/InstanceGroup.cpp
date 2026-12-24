#include "InstanceGroup.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cstddef>
#include <glm/geometric.hpp>
#include <stdexcept>
#include <utility>

#include "BakedClips.hpp"
#include "Bounds.hpp"
#include "Material.hpp"
#include "Mesh.hpp"

namespace {
// The glDrawElementsIndirect command: count, instanceCount, firstIndex,
// baseVertex, baseInstance. Everything but the instance count is the
// group's; the GPU copies the level's visible count into it after each
// culling.
constexpr std::size_t kIndirectCommandWords = 5;
}  // namespace

InstanceGroup::InstanceGroup(
    const Mesh& mesh,
    std::span<const std::shared_ptr<const Material>> materials)
    : mesh_(mesh) {
    Init(materials, nullptr);
}

InstanceGroup::InstanceGroup(
    const Mesh& mesh,
    std::span<const std::shared_ptr<const Material>> materials,
    std::reference_wrapper<const BakedClips> clips)
    : mesh_(mesh) {
    Init(materials, &clips.get());
}

void InstanceGroup::Init(
    std::span<const std::shared_ptr<const Material>> materials,
    const BakedClips* clips) {
    clips_ = clips;
    const std::size_t parts = mesh_.get().GetParts().size();
    if (materials.size() != parts ||
        std::ranges::any_of(materials, [](const auto& material) {
            return material == nullptr;
        })) {
        throw std::invalid_argument(
            "An instance group takes one material per part");
    }
    materials_.assign(materials.begin(), materials.end());
    partCount_ = parts;
    levelCount_ = mesh_.get().GetNumLods() + 1;
    if (levelCount_ > kMaxGroupLods) {
        throw std::invalid_argument(
            "An instance group has more levels than it supports");
    }
    for (std::size_t level = 1; level < levelCount_; ++level) {
        lodErrors_.push_back(mesh_.get().GetLodError(level));
    }
    if (clips != nullptr && clips->GetClipCount() > kMaxGroupClips) {
        throw std::invalid_argument(
            "An instance group has more clips than it supports");
    }

    // The sphere around the group's bounds: the clips' boxes when the group
    // poses its instances, else the mesh's.
    Bounds bounds = mesh_.get().GetBounds();
    if (clips != nullptr) {
        bounds = Bounds{};
        for (std::size_t clip = 0; clip < clips->GetClipCount(); ++clip) {
            bounds.Grow(clips->GetClipBounds(clip));
        }
    }
    sphereCenter_ = (bounds.min + bounds.max) * 0.5F;
    sphereRadius_ = glm::length((bounds.max - bounds.min) * 0.5F);
    zeroCounts_.assign(levelCount_, 0);

    glCreateBuffers(1, &instanceBuffer_);
    glCreateBuffers(1, &visibleBuffer_);
    glCreateBuffers(1, &indirectBuffer_);
    if (instanceBuffer_ == 0 || visibleBuffer_ == 0 || indirectBuffer_ == 0) {
        throw std::runtime_error("Cannot create instance group buffers");
    }
}

InstanceGroup::~InstanceGroup() {
    if (instanceBuffer_ != 0) glDeleteBuffers(1, &instanceBuffer_);
    if (visibleBuffer_ != 0) glDeleteBuffers(1, &visibleBuffer_);
    if (indirectBuffer_ != 0) glDeleteBuffers(1, &indirectBuffer_);
}

InstanceGroup::InstanceGroup(InstanceGroup&& other) noexcept
    : mesh_(other.mesh_),
      materials_(std::move(other.materials_)),
      clips_(std::exchange(other.clips_, nullptr)),
      partCount_(std::exchange(other.partCount_, 0)),
      levelCount_(std::exchange(other.levelCount_, 0)),
      instanceCount_(std::exchange(other.instanceCount_, 0)),
      sphereCenter_(other.sphereCenter_),
      sphereRadius_(std::exchange(other.sphereRadius_, 0.0F)),
      lodErrors_(std::move(other.lodErrors_)),
      zeroCounts_(std::move(other.zeroCounts_)),
      instanceBuffer_(std::exchange(other.instanceBuffer_, 0)),
      visibleBuffer_(std::exchange(other.visibleBuffer_, 0)),
      indirectBuffer_(std::exchange(other.indirectBuffer_, 0)),
      visibleCapacity_(std::exchange(other.visibleCapacity_, 0)) {}

InstanceGroup& InstanceGroup::operator=(InstanceGroup&& other) noexcept {
    if (this != &other) {
        if (instanceBuffer_ != 0) glDeleteBuffers(1, &instanceBuffer_);
        if (visibleBuffer_ != 0) glDeleteBuffers(1, &visibleBuffer_);
        if (indirectBuffer_ != 0) glDeleteBuffers(1, &indirectBuffer_);
        mesh_ = other.mesh_;
        materials_ = std::move(other.materials_);
        clips_ = std::exchange(other.clips_, nullptr);
        partCount_ = std::exchange(other.partCount_, 0);
        levelCount_ = std::exchange(other.levelCount_, 0);
        instanceCount_ = std::exchange(other.instanceCount_, 0);
        sphereCenter_ = other.sphereCenter_;
        sphereRadius_ = std::exchange(other.sphereRadius_, 0.0F);
        lodErrors_ = std::move(other.lodErrors_);
        zeroCounts_ = std::move(other.zeroCounts_);
        instanceBuffer_ = std::exchange(other.instanceBuffer_, 0);
        visibleBuffer_ = std::exchange(other.visibleBuffer_, 0);
        indirectBuffer_ = std::exchange(other.indirectBuffer_, 0);
        visibleCapacity_ = std::exchange(other.visibleCapacity_, 0);
    }
    return *this;
}

void InstanceGroup::Update(std::span<const GroupInstance> instances) {
    const std::size_t count = instances.size();
    GLint maxStorage = 0;
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxStorage);
    const auto maxBytes = static_cast<std::size_t>(maxStorage);
    if (count > maxBytes / sizeof(GroupInstance) ||
        levelCount_ * (count + 1) > maxBytes / sizeof(std::uint32_t)) {
        throw std::length_error(
            "Instance group exceeds the shader storage limits");
    }
    if (clips_ != nullptr) {
        const std::size_t clipCount = clips_->GetClipCount();
        for (const GroupInstance& instance : instances) {
            if (instance.clip >= clipCount) {
                throw std::out_of_range("The baked clips have no such clip");
            }
        }
    }
    instanceCount_ = count;
    glNamedBufferData(instanceBuffer_,
                      static_cast<GLsizeiptr>(count * sizeof(GroupInstance)),
                      instances.data(), GL_DYNAMIC_DRAW);
    // The counts, then room for every instance at every level.
    const std::size_t visibleBytes =
        levelCount_ * (count + 1) * sizeof(std::uint32_t);
    if (visibleCapacity_ < visibleBytes) {
        glNamedBufferData(visibleBuffer_, static_cast<GLsizeiptr>(visibleBytes),
                          nullptr, GL_DYNAMIC_DRAW);
        visibleCapacity_ = visibleBytes;
    }
    FillIndirectCommands();
}

const Material& InstanceGroup::GetPartMaterial(std::size_t part) const {
    return *materials_.at(part);
}

void InstanceGroup::FillIndirectCommands() const {
    std::vector<std::uint32_t> commands(levelCount_ * partCount_ *
                                        kIndirectCommandWords);
    for (std::size_t level = 0; level < levelCount_; ++level) {
        for (std::size_t part = 0; part < partCount_; ++part) {
            std::uint32_t* command =
                &commands[(level * partCount_ + part) * kIndirectCommandWords];
            // The indices of the part's triangles at the level; the
            // instance count is the level's visible count, which the GPU
            // copies in.
            command[0] = static_cast<std::uint32_t>(
                mesh_.get().GetNumFaces(level, part) * 3);
            command[2] = static_cast<std::uint32_t>(
                mesh_.get().GetPartFirstIndex(level, part));
            // Where the level's part of the visible list starts, past the
            // counts and the levels' shares before it.
            command[4] = static_cast<std::uint32_t>(levelCount_ +
                                                    level * instanceCount_);
        }
    }
    glNamedBufferData(
        indirectBuffer_,
        static_cast<GLsizeiptr>(commands.size() * sizeof(std::uint32_t)),
        commands.data(), GL_DYNAMIC_DRAW);
}

void InstanceGroup::Bind() const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kInstanceBinding,
                     instanceBuffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kVisibleBinding, visibleBuffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kIndirectBinding,
                     indirectBuffer_);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, indirectBuffer_);
}

void InstanceGroup::ResetCounts() const {
    glNamedBufferSubData(
        visibleBuffer_, 0,
        static_cast<GLsizeiptr>(levelCount_ * sizeof(std::uint32_t)),
        zeroCounts_.data());
}