// CPU-only tests of the shadow light-camera matrices: no OpenGL context,
// just projecting probe points through the matrices and checking where
// they land on the map.

#include "LightShadowMatrices.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>

#include "Bounds.hpp"
#include "Camera.hpp"
#include "Light.hpp"
#include "PhotometricUnits.hpp"
#include "SpotLightCone.hpp"

namespace {
// A point in texture space: (0, 0) is the map corner, (1, 1) the far one.
glm::vec2 ToTextureCoords(const glm::mat4& viewProjection,
                          const glm::vec3& world) {
    const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0F);
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    return {(ndc.x + 1.0F) * 0.5F, (ndc.y + 1.0F) * 0.5F};
}

// The stored-depth scale of a map lookup: 0 at the near plane, 1 at the
// far one, and above 1 past it (clipped away).
float ToDepth(const glm::mat4& viewProjection, const glm::vec3& world) {
    const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0F);
    return (clip.z / clip.w + 1.0F) * 0.5F;
}

bool IsFinite(const glm::mat4& matrix) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(matrix[column][row])) return false;
        }
    }
    return true;
}

// Sun travel directions to try: slanted ones from the sides, the exactly
// vertical one (lookAt's up collapses there), and a steep-but-not-vertical
// one that sits right at the fallback threshold.
constexpr std::array<glm::vec3, 4> kSunDirections{
    glm::vec3{-0.4F, -1.0F, -0.3F},
    glm::vec3{1.0F, -0.6F, 0.2F},
    glm::vec3{0.0F, -1.0F, 0.0F},
    glm::vec3{0.2F, -1.0F, -0.1F}};

// The cube face aims in +X, -X, +Y, -Y, +Z, -Z order.
constexpr std::array<glm::vec3, kCubeFaceCount> kFaceDirections{
    glm::vec3{1.0F, 0.0F, 0.0F},
    glm::vec3{-1.0F, 0.0F, 0.0F},
    glm::vec3{0.0F, 1.0F, 0.0F},
    glm::vec3{0.0F, -1.0F, 0.0F},
    glm::vec3{0.0F, 0.0F, 1.0F},
    glm::vec3{0.0F, 0.0F, -1.0F}};

// The view depth of a cascade split: a fraction of the camera's depth
// range, the same fractions the cascade matrices use.
float CascadeSplitDepth(const Camera& camera, std::size_t split) {
    return camera.GetZNear() +
           kShadowSplitRatios[split] * (camera.GetZFar() - camera.GetZNear());
}

// The view depth the shader samples a cascade down to: its low bounding
// split, widened by the fade band the shader blends in from below - the
// same fraction of the lower cascade's span the selection uses.
float CascadeFitLowDepth(const Camera& camera, std::size_t cascade) {
    const float split = CascadeSplitDepth(camera, cascade);
    if (cascade == 0) {
        return split;
    }
    return split - kShadowCascadeFadeFraction *
                       (split - CascadeSplitDepth(camera, cascade - 1));
}

// The view depth the shader samples a cascade up to: its high bounding
// split widened by the fade band the shader blends in from above; the
// last cascade's slice ends at the far plane.
float CascadeFitHighDepth(const Camera& camera, std::size_t cascade) {
    const float split = CascadeSplitDepth(camera, cascade + 1);
    if (cascade + 2 >= kShadowSplitRatios.size()) {
        return split;
    }
    return split + kShadowCascadeFadeFraction *
                       (CascadeSplitDepth(camera, cascade + 2) - split);
}

// The camera frustum's eight corners between two view depths: the near
// plane's corners pushed out from the eye along their eye rays, re-derived
// here from the camera's own matrices.
std::array<glm::vec3, 8> FrustumSliceCorners(const Camera& camera,
                                             float lowDepth,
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
    std::array<glm::vec3, 8> corners{};
    std::size_t placed = 0;
    const float nearZ = camera.GetZNear();
    for (float depth : {lowDepth, highDepth}) {
        const float scale = depth / nearZ;
        for (const glm::vec3& nearCorner : nearCorners) {
            corners[placed++] = eye + (nearCorner - eye) * scale;
        }
    }
    return corners;
}

// The light-space coordinate of a map uv along an axis: uv is affine in
// the light position, so two probes a metre apart pin it down. The
// coordinate sits in absolute light space, the frame the texel grid
// anchors to.
float MapCoordinateAtU(const glm::mat4& viewProjection,
                       const glm::vec3& probe, const glm::vec3& axis,
                       float uv, bool horizontal) {
    const glm::vec2 uvA = ToTextureCoords(viewProjection, probe);
    const glm::vec2 uvB = ToTextureCoords(viewProjection, probe + axis);
    const float u = horizontal ? uvA.x : uvA.y;
    const float perMetre = (horizontal ? uvB.x : uvB.y) - u;
    return glm::dot(probe, axis) + (uv - u) / perMetre;
}

// The light camera's basis for an aim, the convention lookAtRH builds:
// right-handed with the aim along -Z, and a nearly vertical aim falls back
// to the world Z axis as up.
struct LightCameraBasis {
    glm::vec3 aim;
    glm::vec3 right;
    glm::vec3 lightUp;
};

LightCameraBasis LightCameraBasisFor(const glm::vec3& rawDirection) {
    const glm::vec3 aim = glm::normalize(rawDirection);
    const glm::vec3 up = std::abs(aim.y) > 0.999F
                             ? glm::vec3{0.0F, 0.0F, 1.0F}
                             : glm::vec3{0.0F, 1.0F, 0.0F};
    const glm::vec3 right = glm::normalize(glm::cross(aim, up));
    return LightCameraBasis{aim, right, glm::cross(right, aim)};
}

