#include "SkinPalette.hpp"

#include <stdexcept>
#include <utility>

#include "Mesh.hpp"

SkinPalette::~SkinPalette() {
    if (buffer_ != 0) {
        glDeleteBuffers(1, &buffer_);
    }
}

SkinPalette::SkinPalette(SkinPalette&& other) noexcept
    : buffer_(std::exchange(other.buffer_, 0)),
      bounds_(std::exchange(other.bounds_, Bounds{})) {}

SkinPalette& SkinPalette::operator=(SkinPalette&& other) noexcept {
    if (this != &other) {
        if (buffer_ != 0) {
            glDeleteBuffers(1, &buffer_);
        }
        buffer_ = std::exchange(other.buffer_, 0);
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
    glNamedBufferData(buffer_,
                      static_cast<GLsizeiptr>(jointMatrices.size_bytes()),
                      jointMatrices.data(), GL_STREAM_DRAW);
}

void SkinPalette::Bind() const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kBinding, buffer_);
}
