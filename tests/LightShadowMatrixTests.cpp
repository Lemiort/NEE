// CPU-only tests of the shadow light-camera matrices: no OpenGL context,
// just projecting probe points through the matrices and checking where
// they land on the map.

#include "LightShadowMatrices.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>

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