// The texel sizes the widened fit slice implies along the light's right
// and up axes: the map holds one texel per unsnapped edge, so every
// snapped edge sits a whole texel count from the light-space origin.
glm::vec2 CascadeTexelSizes(const Camera& camera, const LightCameraBasis& basis,
                            std::size_t cascade, int resolution) {
    const std::array<glm::vec3, 8> corners = FrustumSliceCorners(
        camera, CascadeFitLowDepth(camera, cascade),
        CascadeFitHighDepth(camera, cascade));
    float minX = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float minY = std::numeric_limits<float>::max();
    float maxY = std::numeric_limits<float>::lowest();
    for (const glm::vec3& corner : corners) {
        minX = std::min(minX, glm::dot(corner, basis.right));
        maxX = std::max(maxX, glm::dot(corner, basis.right));
        minY = std::min(minY, glm::dot(corner, basis.lightUp));
        maxY = std::max(maxY, glm::dot(corner, basis.lightUp));
    }
    return {(maxX - minX) / static_cast<float>(resolution),
            (maxY - minY) / static_cast<float>(resolution)};
}

// The four snapped map edges in absolute light-space coordinates: uv is
// affine in the light position, so two probes a metre apart along an axis
// pin down where the uv = 0 and uv = 1 edges sit on that axis.
struct CascadeEdges {
    float lowX, highX, lowY, highY;
};

CascadeEdges MeasureCascadeEdges(const glm::mat4& viewProjection,
                                 const glm::vec3& probe,
                                 const LightCameraBasis& basis) {
    return CascadeEdges{
        MapCoordinateAtU(viewProjection, probe, basis.right, 0.0F, true),
        MapCoordinateAtU(viewProjection, probe, basis.right, 1.0F, true),
        MapCoordinateAtU(viewProjection, probe, basis.lightUp, 0.0F, false),
        MapCoordinateAtU(viewProjection, probe, basis.lightUp, 1.0F, false)};
}
}  // namespace

TEST(LightShadowMatrices, SunAtSeveralAnglesPutsTheCameraAtTheMapCentre) {
    const Camera camera(800, 600, 60.0F, 1.0F, 100.0F);
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const glm::mat4 viewProjection =
            DirectionalLightShadowMatrix(sun, camera);
        EXPECT_TRUE(IsFinite(viewProjection)) << "sun " << raw.x << ", "
                                              << raw.y << ", " << raw.z;
        const glm::vec2 centre = ToTextureCoords(viewProjection, camera.GetPos());
        EXPECT_NEAR(centre.x, 0.5F, 1e-4F);
        EXPECT_NEAR(centre.y, 0.5F, 1e-4F);
        EXPECT_NEAR(ToDepth(viewProjection, camera.GetPos()), 0.5F, 1e-4F);
    }
}

TEST(LightShadowMatrices, PointNearTheCameraFallsInTheMapsCentralArea) {
    const Camera camera(800, 600, 60.0F, 1.0F, 100.0F);
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const glm::mat4 viewProjection =
            DirectionalLightShadowMatrix(sun, camera);
        // The box covers the whole frustum, so a point a few metres in
        // front of the camera lands well inside the central quarters.
        const glm::vec3 point = camera.GetPos() + camera.GetTarget() * 3.0F;
        const glm::vec2 uv = ToTextureCoords(viewProjection, point);
        EXPECT_GT(uv.x, 0.25F);
        EXPECT_LT(uv.x, 0.75F);
        EXPECT_GT(uv.y, 0.25F);
        EXPECT_LT(uv.y, 0.75F);
        const float depth = ToDepth(viewProjection, point);
        EXPECT_GT(depth, 0.0F);
        EXPECT_LT(depth, 1.0F);
    }
}

TEST(LightShadowMatrices, PointsCloserToTheSunGetSmallerDepths) {
    const Camera camera(800, 600, 60.0F, 1.0F, 100.0F);
    DirectionalLight sun{};
    sun.SetDirection(glm::vec3{-0.5F, -1.0F, -0.2F});
    const glm::mat4 viewProjection =
        DirectionalLightShadowMatrix(sun, camera);
    const glm::vec3 aim = glm::normalize(sun.GetDirection());
    const float nearDepth =
        ToDepth(viewProjection, camera.GetPos() + aim * 2.0F);
    const float farDepth =
        ToDepth(viewProjection, camera.GetPos() + aim * 8.0F);
    EXPECT_GT(nearDepth, 0.0F);
    EXPECT_LT(nearDepth, 1.0F);
    // Depth grows with the distance from the sun, so nearer surfaces
    // (the ones shadows fall on first) win the comparison.
    EXPECT_LT(nearDepth, farDepth);
}

TEST(LightShadowMatrices, VerticalSunStillYieldsUsableMatrices) {
    const Camera camera(800, 600, 60.0F, 1.0F, 100.0F);
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const glm::mat4 viewProjection =
            DirectionalLightShadowMatrix(sun, camera);
        EXPECT_TRUE(IsFinite(viewProjection));
        EXPECT_NE(glm::determinant(viewProjection), 0.0F);
        const glm::vec3 aim = glm::normalize(raw);
        const float depth =
            ToDepth(viewProjection, camera.GetPos() + aim * 5.0F);
        EXPECT_GT(depth, 0.5F);
        EXPECT_LT(depth, 1.0F);
    }
}

TEST(LightShadowMatrices, AimlessSunYieldsIdentity) {
    const Camera camera(800, 600, 60.0F, 1.0F, 100.0F);
    DirectionalLight sun{};  // direction defaults to zero: no aim at all
    EXPECT_EQ(DirectionalLightShadowMatrix(sun, camera), glm::mat4{1.0F});
}

