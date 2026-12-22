#include <gtest/gtest.h>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/trigonometric.hpp>

#include "Pbr.hpp"
#include "ScreenSpaceReflections.hpp"

// The pure maths of the screen-space reflections march, kept in step with
// shaders/DSScreenSpaceReflections.fsh by hand. No GL context: the pass
// header's glad declarations are never called here.

TEST(ScreenSpaceReflectionMaths, ReflectionDirectionMirrorsTheViewRay) {
    // The view ray to the camera, mirrored about the normal: (0, 1, 1) about
    // (0, 1, 0) flips its normal component, (0, 1, -1) normalised.
    const glm::vec3 expected =
        glm::normalize(glm::vec3(0.0F, 1.0F, -1.0F));
    EXPECT_NEAR(ReflectionDirection({0.0F, 1.0F, 1.0F}, {0.0F, 1.0F, 0.0F}).x,
                expected.x, 1e-6F);
    EXPECT_NEAR(ReflectionDirection({0.0F, 1.0F, 1.0F}, {0.0F, 1.0F, 0.0F}).y,
                expected.y, 1e-6F);
    EXPECT_NEAR(ReflectionDirection({0.0F, 1.0F, 1.0F}, {0.0F, 1.0F, 0.0F}).z,
                expected.z, 1e-6F);

    // The inputs are normalised inside, so scaling changes nothing.
    const glm::vec3 scaled =
        ReflectionDirection({0.0F, 3.0F, 3.0F}, {0.0F, 2.0F, 0.0F});
    EXPECT_NEAR(scaled.x, expected.x, 1e-6F);
    EXPECT_NEAR(scaled.y, expected.y, 1e-6F);
    EXPECT_NEAR(scaled.z, expected.z, 1e-6F);

    // Head-on, the reflection goes straight back along the normal.
    const glm::vec3 headOn =
        ReflectionDirection({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 1.0F});
    EXPECT_NEAR(headOn.x, 0.0F, 1e-6F);
    EXPECT_NEAR(headOn.y, 0.0F, 1e-6F);
    EXPECT_NEAR(headOn.z, 1.0F, 1e-6F);

    // Grazing, the tangential component is kept as it is.
    const glm::vec3 grazing =
        ReflectionDirection({10.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    EXPECT_NEAR(grazing.x, -1.0F, 1e-6F);
    EXPECT_NEAR(grazing.y, 0.0F, 1e-6F);
    EXPECT_NEAR(grazing.z, 0.0F, 1e-6F);
}

TEST(ScreenSpaceReflectionMaths, ReprojectToScreenMapsClipSpaceBackToUv) {
    // Through the identity, clip space is NDC and NDC is uv.
    const glm::vec2 identity =
        *ReprojectToScreen(glm::mat4(1.0F), {0.25F, -0.5F, -3.0F});
    EXPECT_NEAR(identity.x, 0.625F, 1e-6F);
    EXPECT_NEAR(identity.y, 0.25F, 1e-6F);

    // Through a perspective, straight ahead lands mid-screen however far.
    const glm::mat4 perspective =
        glm::perspectiveRH_NO(glm::radians(60.0F), 1.0F, 0.1F, 100.0F);
    const glm::vec2 ahead = *ReprojectToScreen(perspective, {0.0F, 0.0F, -5.0F});
    EXPECT_NEAR(ahead.x, 0.5F, 1e-6F);
    EXPECT_NEAR(ahead.y, 0.5F, 1e-6F);

    // Off axis: tan(30 degrees) is 1 over the matrix's scale, so x = 2.5 at
    // distance 5 lands at NDC 2.5 * sqrt(3) / 5.
    const glm::vec2 offAxis =
        *ReprojectToScreen(perspective, {2.5F, -5.0F, -5.0F});
    const float scale = glm::tan(glm::radians(60.0F * 0.5F));
    EXPECT_NEAR(offAxis.x, 0.5F + 0.5F * 2.5F / (5.0F * scale), 1e-6F);
    EXPECT_NEAR(offAxis.y, 0.5F - 0.5F * 5.0F / (5.0F * scale), 1e-6F);

    // Behind the camera there is no uv.
    EXPECT_EQ(ReprojectToScreen(perspective, {0.0F, 0.0F, 5.0F}),
              std::nullopt);
}

TEST(ScreenSpaceReflectionMaths, ScreenPixelFootprintCoversTheViewportHeight) {
    // The vertical field of view spans 2 tan(fov/2) world units at distance
    // one, over the viewport's height in pixels.
    EXPECT_NEAR(ScreenPixelFootprint(90.0F, 100), 0.02F, 1e-6F);
    EXPECT_NEAR(ScreenPixelFootprint(60.0F, 128),
                2.0F * glm::tan(glm::radians(30.0F)) / 128.0F, 1e-7F);
    // Doubling the height halves the footprint; a zero height is clamped to
    // one pixel rather than dividing by zero.
    EXPECT_NEAR(ScreenPixelFootprint(60.0F, 256),
                ScreenPixelFootprint(60.0F, 128) * 0.5F, 1e-7F);
    EXPECT_NEAR(ScreenPixelFootprint(60.0F, 0),
                2.0F * glm::tan(glm::radians(30.0F)), 1e-6F);
}

TEST(ScreenSpaceReflectionMaths, RoughnessWeightFadesAcrossTheBand) {
    // Full weight at or below the band's start, none at or above its end,
    // eased between.
    EXPECT_FLOAT_EQ(RoughnessWeight(0.0F, 0.45F, 0.75F), 1.0F);
    EXPECT_FLOAT_EQ(RoughnessWeight(0.45F, 0.45F, 0.75F), 1.0F);
    EXPECT_FLOAT_EQ(RoughnessWeight(0.75F, 0.45F, 0.75F), 0.0F);
    EXPECT_FLOAT_EQ(RoughnessWeight(1.0F, 0.45F, 0.75F), 0.0F);
    // The band's midpoint: 0.45, 0.6 and 0.75 do not land on exact
    // floats, so the smoothstep twin gives 0.49999982, the same as the
    // shader's does with the same inputs.
    EXPECT_NEAR(RoughnessWeight(0.6F, 0.45F, 0.75F), 0.5F, 1e-5F);
    // A collapsed band steps cleanly instead of dividing by zero.
    EXPECT_FLOAT_EQ(RoughnessWeight(0.49F, 0.5F, 0.5F), 1.0F);
    EXPECT_FLOAT_EQ(RoughnessWeight(0.51F, 0.5F, 0.5F), 0.0F);
}

TEST(ScreenSpaceReflectionMaths, DistanceFadeHoldsThenFades) {
    // Full weight until the fade band at nine tenths of the march's budget,
    // none by its end.
    EXPECT_FLOAT_EQ(DistanceFade(0.0F, 10.0F, 0.9F, 1.0F), 1.0F);
    EXPECT_FLOAT_EQ(DistanceFade(5.0F, 10.0F, 0.9F, 1.0F), 1.0F);
    EXPECT_FLOAT_EQ(DistanceFade(9.0F, 10.0F, 0.9F, 1.0F), 1.0F);
    EXPECT_FLOAT_EQ(DistanceFade(9.5F, 10.0F, 0.9F, 1.0F), 0.5F);
    EXPECT_FLOAT_EQ(DistanceFade(10.0F, 10.0F, 0.9F, 1.0F), 0.0F);
    EXPECT_FLOAT_EQ(DistanceFade(12.0F, 10.0F, 0.9F, 1.0F), 0.0F);
}

TEST(ScreenSpaceReflectionMaths, ScreenEdgeFadeFadesTowardsTheEdges) {
    // Full weight in the middle, none by the edge, where the march cannot
    // resolve what lies off-frame.
    EXPECT_FLOAT_EQ(ScreenEdgeFade({0.5F, 0.5F}, 0.8F), 1.0F);
    EXPECT_FLOAT_EQ(ScreenEdgeFade({0.9F, 0.5F}, 0.8F), 1.0F);
    EXPECT_FLOAT_EQ(ScreenEdgeFade({0.95F, 0.5F}, 0.8F), 0.5F);
    EXPECT_FLOAT_EQ(ScreenEdgeFade({1.0F, 0.2F}, 0.8F), 0.0F);
    EXPECT_FLOAT_EQ(ScreenEdgeFade({0.0F, 0.0F}, 0.8F), 0.0F);
    // The worse axis wins.
    EXPECT_FLOAT_EQ(ScreenEdgeFade({0.5F, 0.95F}, 0.8F), 0.5F);
}

TEST(ScreenSpaceReflectionMaths, ReflectionFMixesDielectricAndConductor) {
    // The glTF mix: the dielectric reflectance at metallic 0, the base color
    // at metallic 1, the linear blend between.
    EXPECT_EQ(ReflectionF0({0.8F, 0.5F, 0.2F}, 0.0F),
              glm::vec3(kDielectricReflectance));
    EXPECT_EQ(ReflectionF0({0.8F, 0.5F, 0.2F}, 1.0F),
              glm::vec3(0.8F, 0.5F, 0.2F));
    const glm::vec3 half = ReflectionF0({0.8F, 0.5F, 0.2F}, 0.5F);
    EXPECT_NEAR(half.x, 0.42F, 1e-6F);
    EXPECT_NEAR(half.y, 0.27F, 1e-6F);
    EXPECT_NEAR(half.z, 0.12F, 1e-6F);
}

TEST(ScreenSpaceReflectionMaths, CrossesSurfaceAtAnyAngleButOnlyNearIt) {
    constexpr float kThickness = 0.1F;
    const auto crosses = [](const glm::vec3& from, const glm::vec3& to,
                            float pixelSize = 0.0F,
                            const glm::vec3& viewer = {0.0F, 0.0F, 1.0F}) {
        return CrossesSurface(from, to, glm::vec3(0.0F),
                              glm::vec3(0.0F, 0.0F, 1.0F), viewer, kThickness,
                              pixelSize);
    };
    EXPECT_TRUE(crosses({0.0F, 0.0F, 0.01F}, {0.0F, 0.0F, -0.05F}));
    EXPECT_TRUE(crosses({-0.2F, 0.0F, 0.004F}, {0.2F, 0.0F, -0.004F}));

    EXPECT_FALSE(crosses({0.0F, 0.0F, 0.05F}, {0.0F, 0.0F, 0.01F}));
    EXPECT_FALSE(crosses({0.0F, 0.0F, -0.05F}, {0.0F, 0.0F, -0.02F}));
    EXPECT_FALSE(crosses({0.5F, 0.0F, 0.01F}, {0.5F, 0.0F, -0.05F}));

    // A late report is accepted up to the thickness and a pixel.
    EXPECT_TRUE(crosses({0.0F, 0.0F, -0.05F}, {0.0F, 0.0F, -0.1F}));
    EXPECT_FALSE(crosses({0.0F, 0.0F, -0.12F}, {0.0F, 0.0F, -0.17F}));
    EXPECT_TRUE(crosses({0.0F, 0.0F, -0.12F}, {0.0F, 0.0F, -0.17F}, 0.05F));

    // An early one is accepted up to a pixel.
    EXPECT_TRUE(crosses({0.0F, 0.0F, 0.05F}, {0.0F, 0.0F, 0.01F}, 0.02F));

    // A pixel covers more of a surface seen at a slant.
    EXPECT_FALSE(crosses({0.3F, 0.0F, 0.01F}, {0.3F, 0.0F, -0.01F}, 0.05F));
    EXPECT_TRUE(crosses({0.3F, 0.0F, 0.01F}, {0.3F, 0.0F, -0.01F}, 0.05F,
                        {1.0F, 0.0F, 0.2F}));

    EXPECT_FALSE(CrossesSurface({0.0F, 0.0F, 0.01F}, {0.0F, 0.0F, -0.05F},
                                glm::vec3(0.0F), glm::vec3(0.0F),
                                glm::vec3(0.0F, 0.0F, 1.0F), kThickness,
                                0.0F));
}

TEST(ScreenSpaceReflectionSettings, DefaultsAreThePlansDecisions) {
    // Off by default; a screen-constant march of up to 48 steps over 10
    // metres; the roughness band 0.45 to 0.75; a tenth of a metre of
    // thickness; steps at their natural length.
    const ScreenSpaceReflectionSettings settings;
    EXPECT_FALSE(settings.enabled);
    EXPECT_EQ(settings.maxSteps, 48);
    EXPECT_FLOAT_EQ(settings.maxDistance, 10.0F);
    EXPECT_FLOAT_EQ(settings.roughnessStart, 0.45F);
    EXPECT_FLOAT_EQ(settings.roughnessEnd, 0.75F);
    EXPECT_FLOAT_EQ(settings.thickness, 0.1F);
    EXPECT_FLOAT_EQ(settings.stepScale, 1.0F);
}
