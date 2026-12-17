#ifndef LIGHT_SHADOW_MATRICES_HPP_INCLUDED
#define LIGHT_SHADOW_MATRICES_HPP_INCLUDED

#include <array>
#include <cstddef>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float3.hpp>

class Camera;
class DirectionalLight;
class SpotLight;

// World radius the directional shadow box fits around the camera: geometry
// beyond it falls off the map and casts no shadow.
inline constexpr float kShadowFitRadius = 50.0F;

// A zero or negative near plane would flip the projection and fold the map
// inside out.
inline constexpr float kShadowNearClip = 0.05F;

// Orthographic view-projection of the sun's view, fitted to the camera
// frustum: centred on the camera, covering its eight corners, every axis
// clamped to `fitRadius`. A zero direction yields the identity.
[[nodiscard]] glm::mat4 DirectionalLightShadowMatrix(
    const DirectionalLight& light, const Camera& camera,
    float fitRadius = kShadowFitRadius);

// Perspective view-projection of a spot light's view: the outer cone as the
// field of view, the cone's range as the far plane, aspect one. A light
// without a direction yields the identity.
[[nodiscard]] glm::mat4 SpotLightShadowMatrix(const SpotLight& light);

// A cube map has exactly six faces.
inline constexpr std::size_t kCubeFaceCount = 6;

// The six face view-projections in +X, -X, +Y, -Y, +Z, -Z order: a
// 90-degree perspective per face; the +-Y faces look along +-Z for up.
[[nodiscard]] std::array<glm::mat4, kCubeFaceCount> PointLightCubeMatrices(
    const glm::vec3& position, float nearZ, float farZ);

#endif  // LIGHT_SHADOW_MATRICES_HPP_INCLUDED