TEST(LightShadowMatrices, FitRadiusClampsTheOrthographicBox) {
    const Camera camera(800, 600, 60.0F, 1.0F, 200.0F);
    DirectionalLight sun{};
    sun.SetDirection(glm::vec3{0.0F, -1.0F, 0.0F});
    const glm::mat4 viewProjection =
        DirectionalLightShadowMatrix(sun, camera, 10.0F);
    const glm::vec3 aim = glm::normalize(sun.GetDirection());
    // Five metres sit inside the clamped box ...
    EXPECT_LT(ToDepth(viewProjection, camera.GetPos() + aim * 5.0F), 1.0F);
    // ... fifteen do not. Unclamped, the box would reach the frustum's
    // far corners (~115 m along the aim) and keep both points inside.
    EXPECT_GT(ToDepth(viewProjection, camera.GetPos() + aim * 15.0F), 1.0F);
}

TEST(LightShadowMatrices, EveryCascadeBoxHoldsItsSliceCorners) {
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    constexpr int kResolution = 1024;
    // A corner may sit a float rounding's width off the map's edge.
    constexpr float kEdgeSlack = 1e-3F;
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, kResolution);
        for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
            EXPECT_TRUE(IsFinite(matrices[cascade]))
                << "cascade " << cascade;
            EXPECT_NE(glm::determinant(matrices[cascade]), 0.0F)
                << "cascade " << cascade;
            const std::array<glm::vec3, 8> corners = FrustumSliceCorners(
                camera, CascadeSplitDepth(camera, cascade),
                CascadeSplitDepth(camera, cascade + 1));
            for (const glm::vec3& corner : corners) {
                const glm::vec2 uv = ToTextureCoords(matrices[cascade], corner);
                const float depth = ToDepth(matrices[cascade], corner);
                EXPECT_GE(uv.x, -kEdgeSlack) << "cascade " << cascade;
                EXPECT_LE(uv.x, 1.0F + kEdgeSlack) << "cascade " << cascade;
                EXPECT_GE(uv.y, -kEdgeSlack) << "cascade " << cascade;
                EXPECT_LE(uv.y, 1.0F + kEdgeSlack) << "cascade " << cascade;
                EXPECT_GE(depth, -kEdgeSlack) << "cascade " << cascade;
                EXPECT_LE(depth, 1.0F + kEdgeSlack) << "cascade " << cascade;
            }
        }
    }
}

TEST(LightShadowMatrices, EveryCascadeBoxExtendsSunSidePastItsSlice) {
    // An occluder always sits between its receiver and the sun, so it can
    // lie on the slice's sun side - behind the camera, outside every
    // frustum corner - and a box fitted only to the corners drops it
    // there: the receiver samples an empty texel and the shadow vanishes.
    // Every cascade therefore extends its box sun-side by the slice's own
    // light-space reach; no occluder sits beyond its receiver, so the far
    // edge stays on the slice.
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    constexpr int kResolution = 1024;
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, kResolution);
        const LightCameraBasis basis = LightCameraBasisFor(raw);
        for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
            const std::array<glm::vec3, 8> corners = FrustumSliceCorners(
                camera, CascadeSplitDepth(camera, cascade),
                CascadeSplitDepth(camera, cascade + 1));
            float minDepth = std::numeric_limits<float>::max();
            float maxDepth = std::numeric_limits<float>::lowest();
            glm::vec3 farthestCorner{};
            for (const glm::vec3& corner : corners) {
                const float depth =
                    glm::dot(corner - camera.GetPos(), basis.aim);
                minDepth = std::min(minDepth, depth);
                if (depth > maxDepth) {
                    maxDepth = depth;
                    farthestCorner = corner;
                }
            }
            const float reach = maxDepth - minDepth;
            for (const glm::vec3& corner : corners) {
                // Half a reach sun-side of any corner still lands inside
                // the map; a corner-fitted box clips it away.
                const glm::vec3 probe = corner - basis.aim * (0.5F * reach);
                EXPECT_GT(ToDepth(matrices[cascade], probe), 0.0F)
                    << "cascade " << cascade << ", sun " << raw.x << ", "
                    << raw.y << ", " << raw.z;
            }
            // Half a reach beyond the farthest corner already falls off
            // the map: the far edge did not grow with the near one.
            const glm::vec3 beyond =
                farthestCorner + basis.aim * (0.5F * reach);
            EXPECT_GT(ToDepth(matrices[cascade], beyond), 1.0F)
                << "cascade " << cascade << ", sun " << raw.x << ", "
                << raw.y << ", " << raw.z;
        }
    }
}

