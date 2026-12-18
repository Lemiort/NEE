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

// The light-space bounds of a camera-frustum slice: its eight corners,
// where the slice's two depth planes cut the frustum, bounded from the
// camera position along the light's right, up and aim axes.
struct FrustumSliceBox {
    float minX, maxX;
    float minY, maxY;
    float minDepth, maxDepth;
};

// The eight frustum corners between two view depths, unprojected through
// the inverse view-projection and bounded in the light's axes. A perspective
// frustum's cross-section scales with its depth, so each corner sits on the
// eye ray through the near-plane corner at the same NDC xy.
FrustumSliceBox FitFrustumSlice(const Camera& camera, const glm::vec3& aim,
                                const glm::vec3& right,
                                const glm::vec3& lightUp, float lowDepth,
                                float highDepth) {
    const glm::vec3 eye = camera.GetPos();
    const glm::mat4 inverseViewProjection =
        glm::inverse(camera.GetViewProjectionMatrix());
    std::array<glm::vec3, 4> nearCorners{};
    std::size_t corner = 0;
    for (const glm::vec2 xy : {glm::vec2{-1.0F, -1.0F},
                               glm::vec2{1.0F, -1.0F},
                               glm::vec2{-1.0F, 1.0F},
                               glm::vec2{1.0F, 1.0F}}) {
        const glm::vec4 world =
            inverseViewProjection * glm::vec4(xy.x, xy.y, -1.0F, 1.0F);
        nearCorners[corner++] = glm::vec3(world) / world.w;
    }
    FrustumSliceBox box{};
    box.minX = std::numeric_limits<float>::max();
    box.maxX = std::numeric_limits<float>::lowest();
    box.minY = std::numeric_limits<float>::max();
    box.maxY = std::numeric_limits<float>::lowest();
    box.minDepth = std::numeric_limits<float>::max();
    box.maxDepth = std::numeric_limits<float>::lowest();
    const float nearZ = camera.GetZNear();
    for (float depth : {lowDepth, highDepth}) {
        const float scale = depth / nearZ;
        for (const glm::vec3& nearCorner : nearCorners) {
            const glm::vec3 relative = (nearCorner - eye) * scale;
            const float x = glm::dot(relative, right);
            const float y = glm::dot(relative, lightUp);
            const float distance = glm::dot(relative, aim);
            box.minX = std::min(box.minX, x);
            box.maxX = std::max(box.maxX, x);
            box.minY = std::min(box.minY, y);
            box.maxY = std::max(box.maxY, y);
            box.minDepth = std::min(box.minDepth, distance);
            box.maxDepth = std::max(box.maxDepth, distance);
        }
    }
    return box;
}

// Snaps one light-space axis onto the map's texel grid: the grid's zero
// sits at the light-space origin, so a static world point keeps its texel
// while the camera moves and shadows do not shimmer. The low edge falls to
// its grid line and the high edge rises to its, so the box keeps holding
// the slice; a non-positive resolution skips the snap.
void SnapAxisToTexelGrid(float& low, float& high, int resolution) {
    if (resolution <= 0) {
        return;
    }
    const float texelSize = (high - low) / static_cast<float>(resolution);
    low = std::floor(low / texelSize) * texelSize;
    high = std::ceil(high / texelSize) * texelSize;
}

// The view depth the shader samples cascade `cascade` down to: its low
// bounding split, widened by the fade band the shader blends in from
// below - the same fraction of the lower cascade's span the selection
// uses.
float CascadeFitLowDepth(
    const std::array<float, kDirectionalShadowCascades + 1>& splits,
    std::size_t cascade) {
    if (cascade == 0) {
        return splits[0];
    }
    return splits[cascade] - kShadowCascadeFadeFraction *
                                 (splits[cascade] - splits[cascade - 1]);
}

// The band extension at the cascade's high bounding split, a fraction of
// the higher cascade's span; the last cascade's slice ends at the far
// plane.
float CascadeFitHighDepth(
    const std::array<float, kDirectionalShadowCascades + 1>& splits,
    std::size_t cascade) {
    if (cascade + 2 >= splits.size()) {
        return splits[cascade + 1];
    }
    return splits[cascade + 1] + kShadowCascadeFadeFraction *
                                     (splits[cascade + 2] - splits[cascade + 1]);
}
}  // namespace

