#include "LightShadowMatrices.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "Camera.hpp"
#include "Light.hpp"
#include "SpotLightCone.hpp"

namespace {
// The smallest box half-extent, so a degenerate frustum still yields a
// usable matrix.
constexpr float kMinHalfExtent = 1e-4F;

// lookAt's cross product collapses when the aim is parallel to up, so a
// nearly vertical aim falls back to the world Z axis.
glm::vec3 LightCameraUp(const glm::vec3& aim) {
    constexpr float kParallelUp = 0.999F;
    return std::abs(aim.y) > kParallelUp ? glm::vec3{0.0F, 0.0F, 1.0F}
                                         : glm::vec3{0.0F, 1.0F, 0.0F};
}
}  // namespace

glm::mat4 DirectionalLightShadowMatrix(const DirectionalLight& light,
                                       const Camera& camera,
                                       float fitRadius) {
    const glm::vec3 direction = light.GetDirection();
    if (!HasUsableDirection(direction)) {
        return glm::mat4{1.0F};
    }
    const glm::vec3 aim = glm::normalize(direction);
    const glm::vec3 up = LightCameraUp(aim);
    // The same basis lookAtRH builds: right-handed, aim along -Z.
    const glm::vec3 right = glm::normalize(glm::cross(aim, up));
    const glm::vec3 lightUp = glm::cross(right, aim);
    const glm::vec3 eye = camera.GetPos();

    // The camera frustum's eight corners in world space, unprojected through
    // the inverse view-projection.
    const glm::mat4 inverseViewProjection =
        glm::inverse(camera.GetViewProjectionMatrix());
    float minX = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float minY = std::numeric_limits<float>::max();
    float maxY = std::numeric_limits<float>::lowest();
    float minDistance = std::numeric_limits<float>::max();
    float maxDistance = std::numeric_limits<float>::lowest();
    for (const glm::vec2 corner : {glm::vec2{-1.0F, -1.0F},
                                   glm::vec2{1.0F, -1.0F},
                                   glm::vec2{-1.0F, 1.0F},
                                   glm::vec2{1.0F, 1.0F}}) {
        for (float depth : {-1.0F, 1.0F}) {
            glm::vec4 world = inverseViewProjection *
                              glm::vec4{corner.x, corner.y, depth, 1.0F};
            world /= world.w;
            const glm::vec3 relative = glm::vec3(world) - eye;
            const float x = glm::dot(relative, right);
            const float y = glm::dot(relative, lightUp);
            const float distance = glm::dot(relative, aim);
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
            minDistance = std::min(minDistance, distance);
            maxDistance = std::max(maxDistance, distance);
        }
    }

    // Centre the box on the camera, clamped to the fit radius.
    const auto halfExtent = [fitRadius](float low, float high) {
        const float reach = std::max(std::max(-low, high), kMinHalfExtent);
        return std::clamp(reach, kMinHalfExtent, fitRadius);
    };
    const float halfX = halfExtent(minX, maxX);
    const float halfY = halfExtent(minY, maxY);
    const float halfZ = halfExtent(minDistance, maxDistance);

    const glm::mat4 view = glm::lookAtRH(eye, eye + aim, up);
    // orthoRH_NO maps eye-space z = -zNear to -1 and z = -zFar to +1, so
    // stored depth grows away from the sun.
    const glm::mat4 projection =
        glm::orthoRH_NO(-halfX, halfX, -halfY, halfY, -halfZ, halfZ);
    return projection * view;
}

glm::mat4 SpotLightShadowMatrix(const SpotLight& light) {
    const glm::vec3 direction = light.GetDirection();
    if (!HasUsableDirection(direction)) {
        return glm::mat4{1.0F};
    }
    const SpotLightCone cone = ConeOf(light);
    const glm::vec3 aim = glm::normalize(direction);
    const glm::vec3 up = LightCameraUp(aim);
    // The full outer cone angle: the map covers exactly what the light
    // reaches.
    const float fieldOfView =
        2.0F * std::acos(glm::clamp(cone.outerCos, -1.0F, 1.0F));
    // Keep the far plane past the near plane even for a token-length cone.
    const float farZ = std::max(cone.range, kShadowNearClip + kMinHalfExtent);
    const glm::vec3 position = light.GetPos();
    const glm::mat4 view = glm::lookAtRH(position, position + aim, up);
    const glm::mat4 projection =
        glm::perspectiveRH_NO(fieldOfView, 1.0F, kShadowNearClip, farZ);
    return projection * view;
}

std::array<glm::mat4, kCubeFaceCount> PointLightCubeMatrices(
    const glm::vec3& position, float nearZ, float farZ) {
    const float nearClamped = std::max(nearZ, kShadowNearClip);
    const float farClamped = std::max(farZ, nearClamped + kMinHalfExtent);
    // The +-Y faces cannot use the world Y axis as up - it is their aim -
    // so they look along +-Z instead.
    static constexpr std::array<glm::vec3, kCubeFaceCount> kFaceDirections{
        glm::vec3{1.0F, 0.0F, 0.0F},
        glm::vec3{-1.0F, 0.0F, 0.0F},
        glm::vec3{0.0F, 1.0F, 0.0F},
        glm::vec3{0.0F, -1.0F, 0.0F},
        glm::vec3{0.0F, 0.0F, 1.0F},
        glm::vec3{0.0F, 0.0F, -1.0F}};
    static constexpr std::array<glm::vec3, kCubeFaceCount> kFaceUps{
        glm::vec3{0.0F, 1.0F, 0.0F},
        glm::vec3{0.0F, 1.0F, 0.0F},
        glm::vec3{0.0F, 0.0F, -1.0F},
        glm::vec3{0.0F, 0.0F, 1.0F},
        glm::vec3{0.0F, 1.0F, 0.0F},
        glm::vec3{0.0F, 1.0F, 0.0F}};
    std::array<glm::mat4, kCubeFaceCount> matrices{};
    for (std::size_t face = 0; face < matrices.size(); ++face) {
        const glm::mat4 view = glm::lookAtRH(position,
                                             position + kFaceDirections[face],
                                             kFaceUps[face]);
        matrices[face] =
            glm::perspectiveRH_NO(glm::radians(90.0F), 1.0F, nearClamped,
                                  farClamped) *
            view;
    }
    return matrices;
}
