#include "MeshBatch.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cmath>
#include <glm/ext/matrix_float4x4.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

MeshBatchData BuildMeshBatchData(const Bounds& meshBounds,
                                 std::span<const Transform> transforms) {
    MeshBatchData data;
    data.instances.reserve(transforms.size());
    float largestScale = 0.0F;
    for (const Transform& transform : transforms) {
        const glm::mat4 world = transform.ModelMatrix();
        data.instances.push_back({world, transform.NormalMatrix()});
        data.bounds.Grow(meshBounds.Transformed(world));
        largestScale = std::max(
            largestScale,
            std::max({std::abs(transform.scale.x), std::abs(transform.scale.y),
                      std::abs(transform.scale.z)}));
    }
    data.largestScale = largestScale;
    return data;
}

MeshBatch::MeshBatch(
    const Mesh& mesh,
    gsl_lite::not_null<std::shared_ptr<const Material>> material,
    std::span<const Transform> transforms)
    : MeshBatch(mesh, std::move(material),
                BuildMeshBatchData(mesh.GetBounds(), transforms)) {}

MeshBatch::MeshBatch(
    const Mesh& mesh,
    gsl_lite::not_null<std::shared_ptr<const Material>> material,
    const MeshBatchData& data)
    : mesh_(mesh),
      material_(std::move(material)),
      count_(data.instances.size()),
      bounds_(data.bounds),
      largestScale_(data.largestScale) {
    if (count_ == 0) {
        return;
    }
    if (count_ >
            static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()) ||
        count_ >
            static_cast<std::size_t>(std::numeric_limits<GLsizeiptr>::max()) /
                sizeof(MeshBatchData::Instance)) {
        throw std::length_error("Mesh batch exceeds GPU limits");
    }
    glCreateBuffers(1, &buffer_);
    if (buffer_ == 0) {
        throw std::runtime_error("Cannot create mesh batch buffer");
    }
    glNamedBufferStorage(
        buffer_,
        static_cast<GLsizeiptr>(count_ * sizeof(MeshBatchData::Instance)),
        data.instances.data(), 0);
}

MeshBatch::~MeshBatch() {
    if (buffer_ != 0) {
        glDeleteBuffers(1, &buffer_);
    }
}

MeshBatch::MeshBatch(MeshBatch&& other) noexcept
    : mesh_(other.mesh_),
      material_(other.material_),
      buffer_(std::exchange(other.buffer_, 0)),
      count_(std::exchange(other.count_, 0)),
      bounds_(std::exchange(other.bounds_, Bounds{})),
      largestScale_(std::exchange(other.largestScale_, 0.0F)) {}

MeshBatch& MeshBatch::operator=(MeshBatch&& other) noexcept {
    if (this != &other) {
        if (buffer_ != 0) {
            glDeleteBuffers(1, &buffer_);
        }
        mesh_ = other.mesh_;
        material_ = other.material_;
        buffer_ = std::exchange(other.buffer_, 0);
        count_ = std::exchange(other.count_, 0);
        bounds_ = std::exchange(other.bounds_, Bounds{});
        largestScale_ = std::exchange(other.largestScale_, 0.0F);
    }
    return *this;
}

bool MeshBatch::Draw(const MeshShaderBindings& bindings, Shader* passShader,
                     std::size_t lod) const {
    if (count_ == 0 || bindings.instanceWorld < 0 ||
        bindings.instanceRotation < 0 || bindings.instanced < 0) {
        return false;
    }
    mesh_.get().Draw(Transform{}, *material_, bindings, 1.0F, buffer_,
                     static_cast<GLsizei>(count_), passShader, std::nullopt,
                     std::nullopt, lod);
    return true;
}