std::array<float, kDirectionalShadowCascades + 1> CascadeSplitDepths(
    float nearZ, float farZ) {
    const float safeNear = std::max(nearZ, 1e-4F);
    const float safeFar = std::max(farZ, safeNear + 1e-4F);
    std::array<float, kDirectionalShadowCascades + 1> splits{};
    const float logRatio = std::log(safeFar / safeNear);
    for (std::size_t split = 0; split < splits.size(); ++split) {
        const float step =
            static_cast<float>(split) /
            static_cast<float>(kDirectionalShadowCascades);
        splits[split] = safeNear * std::exp(logRatio * step);
    }
    // The loop's exp/log round trip can miss the clip planes by a float's
    // width; pin the endpoints so the boundaries sit exactly on them.
    splits.front() = safeNear;
    splits.back() = safeFar;
    return splits;
}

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

    const FrustumSliceBox slice = FitFrustumSlice(
        camera, aim, right, lightUp, camera.GetZNear(), camera.GetZFar());

    // Centre the box on the camera, clamped to the fit radius.
    const auto halfExtent = [fitRadius](float low, float high) {
        const float reach = std::max(std::max(-low, high), kMinHalfExtent);
        return std::clamp(reach, kMinHalfExtent, fitRadius);
    };
    const float halfX = halfExtent(slice.minX, slice.maxX);
    const float halfY = halfExtent(slice.minY, slice.maxY);
    const float halfZ = halfExtent(slice.minDepth, slice.maxDepth);

    const glm::mat4 view = glm::lookAtRH(eye, eye + aim, up);
    // orthoRH_NO maps eye-space z = -zNear to -1 and z = -zFar to +1, so
    // stored depth grows away from the sun.
    const glm::mat4 projection =
        glm::orthoRH_NO(-halfX, halfX, -halfY, halfY, -halfZ, halfZ);
    return projection * view;
}

std::array<glm::mat4, kDirectionalShadowCascades>
DirectionalShadowCascadeMatrices(const DirectionalLight& light,
                                 const Camera& camera, int resolution) {
    std::array<glm::mat4, kDirectionalShadowCascades> matrices =
        IdentityMatrices<kDirectionalShadowCascades>();
    const glm::vec3 direction = light.GetDirection();
    if (!HasUsableDirection(direction)) {
        return matrices;
    }
    const glm::vec3 aim = glm::normalize(direction);
    const glm::vec3 up = LightCameraUp(aim);
    // The same basis lookAtRH builds: right-handed, aim along -Z.
    const glm::vec3 right = glm::normalize(glm::cross(aim, up));
    const glm::vec3 lightUp = glm::cross(right, aim);
    const glm::vec3 eye = camera.GetPos();
    const float nearZ = camera.GetZNear();
    const float farZ = camera.GetZFar();
    const glm::mat4 view = glm::lookAtRH(eye, eye + aim, up);
    const std::array<float, kDirectionalShadowCascades + 1> splits =
        CascadeSplitDepths(nearZ, farZ);

    for (std::size_t cascade = 0; cascade < kDirectionalShadowCascades;
         ++cascade) {
        // The shader samples the cascade across the fade bands at its
        // bounding splits too, so fit the box to the widened slice; a box
        // held only to the plain slice lets a band receiver fall outside
        // it and come back fully lit.
        const float lowDepth =
            std::clamp(CascadeFitLowDepth(splits, cascade), nearZ, farZ);
        const float highDepth =
            std::clamp(CascadeFitHighDepth(splits, cascade), lowDepth, farZ);
        const FrustumSliceBox slice =
            FitFrustumSlice(camera, aim, right, lightUp, lowDepth, highDepth);
        // The slice's bounds sit relative to the camera; the texel grid
        // anchors at the light-space origin, so snap in absolute
        // coordinates and shift back into the view's frame afterwards.
        const float eyeX = glm::dot(eye, right);
        const float eyeY = glm::dot(eye, lightUp);
        float lowX = slice.minX + eyeX;
        float highX = slice.maxX + eyeX;
        float lowY = slice.minY + eyeY;
        float highY = slice.maxY + eyeY;
        SnapAxisToTexelGrid(lowX, highX, resolution);
        SnapAxisToTexelGrid(lowY, highY, resolution);
        // The occluder sits between its receiver and the sun, so it can
        // lie on the slice's sun side - behind the camera, outside every
        // frustum corner - and a corner-fitted box drops it, leaving the
        // receiver an empty texel. Extend toward the sun by the slice's
        // reach, floored at the fit radius: the geometric splits leave the
        // closest cascade's slice too shallow to reach occluders behind
        // the camera. Only the depth axis grows; widening the lateral ones
        // would enlarge the texels and pixelise the shadows.
        const float sunSideReach =
            std::max(slice.maxDepth - slice.minDepth, kShadowFitRadius);
        // orthoRH_NO maps eye-space z = -zNear to -1 and z = -zFar to +1,
        // so stored depth grows away from the sun.
        const glm::mat4 projection = glm::orthoRH_NO(
            lowX - eyeX, highX - eyeX, lowY - eyeY, highY - eyeY,
            slice.minDepth - sunSideReach, slice.maxDepth);
        matrices[cascade] = projection * view;
    }
    return matrices;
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