TEST(LightShadowMatrices, FadeBandReceiversStayInsideBothStraddlingCascades) {
    // The shader does not restrict a fragment to its own cascade's slice:
    // around each internal boundary it blends the pair straddling it over
    // a fade band, so a cascade also gets sampled across the band
    // extensions at its bounding splits. A box fitted only to the plain
    // slice misses those extensions: a receiver inside the band falls
    // outside the minority cascade's box, that cascade reports fully lit,
    // and the mix dilutes the shadow away.
    const glm::vec3 raw{0.2F, -1.0F, -0.1F};
    DirectionalLight sun{};
    sun.SetDirection(raw);
    // The camera looks along the sun's travel direction, the sun right
    // behind the eye: a receiver on the forward axis then sits deeper
    // along the light's aim the further it is from the eye, so a box that
    // stops at a split misses exactly the receivers the band extends past
    // it.
    const glm::vec3 aim = glm::normalize(raw);
    const Camera camera(1366, 768, 30.0F, 0.1F, 1000.0F, glm::vec3{0.0F}, aim,
                        glm::vec3{0.0F, 1.0F, 0.0F});
    constexpr int kResolution = 4096;
    const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
        DirectionalShadowCascadeMatrices(sun, camera, kResolution);

    const glm::vec3 eye = camera.GetPos();
    const glm::vec3 forward = camera.GetTarget();
    // A point may sit a float rounding's width off the map's edge, and
    // the band's ends coincide with the widened boxes' edges.
    constexpr float kEdgeSlack = 1e-3F;
    const auto staysInside = [&matrices](std::size_t cascade,
                                         const glm::vec3& point) {
        const glm::vec2 uv = ToTextureCoords(matrices[cascade], point);
        const float depth = ToDepth(matrices[cascade], point);
        return uv.x >= -kEdgeSlack && uv.x <= 1.0F + kEdgeSlack &&
               uv.y >= -kEdgeSlack && uv.y <= 1.0F + kEdgeSlack &&
               depth >= -kEdgeSlack && depth <= 1.0F + kEdgeSlack;
    };

    constexpr int kSamples = 16;
    for (std::size_t boundary = 1; boundary < kDirectionalShadowCascades;
         ++boundary) {
        const float splitLow = CascadeSplitDepth(camera, boundary - 1);
        const float split = CascadeSplitDepth(camera, boundary);
        const float splitHigh = CascadeSplitDepth(camera, boundary + 1);
        // The shader's fade band around the boundary: a fraction of each
        // neighbouring span, straddled by the pair of cascades below and
        // above.
        const float bandLow =
            split - kShadowCascadeFadeFraction * (split - splitLow);
        const float bandHigh =
            split + kShadowCascadeFadeFraction * (splitHigh - split);
        for (int sample = 0; sample <= kSamples; ++sample) {
            const float viewDepth = bandLow +
                (bandHigh - bandLow) * static_cast<float>(sample) / kSamples;
            // A point on the camera's forward axis at that depth: inside
            // the frustum at every depth.
            const glm::vec3 receiver = eye + forward * viewDepth;
            for (const std::size_t cascade : {boundary - 1, boundary}) {
                EXPECT_TRUE(staysInside(cascade, receiver))
                    << "boundary " << boundary << " cascade " << cascade
                    << ", view depth " << viewDepth;
            }
        }
    }
}

TEST(LightShadowMatrices, NearTheGroundShadowsKeepTheirOccluders) {
    // The reported failure: the camera hovers just above the demo's ground
    // plane looking away from the sun, so the occluder of every visible
    // nearby shadow - a sphere floating ten metres sun-side of its
    // receiver - sits behind the camera, outside every frustum corner. A
    // corner-fitted box drops it, the receiver samples an empty texel and
    // the shadow vanishes; the sun-side extension keeps it in the map.
    const float sunHeight = glm::radians(20.0F);
    const glm::vec3 aim{0.0F, -std::sin(sunHeight), std::cos(sunHeight)};
    DirectionalLight sun{};
    sun.SetDirection(aim);
    constexpr int kResolution = 4096;
    // Heights at which the demo's closest ground shadows come into view;
    // at every one, the occluder sits behind the camera.
    for (const float eyeHeight : {-1.0F, -2.0F, -2.9F}) {
        const Camera camera(1600, 900, 30.0F, 0.1F, 1000.0F,
                            {0.0F, eyeHeight, 0.0F}, {0.0F, 0.0F, 1.0F},
                            {0.0F, 1.0F, 0.0F});
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, kResolution);
        // The demo ground sits at y = -3; the receiver eight metres ahead
        // is inside the frustum at every height above.
        const glm::vec3 receiver{0.0F, -3.0F, 8.0F};
        Bounds receiverBounds;
        receiverBounds.Grow(receiver);
        EXPECT_TRUE(Frustum::FromViewProjection(
                        camera.GetViewProjectionMatrix())
                        .Intersects(receiverBounds))
            << "eye height " << eyeHeight;
        // The occluder ten metres sun-side of the receiver: behind the
        // camera, floating above the ground.
        const glm::vec3 occluder = receiver - aim * 10.0F;
        EXPECT_LT(occluder.z, 0.0F) << "the occluder sits behind the camera";
        // The receiver's view depth, 8 m, sits in cascade 0's slice, well
        // clear of the first fade band.
        const glm::mat4 home = matrices[0];
        const auto landsInsideMap = [&home](const glm::vec3& point) {
            const glm::vec2 uv = ToTextureCoords(home, point);
            const float depth = ToDepth(home, point);
            return uv.x >= 0.0F && uv.x <= 1.0F && uv.y >= 0.0F &&
                   uv.y <= 1.0F && depth > 0.0F && depth < 1.0F;
        };
        EXPECT_TRUE(landsInsideMap(receiver))
            << "receiver, eye height " << eyeHeight;
        EXPECT_TRUE(landsInsideMap(occluder))
            << "occluder, eye height " << eyeHeight;
        // The occluder is nearer the sun than its receiver, so its stored
        // depth wins the comparison.
        EXPECT_LT(ToDepth(home, occluder), ToDepth(home, receiver))
            << "eye height " << eyeHeight;
    }
}

TEST(LightShadowMatrices, CascadeSplitsStayOrderedInsideTheDepthRange) {
    EXPECT_EQ(kShadowSplitRatios.size(), kDirectionalShadowCascades + 1);
    EXPECT_FLOAT_EQ(kShadowSplitRatios.front(), 0.0F);
    EXPECT_FLOAT_EQ(kShadowSplitRatios.back(), 1.0F);
    for (std::size_t split = 1; split < kShadowSplitRatios.size(); ++split) {
        EXPECT_GE(kShadowSplitRatios[split], kShadowSplitRatios[split - 1]);
        EXPECT_LE(kShadowSplitRatios[split], 1.0F);
    }
    // The demo camera's depth range splits where the plan puts them: most
    // texels near the camera, every boundary inside near..far.
    const Camera camera(800, 600, 60.0F, 0.1F, 1000.0F);
    float previous = camera.GetZNear();
    for (float ratio : kShadowSplitRatios) {
        const float boundary = camera.GetZNear() +
                               ratio * (camera.GetZFar() - camera.GetZNear());
        EXPECT_GE(boundary, previous);
        EXPECT_GE(boundary, camera.GetZNear());
        EXPECT_LE(boundary, camera.GetZFar());
        previous = boundary;
    }
}

