#ifndef LIGHT_SHADOW_MATRICES_HPP_INCLUDED
#define LIGHT_SHADOW_MATRICES_HPP_INCLUDED

#include <array>
#include <cstddef>
#include <span>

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

// A directional light's shadow splits into this many cascades, each fitted
// to its slice of the camera's depth range.
inline constexpr std::size_t kDirectionalShadowCascades = 4;

// The cascade boundaries as fractions of the camera's view depth range:
// the splits at 0 / 0.03 / 0.1 / 0.3 / 1 of near..far put most texels near
// the camera.
inline constexpr std::array<float, kDirectionalShadowCascades + 1>
    kShadowSplitRatios{0.0F, 0.03F, 0.1F, 0.3F, 1.0F};

// The cross-fade band fraction around an internal cascade boundary; mirrors
// shadow.glsl's kShadowCascadeFadeFraction so the fitted boxes cover every
// view depth the shader samples.
inline constexpr float kShadowCascadeFadeFraction = 0.15F;

// The cascades' view-projections: cascade `i`'s orthographic box fits the
// camera frustum's slice between split depths `i` and `i + 1`, widened by
// the cross-fade bands the shader blends over at the bounding splits, its
// edges snapped outward onto the map's texel grid (`resolution` texels per
// unsnapped edge) so shadows do not shimmer. No world-radius clamp - the
// cascades cover the camera's whole depth range. A zero direction yields
// identities.
[[nodiscard]] std::array<glm::mat4, kDirectionalShadowCascades>
DirectionalShadowCascadeMatrices(const DirectionalLight& light,
                                 const Camera& camera, int resolution);

// The same fitting, and fills `texelsPerDepth` with each cascade's PCSS
// scale: penumbraTexels = sunAngularSize × depthGap × ratio, where the
// ratio is the map's texel density on the receiver plane (`resolution`
// texels over the box's narrower light-space extent) times the box's
// depth span. A non-positive resolution fits no texel grid and yields
// zeros.
[[nodiscard]] std::array<glm::mat4, kDirectionalShadowCascades>
DirectionalShadowCascadeMatrices(const DirectionalLight& light,
                                 const Camera& camera, int resolution,
                                 std::span<float> texelsPerDepth);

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

// An array of identity clip matrices. Value-initialization fills zeros,
// not identities, hence the loop.
template <std::size_t Count>
[[nodiscard]] std::array<glm::mat4, Count> IdentityMatrices() {
    std::array<glm::mat4, Count> matrices{};
    for (glm::mat4& matrix : matrices) {
        matrix = glm::mat4{1.0F};
    }
    return matrices;
}

#endif  // LIGHT_SHADOW_MATRICES_HPP_INCLUDED
