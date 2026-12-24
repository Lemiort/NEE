#ifndef SKIN_PALETTE_HPP_INCLUDED
#define SKIN_PALETTE_HPP_INCLUDED

#include <glad/gl.h>

#include <functional>
#include <glm/ext/matrix_float4x4.hpp>
#include <optional>
#include <span>

#include "Bounds.hpp"

class Mesh;

// One character's joint matrices on the GPU, read by every pass that draws it
// in the frame. Update it once a frame and hand it to the RenderQueue with the
// mesh; each character sharing a mesh needs its own. Update it and destroy it
// while the OpenGL context is current.
class SkinPalette {
public:
    // The shader storage binding shaders/skinning.glsl reads.
    static constexpr GLuint kBinding = 1;

    SkinPalette() = default;
    ~SkinPalette();
    SkinPalette(const SkinPalette&) = delete;
    SkinPalette& operator=(const SkinPalette&) = delete;
    SkinPalette(SkinPalette&& other) noexcept;
    SkinPalette& operator=(SkinPalette&& other) noexcept;

    // Takes ComputeJointMatrices' result for the skeleton `mesh` is bound to.
    // Throws std::invalid_argument when the mesh uses more joints than given.
    void Update(const Mesh& mesh, std::span<const glm::mat4> jointMatrices);
    void Bind() const;
    // The box around the posed mesh, in model space, for culling.
    [[nodiscard]] const Bounds& GetBounds() const noexcept { return bounds_; }

private:
    GLuint buffer_{};
    // One pose of zeros, bound with the joint matrices so that palette draws
    // and baked draws share one shader path.
    GLuint zeroPoses_{};
    Bounds bounds_;
};

// The palette that poses a mesh; none draws the mesh as stored.
using SkinRef = std::optional<std::reference_wrapper<const SkinPalette>>;

#endif  // SKIN_PALETTE_HPP_INCLUDED