TEST(LightShadowMatrices, SnappedCascadeEdgesLandOnTheTexelGrid) {
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    constexpr int kResolution = 1024;
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, kResolution);
        const glm::vec3 aim = glm::normalize(raw);
        // The light camera's basis, the convention lookAtRH builds.
        const glm::vec3 up = std::abs(aim.y) > 0.999F
                                 ? glm::vec3{0.0F, 0.0F, 1.0F}
                                 : glm::vec3{0.0F, 1.0F, 0.0F};
        const glm::vec3 right = glm::normalize(glm::cross(aim, up));
        const glm::vec3 lightUp = glm::cross(right, aim);
        for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
            const std::array<glm::vec3, 8> corners = FrustumSliceCorners(
                camera, CascadeFitLowDepth(camera, cascade),
                CascadeFitHighDepth(camera, cascade));
            // The unsnapped slice's absolute bounds along each snapped
            // axis, re-derived here: the grid holds a texel per unsnapped
            // edge, so every snapped edge is a whole texel count from the
            // light-space origin.
            float minX = std::numeric_limits<float>::max();
            float maxX = std::numeric_limits<float>::lowest();
            float minY = std::numeric_limits<float>::max();
            float maxY = std::numeric_limits<float>::lowest();
            for (const glm::vec3& corner : corners) {
                minX = std::min(minX, glm::dot(corner, right));
                maxX = std::max(maxX, glm::dot(corner, right));
                minY = std::min(minY, glm::dot(corner, lightUp));
                maxY = std::max(maxY, glm::dot(corner, lightUp));
            }
            const float texelX = (maxX - minX) / kResolution;
            const float texelY = (maxY - minY) / kResolution;
            const float edgeLowX = MapCoordinateAtU(matrices[cascade],
                                                    camera.GetPos(), right,
                                                    0.0F, true);
            const float edgeHighX = MapCoordinateAtU(matrices[cascade],
                                                     camera.GetPos(), right,
                                                     1.0F, true);
            const float edgeLowY = MapCoordinateAtU(matrices[cascade],
                                                    camera.GetPos(), lightUp,
                                                    0.0F, false);
            const float edgeHighY = MapCoordinateAtU(matrices[cascade],
                                                     camera.GetPos(), lightUp,
                                                     1.0F, false);
            EXPECT_NEAR(edgeLowX / texelX, std::round(edgeLowX / texelX), 1e-2F)
                << "cascade " << cascade;
            EXPECT_NEAR(edgeHighX / texelX, std::round(edgeHighX / texelX),
                        1e-2F)
                << "cascade " << cascade;
            EXPECT_NEAR(edgeLowY / texelY, std::round(edgeLowY / texelY), 1e-2F)
                << "cascade " << cascade;
            EXPECT_NEAR(edgeHighY / texelY, std::round(edgeHighY / texelY),
                        1e-2F)
                << "cascade " << cascade;
        }
    }
}

TEST(LightShadowMatrices,
     EveryCameraPoseSnapsCascadeEdgesOntoTheWorldTexelGrid) {
    // The texel grid anchors at the light-space origin, not at the camera:
    // orbiting or translating the camera must keep every cascade's snapped
    // edges on whole-texel counts of that one world grid. No snap at all
    // leaves the edges off it at every pose, and a camera-anchored snap
    // coincides with the world grid only where the eye already sits at
    // the origin.
    //
    // Reading edges back through the float matrix rounds: at the far
    // cascades' ~100 m light-space scale the noise floor measures ~0.015
    // texels. The slack sits safely above that floor and far below the
    // half-texel an unsnapped edge wanders, so a broken snap still fails
    // decisively.
    constexpr float kGridSlack = 5e-2F;
    constexpr int kResolution = 1024;
    const glm::vec3 pivot{0.0F, 0.0F, -8.0F};
    // The base pose's eye sits eight metres from the pivot; the orbit
    // circles it in the XZ plane, always looking at the pivot, and the
    // translations step off the base pose. Every offset's components are
    // awkward fractions of a metre, so no pose lines up with the grid by
    // accident.
    struct Pose {
        glm::vec3 pos;
        glm::vec3 target;  // the constructor normalizes it to a direction
    };
    std::array<Pose, 8> poses{};
    poses[0] = Pose{glm::vec3{0.0F}, glm::vec3{0.0F, 0.0F, -1.0F}};
    for (std::size_t orbit = 0; orbit < 4; ++orbit) {
        const float angle = glm::radians(25.0F * (orbit + 1));
        const glm::vec3 eye =
            pivot +
            glm::vec3{8.0F * std::sin(angle), 0.0F, 8.0F * std::cos(angle)};
        poses[orbit + 1] = Pose{eye, pivot - eye};
    }
    poses[5] = Pose{glm::vec3{0.37F, 0.11F, -0.23F},
                    glm::vec3{0.0F, 0.0F, -1.0F}};
    poses[6] = Pose{glm::vec3{-0.52F, 0.29F, 0.41F},
                    glm::vec3{0.0F, 0.0F, -1.0F}};
    poses[7] = Pose{glm::vec3{0.09F, -0.33F, 0.17F},
                    glm::vec3{0.0F, 0.0F, -1.0F}};

    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const LightCameraBasis basis = LightCameraBasisFor(raw);
        for (std::size_t pose = 0; pose < poses.size(); ++pose) {
            const Camera camera(800, 600, 60.0F, 0.1F, 100.0F, poses[pose].pos,
                                poses[pose].target,
                                glm::vec3{0.0F, 1.0F, 0.0F});
            const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
                DirectionalShadowCascadeMatrices(sun, camera, kResolution);
            for (std::size_t cascade = 0; cascade < matrices.size();
                 ++cascade) {
                const glm::vec2 texel =
                    CascadeTexelSizes(camera, basis, cascade, kResolution);
                const CascadeEdges edges =
                    MeasureCascadeEdges(matrices[cascade], camera.GetPos(),
                                        basis);
                EXPECT_NEAR(edges.lowX / texel.x,
                            std::round(edges.lowX / texel.x), kGridSlack)
                    << "pose " << pose << " cascade " << cascade;
                EXPECT_NEAR(edges.highX / texel.x,
                            std::round(edges.highX / texel.x), kGridSlack)
                    << "pose " << pose << " cascade " << cascade;
                EXPECT_NEAR(edges.lowY / texel.y,
                            std::round(edges.lowY / texel.y), kGridSlack)
                    << "pose " << pose << " cascade " << cascade;
                EXPECT_NEAR(edges.highY / texel.y,
                            std::round(edges.highY / texel.y), kGridSlack)
                    << "pose " << pose << " cascade " << cascade;
            }
        }
    }
}

