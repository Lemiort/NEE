#include "SkinPalette.hpp"

#include <stdexcept>
#include <utility>

#include "BakedClips.hpp"
#include "Mesh.hpp"

SkinPalette::~SkinPalette() {
    if (buffer_ != 0) {
        glDeleteBuffers(1, &buffer_);
    }
    if (zeroPoses_ != 0) {
        glDeleteBuffers(1, &zeroPoses_);
    }
}

SkinPalette::SkinPalette(SkinPalette&& other) noexcept
    : buffer_(std::exchange(other.buffer_, 0)),
      zeroPoses_(std::exchange(other.zeroPoses_, 0)),
      bounds_(std::exchange(other.bounds_, Bounds{})) {}

SkinPalette& SkinPalette::operator=(SkinPalette&& other) noexcept {
    if (this != &other) {
        if (buffer_ != 0) {
            glDeleteBuffers(1, &buffer_);
        }
        if (zeroPoses_ != 0) {
            glDeleteBuffers(1, &zeroPoses_);
        }
        buffer_ = std::exchange(other.buffer_, 0);
        zeroPoses_ = std::exchange(other.zeroPoses_, 0);
        bounds_ = std::exchange(other.bounds_, Bounds{});
    }
    return *this;
}

void SkinPalette::Update(const Mesh& mesh,
                         std::span<const glm::mat4> jointMatrices) {
    bounds_ = mesh.GetPosedBounds(jointMatrices);
    if (buffer_ == 0) {
        glCreateBuffers(1, &buffer_);
        if (buffer_ == 0) {
            throw std::runtime_error("Cannot create skin palette buffer");
        }
    }
    if (zeroPoses_ == 0) {
        glCreateBuffers(1, &zeroPoses_);
        if (zeroPoses_ == 0) {
            throw std::runtime_error("Cannot create skin pose buffer");
        }
        // Joint indices pass through and no frame blends, so the pose of a
        // palette draw is the mesh's own.
        const InstancePose zero{};
        glNamedBufferData(zeroPoses_, sizeof(InstancePose), &zero,
                          GL_STATIC_DRAW);
    }
    glNamedBufferData(buffer_,
                      static_cast<GLsizeiptr>(jointMatrices.size_bytes()),
                      jointMatrices.data(), GL_STREAM_DRAW);
}

void SkinPalette::Bind() const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kBinding, buffer_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kPoseBinding, zeroPoses_);
}
