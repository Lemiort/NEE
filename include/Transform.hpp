#ifndef TRANSFORM_HPP_INCLUDED
#define TRANSFORM_HPP_INCLUDED

#include <cmath>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/trigonometric.hpp>

// Position uses world units; Euler angles use degrees in Z * Y * X order.
struct Transform {
    glm::vec3 position{0.0F};
    glm::vec3 rotationDegrees{0.0F};
    glm::vec3 scale{1.0F};

    [[nodiscard]] glm::mat4 RotationMatrix() const {
        // The product of the three axis rotations, multiplied out.
        const glm::vec3 angles = glm::radians(rotationDegrees);
        const glm::vec3 s = glm::sin(angles);
        const glm::vec3 c = glm::cos(angles);
        return {glm::vec4(c.y * c.z, c.y * s.z, -s.y, 0.0F),
                glm::vec4(s.x * s.y * c.z - c.x * s.z,
                          s.x * s.y * s.z + c.x * c.z, s.x * c.y, 0.0F),
                glm::vec4(c.x * s.y * c.z + s.x * s.z,
                          c.x * s.y * s.z - s.x * c.z, c.x * c.y, 0.0F),
                glm::vec4(0.0F, 0.0F, 0.0F, 1.0F)};
    }

    [[nodiscard]] glm::mat4 ModelMatrix(const glm::mat4& rotation) const {
        return {rotation[0] * scale.x, rotation[1] * scale.y,
                rotation[2] * scale.z, glm::vec4(position, 1.0F)};
    }

    [[nodiscard]] glm::mat4 ModelMatrix() const {
        return ModelMatrix(RotationMatrix());
    }

    [[nodiscard]] glm::mat4 NormalMatrix(const glm::mat4& rotation) const {
        constexpr float kMinimumScale = 1e-6F;
        if (std::abs(scale.x) <= kMinimumScale ||
            std::abs(scale.y) <= kMinimumScale ||
            std::abs(scale.z) <= kMinimumScale) {
            // A collapsed surface has no unique normal. Keep the orientation
            // finite and stable instead of producing infinities or NaNs.
            return rotation;
        }
        return {rotation[0] / scale.x, rotation[1] / scale.y,
                rotation[2] / scale.z, rotation[3]};
    }

    [[nodiscard]] glm::mat4 NormalMatrix() const {
        return NormalMatrix(RotationMatrix());
    }
};

#endif  // TRANSFORM_HPP_INCLUDED