TEST(LightShadowMatrices,
     TranslatingTheCameraSlidesCascadeEdgesInWholeTexels) {
    // Under a pure translation the frustum slices keep their shape, so each
    // cascade's texel size never changes and the world texel grid never
    // rescales. The snapped edges then slide along that fixed grid in whole
    // texel counts: the map's contents - and any static world point's texel
    // - shift by whole texels only and never crawl across them, which is
    // what keeps shadows from shimmering while the camera moves. A grid
    // anchored to the camera, or no grid at all, lets the edges drift by
    // fractional texels with every step.
    //
    // The slack matches the orbit test's: above the float round-trip's
    // ~0.015-texel noise floor, far below the crawl an unanchored grid
    // lets the edges drift.
    constexpr float kGridSlack = 5e-2F;
    constexpr int kResolution = 1024;
    const glm::vec3 baseTarget{0.0F, 0.0F, -1.0F};
    // Three translation steps, each component an awkward fraction of a
    // metre, so no step lands on a grid line by accident.
    const std::array<glm::vec3, 3> steps{
        glm::vec3{0.37F, 0.11F, -0.23F},
        glm::vec3{-0.52F, 0.29F, 0.41F},
        glm::vec3{0.09F, -0.33F, 0.17F}};
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        const LightCameraBasis basis = LightCameraBasisFor(raw);
        const Camera baseCamera(800, 600, 60.0F, 0.1F, 100.0F);
        const std::array<glm::mat4, kDirectionalShadowCascades> baseMatrices =
            DirectionalShadowCascadeMatrices(sun, baseCamera, kResolution);
        glm::vec3 walked{0.0F};
        for (std::size_t step = 0; step < steps.size(); ++step) {
            walked += steps[step];
            const Camera camera(800, 600, 60.0F, 0.1F, 100.0F, walked,
                                baseTarget, glm::vec3{0.0F, 1.0F, 0.0F});
            const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
                DirectionalShadowCascadeMatrices(sun, camera, kResolution);
            for (std::size_t cascade = 0; cascade < matrices.size();
                 ++cascade) {
                const glm::vec2 texel =
                    CascadeTexelSizes(camera, basis, cascade, kResolution);
                const glm::vec2 baseTexel =
                    CascadeTexelSizes(baseCamera, basis, cascade, kResolution);
                const CascadeEdges edges =
                    MeasureCascadeEdges(matrices[cascade], camera.GetPos(),
                                        basis);
                const CascadeEdges baseEdges =
                    MeasureCascadeEdges(baseMatrices[cascade],
                                        baseCamera.GetPos(), basis);
                // The translation leaves the slices' shape alone: the texel
                // sizes are the base pose's.
                EXPECT_NEAR(texel.x, baseTexel.x, baseTexel.x * 3e-3F)
                    << "step " << step << " cascade " << cascade;
                EXPECT_NEAR(texel.y, baseTexel.y, baseTexel.y * 3e-3F)
                    << "step " << step << " cascade " << cascade;
                // Each edge slid a whole texel count along the grid: its
                // grid index moved by a whole number from the base pose's.
                const float lowXSlide =
                    edges.lowX / texel.x - baseEdges.lowX / baseTexel.x;
                EXPECT_NEAR(lowXSlide, std::round(lowXSlide), kGridSlack)
                    << "step " << step << " cascade " << cascade;
                const float highXSlide =
                    edges.highX / texel.x - baseEdges.highX / baseTexel.x;
                EXPECT_NEAR(highXSlide, std::round(highXSlide), kGridSlack)
                    << "step " << step << " cascade " << cascade;
                const float lowYSlide =
                    edges.lowY / texel.y - baseEdges.lowY / baseTexel.y;
                EXPECT_NEAR(lowYSlide, std::round(lowYSlide), kGridSlack)
                    << "step " << step << " cascade " << cascade;
                const float highYSlide =
                    edges.highY / texel.y - baseEdges.highY / baseTexel.y;
                EXPECT_NEAR(highYSlide, std::round(highYSlide), kGridSlack)
                    << "step " << step << " cascade " << cascade;
            }
        }
    }
}

TEST(LightShadowMatrices, AimlessSunCascadeYieldsIdentities) {
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    DirectionalLight sun{};  // direction defaults to zero: no aim at all
    const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
        DirectionalShadowCascadeMatrices(sun, camera, 1024);
    for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
        EXPECT_EQ(matrices[cascade], glm::mat4{1.0F})
            << "cascade " << cascade;
    }
}

