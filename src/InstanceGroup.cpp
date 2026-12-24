#include "InstanceGroup.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cstddef>
#include <glm/geometric.hpp>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "BakedClips.hpp"
#include "Bounds.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "Texture.hpp"

namespace {
// The glDrawElementsIndirect command: count, instanceCount, firstIndex,
// baseVertex, baseInstance. Everything but the instance count is the
// group's; the GPU copies the level's visible count into it after each
// culling.
constexpr std::size_t kIndirectCommandWords = 5;

// Mirrors shaders/dotMaterials.glsl, as std430 lays it out.
struct alignas(16) DotMaterial {
    glm::vec3 color;
    float occlusion;
    glm::vec3 emission;
    float metallic;
    float roughness;
    // The dots whose hash falls under this and not under the entry's before
    // it take this material.
    float shareEnd;
};
static_assert(sizeof(DotMaterial) == 48);
}  // namespace

InstanceGroup::InstanceGroup(
    const Mesh& mesh,
    std::span<const std::shared_ptr<const Material>> materials,
    BakedClipsRef clips)
    : mesh_(mesh), clips_(clips) {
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
    if (clips && clips->get().GetClipCount() > kMaxGroupClips) {
        throw std::invalid_argument(
            "An instance group has more clips than it supports");
    }

    // The sphere around the group's bounds: the clips' boxes when the group
    // poses its instances, else the mesh's.
    Bounds bounds = mesh_.get().GetBounds();
    if (clips) {
        bounds = Bounds{};
        for (std::size_t clip = 0; clip < clips->get().GetClipCount(); ++clip) {
            bounds.Grow(clips->get().GetClipBounds(clip));
        }
    }
    sphereCenter_ = (bounds.min + bounds.max) * 0.5F;
    sphereRadius_ = glm::length((bounds.max - bounds.min) * 0.5F);
    boundsHeight_ = bounds.max.y - bounds.min.y;
    zeroCounts_.assign(levelCount_ + 1, 0);

    glCreateBuffers(1, &instanceBuffer_);
    glCreateBuffers(1, &visibleBuffer_);
    glCreateBuffers(1, &indirectBuffer_);
    glCreateBuffers(1, &dotMaterialBuffer_);
    if (instanceBuffer_ == 0 || visibleBuffer_ == 0 || indirectBuffer_ == 0 ||
        dotMaterialBuffer_ == 0) {
        throw std::runtime_error("Cannot create instance group buffers");
    }
    FillDotMaterials();
}

InstanceGroup::~InstanceGroup() {
    if (instanceBuffer_ != 0) glDeleteBuffers(1, &instanceBuffer_);
    if (visibleBuffer_ != 0) glDeleteBuffers(1, &visibleBuffer_);
    if (indirectBuffer_ != 0) glDeleteBuffers(1, &indirectBuffer_);
    if (dotMaterialBuffer_ != 0) glDeleteBuffers(1, &dotMaterialBuffer_);
}

InstanceGroup::InstanceGroup(InstanceGroup&& other) noexcept
    : mesh_(other.mesh_),
      materials_(std::move(other.materials_)),
      clips_(std::exchange(other.clips_, std::nullopt)),
      partCount_(std::exchange(other.partCount_, 0)),
      levelCount_(std::exchange(other.levelCount_, 0)),
      instanceCount_(std::exchange(other.instanceCount_, 0)),
      sphereCenter_(other.sphereCenter_),
      sphereRadius_(std::exchange(other.sphereRadius_, 0.0F)),
      boundsHeight_(std::exchange(other.boundsHeight_, 0.0F)),
      lodErrors_(std::move(other.lodErrors_)),
      zeroCounts_(std::move(other.zeroCounts_)),
      instanceBuffer_(std::exchange(other.instanceBuffer_, 0)),
      visibleBuffer_(std::exchange(other.visibleBuffer_, 0)),
      indirectBuffer_(std::exchange(other.indirectBuffer_, 0)),
      dotMaterialBuffer_(std::exchange(other.dotMaterialBuffer_, 0)),
      visibleCapacity_(std::exchange(other.visibleCapacity_, 0)) {}