TEST(LightShadowMatrices, EachCascadeFitsItsPcssScaleToTheFittedBox) {
    // The 4-arg overload fills each cascade's PCSS scale: the map's texel
    // density on the receiver plane (resolution texels over the box's
    // narrower light-space extent) times the box's depth span, so the
    // shader's penumbraTexels = sunAngularSize * depthGap * ratio lands in
    // texels. Re-derived here two independent ways: the span from the
    // widened fit slice's own corners (the box grows sun-side by the
    // slice's reach, so its depth span is twice the slice's), the width
    // from the snapped edges the matrix itself encodes. A cascade that
    // fitted the plain slice, skipped the sun-side extension, or took the
    // unsnapped extent would land off these numbers.
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    constexpr int kResolution = 1024;
    for (const glm::vec3& raw : kSunDirections) {
        DirectionalLight sun{};
        sun.SetDirection(raw);
        std::array<float, kDirectionalShadowCascades> texelsPerDepth{};
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, kResolution,
                                             texelsPerDepth);
        const LightCameraBasis basis = LightCameraBasisFor(raw);
        for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
            const std::array<glm::vec3, 8> corners = FrustumSliceCorners(
                camera, CascadeFitLowDepth(camera, cascade),
                CascadeFitHighDepth(camera, cascade));
            float minDepth = std::numeric_limits<float>::max();
            float maxDepth = std::numeric_limits<float>::lowest();
            for (const glm::vec3& corner : corners) {
                const float depth =
                    glm::dot(corner - camera.GetPos(), basis.aim);
                minDepth = std::min(minDepth, depth);
                maxDepth = std::max(maxDepth, depth);
            }
            const float sunSideReach = maxDepth - minDepth;
            const float depthSpan = maxDepth - (minDepth - sunSideReach);
            const CascadeEdges edges = MeasureCascadeEdges(
                matrices[cascade], camera.GetPos(), basis);
            const float width = std::min(edges.highX - edges.lowX,
                                         edges.highY - edges.lowY);
            const float expected = static_cast<float>(kResolution) *
                                   depthSpan / width;
            EXPECT_GT(texelsPerDepth[cascade], 0.0F)
                << "cascade " << cascade << ", sun " << raw.x << ", "
                << raw.y << ", " << raw.z;
            // The slack rides the float round-trips (the corner dots and
            // the affine edge reconstruction); a geometry variant shifts
            // the ratio by far more - halving the span halves it, and one
            // texel of snap slack per side is a tenth of a percent of the
            // width at this resolution.
            EXPECT_NEAR(texelsPerDepth[cascade], expected, expected * 1e-4F)
                << "cascade " << cascade << ", sun " << raw.x << ", "
                << raw.y << ", " << raw.z;
        }
    }
}

TEST(LightShadowMatrices, NonPositiveResolutionLeavesThePcssScaleAtZero) {
    // A non-positive resolution fits no texel grid: the boxes still come
    // out (the snap skips itself) and every ratio stays zero, leaving the
    // shader's PCF radius at its floor. The span arrives pre-filled to pin
    // that the fit zeroes it rather than leaving the caller's junk.
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    DirectionalLight sun{};
    sun.SetDirection(glm::vec3{-0.4F, -1.0F, -0.3F});
    for (const int resolution : {0, -5}) {
        SCOPED_TRACE(resolution);
        std::array<float, kDirectionalShadowCascades> texelsPerDepth{
            1.0F, 2.0F, 3.0F, 4.0F};
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(sun, camera, resolution,
                                             texelsPerDepth);
        for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
            EXPECT_TRUE(IsFinite(matrices[cascade]))
                << "cascade " << cascade;
            EXPECT_EQ(texelsPerDepth[cascade], 0.0F)
                << "cascade " << cascade;
        }
    }
}

TEST(LightShadowMatrices, AimlessSunCascadeLeavesThePcssScaleAtZero) {
    // The zero-direction early-out: identities, and the span zeroed on
    // the way out.
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    DirectionalLight sun{};  // direction defaults to zero: no aim at all
    std::array<float, kDirectionalShadowCascades> texelsPerDepth{
        7.0F, 7.0F, 7.0F, 7.0F};
    const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
        DirectionalShadowCascadeMatrices(sun, camera, 1024, texelsPerDepth);
    for (std::size_t cascade = 0; cascade < matrices.size(); ++cascade) {
        EXPECT_EQ(matrices[cascade], glm::mat4{1.0F})
            << "cascade " << cascade;
        EXPECT_EQ(texelsPerDepth[cascade], 0.0F) << "cascade " << cascade;
    }
}

TEST(LightShadowMatrices, ThreeArgCallFitsTheSameBoxesAsTheFourArgOne) {
    // The 3-arg overload is the 4-arg one with an empty span; every
    // existing caller rides it, so the two must agree box for box.
    const Camera camera(800, 600, 60.0F, 0.1F, 100.0F);
    DirectionalLight sun{};
    sun.SetDirection(glm::vec3{1.0F, -0.6F, 0.2F});
    const std::array<glm::mat4, kDirectionalShadowCascades> threeArg =
        DirectionalShadowCascadeMatrices(sun, camera, 2048);
    std::array<float, kDirectionalShadowCascades> texelsPerDepth{};
    const std::array<glm::mat4, kDirectionalShadowCascades> fourArg =
        DirectionalShadowCascadeMatrices(sun, camera, 2048, texelsPerDepth);
    for (std::size_t cascade = 0; cascade < threeArg.size(); ++cascade) {
        EXPECT_EQ(threeArg[cascade], fourArg[cascade])
            << "cascade " << cascade;
    }
}