InstanceGroup& InstanceGroup::operator=(InstanceGroup&& other) noexcept {
    if (this != &other) {
        if (instanceBuffer_ != 0) glDeleteBuffers(1, &instanceBuffer_);
        if (visibleBuffer_ != 0) glDeleteBuffers(1, &visibleBuffer_);
        if (indirectBuffer_ != 0) glDeleteBuffers(1, &indirectBuffer_);
        if (dotMaterialBuffer_ != 0) glDeleteBuffers(1, &dotMaterialBuffer_);
        mesh_ = other.mesh_;
        materials_ = std::move(other.materials_);
        clips_ = std::exchange(other.clips_, std::nullopt);
        partCount_ = std::exchange(other.partCount_, 0);
        levelCount_ = std::exchange(other.levelCount_, 0);
        instanceCount_ = std::exchange(other.instanceCount_, 0);
        sphereCenter_ = other.sphereCenter_;
        sphereRadius_ = std::exchange(other.sphereRadius_, 0.0F);
        boundsHeight_ = std::exchange(other.boundsHeight_, 0.0F);
        lodErrors_ = std::move(other.lodErrors_);
        zeroCounts_ = std::move(other.zeroCounts_);
        instanceBuffer_ = std::exchange(other.instanceBuffer_, 0);
        visibleBuffer_ = std::exchange(other.visibleBuffer_, 0);
        indirectBuffer_ = std::exchange(other.indirectBuffer_, 0);
        dotMaterialBuffer_ = std::exchange(other.dotMaterialBuffer_, 0);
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
        (levelCount_ + 1) * (count + 1) > maxBytes / sizeof(std::uint32_t)) {
        throw std::length_error(
            "Instance group exceeds the shader storage limits");
    }
    GLint maxWorkGroups = 0;
    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &maxWorkGroups);
    if (count > static_cast<std::size_t>(maxWorkGroups) * kCullWorkGroupSize) {
        throw std::length_error("Instance group exceeds the culling's limit");
    }
    if (clips_) {
        const std::size_t clipCount = clips_->get().GetClipCount();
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
    // The counts of the levels and of the dots, then room for every
    // instance at every level and in the dots.
    const std::size_t visibleBytes =
        (levelCount_ + 1) * (count + 1) * sizeof(std::uint32_t);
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
    std::vector<std::uint32_t> commands((levelCount_ * partCount_ + 1) *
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
            command[4] = static_cast<std::uint32_t>(levelCount_ + 1 +
                                                    level * instanceCount_);
        }
    }
    // The dots' glDrawArraysIndirect command, after the mesh commands in
    // the same stride: one vertex, the dots' visible count which the GPU
    // copies in, no first vertex, and the dots' share of the visible list.
    // Its fifth word is unused.
    std::uint32_t* dots =
        &commands[levelCount_ * partCount_ * kIndirectCommandWords];
    dots[0] = 1;
    dots[3] = static_cast<std::uint32_t>(levelCount_ + 1 +
                                         levelCount_ * instanceCount_);
    glNamedBufferData(
        indirectBuffer_,
        static_cast<GLsizeiptr>(commands.size() * sizeof(std::uint32_t)),
        commands.data(), GL_DYNAMIC_DRAW);
}

void InstanceGroup::FillDotMaterials() const {
    const auto average = [](const std::shared_ptr<Texture2D>& texture) {
        return texture->AverageColor().value_or(glm::vec3(1.0F));
    };
    std::vector<DotMaterial> dots;
    float area = 0.0F;
    for (std::size_t part = 0; part < partCount_; ++part) {
        const Material& material = *materials_[part];
        // glTF layout: roughness in green, metallic in blue.
        const glm::vec3 metalRough =
            average(material.GetMetallicRoughnessTexture());
        area += mesh_.get().GetPartArea(part);
        dots.push_back({.color = glm::vec3(material.GetBaseColor()) *
                                 average(material.GetBaseColorTexture()),
                        .occlusion = average(material.GetOcclusionTexture()).r,
                        .emission = material.GetEmissiveColor() *
                                    average(material.GetEmissiveTexture()),
                        .metallic = metalRough.b * material.GetMetallic(),
                        .roughness = metalRough.g * material.GetRoughness(),
                        .shareEnd = area});
    }
    for (DotMaterial& dot : dots) {
        dot.shareEnd = area > 0.0F ? dot.shareEnd / area : 1.0F;
    }
    glNamedBufferStorage(
        dotMaterialBuffer_,
        static_cast<GLsizeiptr>(dots.size() * sizeof(DotMaterial)), dots.data(),
        0);
}

void InstanceGroup::Bind() const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kInstanceBinding,
                     instanceBuffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kVisibleBinding, visibleBuffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kIndirectBinding,
                     indirectBuffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kDotMaterialBinding,
                     dotMaterialBuffer_);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, indirectBuffer_);
}

void InstanceGroup::ResetCounts() const {
    glNamedBufferSubData(
        visibleBuffer_, 0,
        static_cast<GLsizeiptr>((levelCount_ + 1) * sizeof(std::uint32_t)),
        zeroCounts_.data());
}