TEST(SpotShadowMatrices, AxisHitsTheMapCentre) {
    const SpotLight spot(0.0F, 0.0F, -10.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                         0.0F, 30.0F, 400.0_cd);
    const glm::mat4 viewProjection = SpotLightShadowMatrix(spot);
    EXPECT_TRUE(IsFinite(viewProjection));
    const glm::vec3 aim = glm::normalize(spot.GetDirection());
    const glm::vec2 uv =
        ToTextureCoords(viewProjection, spot.GetPos() + aim * 5.0F);
    EXPECT_NEAR(uv.x, 0.5F, 1e-4F);
    EXPECT_NEAR(uv.y, 0.5F, 1e-4F);
}

TEST(SpotShadowMatrices, OuterConeEdgeLandsOnTheMapEdge) {
    const SpotLight spot(0.0F, 0.0F, -10.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                         0.0F, 30.0F, 400.0_cd);
    const glm::mat4 viewProjection = SpotLightShadowMatrix(spot);
    // A point on the outer cone's rim, two metres down the beam: its aim
    // axis maps to the map centre and the full field of view is the outer
    // cone, so the rim lands exactly on the map's edge.
    const glm::vec3 aim{0.0F, 0.0F, -1.0F};
    const glm::vec3 right{1.0F, 0.0F, 0.0F};
    const glm::vec3 edge =
        spot.GetPos() + aim * 2.0F + right * 2.0F * std::tan(glm::radians(30.0F));
    const glm::vec2 uv = ToTextureCoords(viewProjection, edge);
    EXPECT_NEAR(uv.x, 1.0F, 1e-4F);
    EXPECT_NEAR(uv.y, 0.5F, 1e-4F);
    // The rim point is still within the cone's range, so not clipped.
    EXPECT_LT(ToDepth(viewProjection, edge), 1.0F);
}

TEST(SpotShadowMatrices, ConeRangeReachesTheFarPlane) {
    const SpotLight spot(0.0F, 0.0F, -10.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                         0.0F, 30.0F, 400.0_cd);
    const SpotLightCone cone = ConeOf(spot);
    const glm::mat4 viewProjection = SpotLightShadowMatrix(spot);
    const glm::vec3 aim{0.0F, 0.0F, -1.0F};
    // The far plane sits at the cone's range: the rim of the light volume
    // lands on depth 1, and anything past it is clipped away.
    EXPECT_NEAR(ToDepth(viewProjection, spot.GetPos() + aim * cone.range),
                1.0F, 1e-4F);
    EXPECT_GT(ToDepth(viewProjection, spot.GetPos() + aim * (cone.range + 1.0F)),
              1.0F);
    const float midDepth =
        ToDepth(viewProjection, spot.GetPos() + aim * (cone.range * 0.5F));
    EXPECT_GT(midDepth, 0.5F);
    EXPECT_LT(midDepth, 1.0F);
}

TEST(SpotShadowMatrices, AimlessSpotYieldsIdentity) {
    const SpotLight spot{};  // position and target both at the origin
    EXPECT_EQ(SpotLightShadowMatrix(spot), glm::mat4{1.0F});
}

TEST(PointCubeMatrices, EveryFaceAimsAtItsOwnCentre) {
    const glm::vec3 position{1.0F, 2.0F, 3.0F};
    const std::array<glm::mat4, kCubeFaceCount> matrices =
        PointLightCubeMatrices(position, 0.1F, 20.0F);
    for (std::size_t face = 0; face < matrices.size(); ++face) {
        EXPECT_TRUE(IsFinite(matrices[face])) << "face " << face;
        EXPECT_NE(glm::determinant(matrices[face]), 0.0F) << "face " << face;
        const glm::vec2 uv = ToTextureCoords(
            matrices[face], position + kFaceDirections[face] * 3.0F);
        EXPECT_NEAR(uv.x, 0.5F, 1e-4F) << "face " << face;
        EXPECT_NEAR(uv.y, 0.5F, 1e-4F) << "face " << face;
    }
}

TEST(PointCubeMatrices, FaceInteriorStaysInsideTheMap) {
    const std::array<glm::mat4, kCubeFaceCount> matrices =
        PointLightCubeMatrices(glm::vec3{0.0F}, 0.1F, 20.0F);
    for (std::size_t face = 0; face < matrices.size(); ++face) {
        // A lateral offset perpendicular to the face's aim: the +-Y faces
        // offset along Z, everything else along Y.
        const glm::vec3 lateral = std::abs(kFaceDirections[face].y) > 0.5F
                                      ? glm::vec3{0.0F, 0.0F, 1.0F}
                                      : glm::vec3{0.0F, 1.0F, 0.0F};
        const glm::vec2 uv = ToTextureCoords(
            matrices[face],
            kFaceDirections[face] * 3.0F + lateral * 1.0F);
        EXPECT_GT(uv.x, 0.0F) << "face " << face;
        EXPECT_LT(uv.x, 1.0F) << "face " << face;
        EXPECT_GT(uv.y, 0.0F) << "face " << face;
        EXPECT_LT(uv.y, 1.0F) << "face " << face;
    }
}

TEST(PointCubeMatrices, DegenerateClipPlanesStayFinite) {
    // A zero near and a negative far are clamped to a usable pair rather
    // than folded into a flipped projection.
    const std::array<glm::mat4, kCubeFaceCount> matrices =
        PointLightCubeMatrices(glm::vec3{0.0F}, 0.0F, -5.0F);
    for (std::size_t face = 0; face < matrices.size(); ++face) {
        EXPECT_TRUE(IsFinite(matrices[face])) << "face " << face;
        EXPECT_NE(glm::determinant(matrices[face]), 0.0F) << "face " << face;
    }
}
