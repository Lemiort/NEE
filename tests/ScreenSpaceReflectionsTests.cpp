#include <gtest/gtest.h>

#include <cstdint>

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

TEST(ScreenSpaceReflectionMaths, DepthSlackKeepsWorldToleranceConstant) {
    // At zero widen the slack's implied world tolerance, slack converted
    // back through dw/dd = f*n/((f-n)*d*d), is thickness*depthBiasScale
    // however far the point: the slack's one-over-d-squared shrink
    // cancels the window depth's compression exactly.
    const float thickness = 0.1F;
    const float depthBiasScale = 0.1F;
    const float nearPlane = 0.1F;
    const float farPlane = 1000.0F;
    for (const float distance : {1.0F, 10.0F, 100.0F, 500.0F}) {
        const float slack = DepthSlack(distance, thickness, depthBiasScale,
                                       0.0F, nearPlane, farPlane);
        const float tolerance = slack * distance * distance *
                                (farPlane - nearPlane) / (farPlane * nearPlane);
        EXPECT_GT(slack, 0.0F);
        EXPECT_NEAR(tolerance, thickness * depthBiasScale, 1e-6F);
    }
}

TEST(ScreenSpaceReflectionMaths, DepthSlackGrowsWithTheWidenTerm) {
    // At a fixed distance the slack grows monotonically with the widen
    // term, and the growth is exactly the tolerance's: thickness times
    // depthBiasScale times (1 + distance * slackWidenScale).
    const float distance = 50.0F;
    float previous = DepthSlack(distance, 0.1F, 0.1F, 0.0F, 0.1F, 1000.0F);
    for (const float widen : {0.001F, 0.01F, 0.1F}) {
        const float slack =
            DepthSlack(distance, 0.1F, 0.1F, widen, 0.1F, 1000.0F);
        EXPECT_GT(slack, previous);
        previous = slack;
    }
    const float widened =
        DepthSlack(distance, 0.1F, 0.1F, 0.1F, 0.1F, 1000.0F);
    const float tolerance = widened * distance * distance *
                            (1000.0F - 0.1F) / (1000.0F * 0.1F);
    EXPECT_NEAR(tolerance, 0.01F * (1.0F + distance * 0.1F), 1e-6F);
}

TEST(ScreenSpaceReflectionMaths, DepthSlackFallsToZeroOnADegenerateProjection) {
    // far <= near has no positive conversion factor: the slack falls to
    // zero rather than dividing by zero or going negative, and the
    // compare runs strict.
    EXPECT_FLOAT_EQ(DepthSlack(10.0F, 0.1F, 0.1F, 0.0F, 1000.0F, 0.1F), 0.0F);
    EXPECT_FLOAT_EQ(DepthSlack(10.0F, 0.1F, 0.1F, 1.0F, 1.0F, 1.0F), 0.0F);
}

TEST(ScreenSpaceReflectionMaths, WindowDepthPerWorldUnitCompressesWithDistance) {
    // dw/dd = f*n/((f-n)*d*d): the factor shrinks with the square of the
    // distance, and a degenerate far <= near projection has no positive
    // factor and gives zero.
    const float nearPlane = 0.1F;
    const float farPlane = 1000.0F;
    EXPECT_FLOAT_EQ(WindowDepthPerWorldUnit(1.0F, nearPlane, farPlane),
                    nearPlane * farPlane / (farPlane - nearPlane));
    EXPECT_LT(WindowDepthPerWorldUnit(10.0F, nearPlane, farPlane),
              WindowDepthPerWorldUnit(1.0F, nearPlane, farPlane));
    EXPECT_FLOAT_EQ(WindowDepthPerWorldUnit(10.0F, 1000.0F, 0.1F), 0.0F);
    EXPECT_FLOAT_EQ(WindowDepthPerWorldUnit(10.0F, 1.0F, 1.0F), 0.0F);
}

TEST(ScreenSpaceReflectionMaths, DepthAwareStepStaysFullFarFromTheSurface) {
    // A gap at or wider than the band leaves the step untouched: the cap
    // only bites inside the band.
    const float thickness = 0.1F;
    const float band = thickness * WindowDepthPerWorldUnit(10.0F, 0.1F, 100.0F);
    const float step = 0.5F;
    EXPECT_FLOAT_EQ(DepthAwareStepLength(step, thickness, band, band), step);
    EXPECT_FLOAT_EQ(DepthAwareStepLength(step, thickness, 4.0F * band, band),
                    step);
}

TEST(ScreenSpaceReflectionMaths, DepthAwareStepShrinksProportionallyInsideTheBand) {
    // Inside the band the step shrinks by the gap's ratio: half the band
    // is half the step, a quarter is a quarter.
    const float thickness = 0.1F;
    const float band = 0.002F;
    const float step = 0.5F;
    EXPECT_FLOAT_EQ(DepthAwareStepLength(step, thickness, 0.5F * band, band),
                    0.25F);
    EXPECT_FLOAT_EQ(DepthAwareStepLength(step, thickness, 0.25F * band, band),
                    0.125F);
}

TEST(ScreenSpaceReflectionMaths, DepthAwareStepRespectsBothFloors) {
    // The floor's value is the march's quarter, the same fraction the
    // absolute step floor takes.
    EXPECT_FLOAT_EQ(kMinStepScale, 0.25F);
    // The ratio floor stops the shrink at kMinStepScale of the step, even
    // with no gap at all or a gap behind the surface.
    const float thickness = 0.1F;
    const float band = 0.002F;
    EXPECT_FLOAT_EQ(DepthAwareStepLength(0.5F, thickness, 0.0F, band),
                    0.5F * kMinStepScale);
    EXPECT_FLOAT_EQ(DepthAwareStepLength(0.5F, thickness, -0.001F, band),
                    0.5F * kMinStepScale);
    // A step whose floored shrink falls under a quarter of the thickness
    // lands on the thickness floor instead.
    EXPECT_FLOAT_EQ(DepthAwareStepLength(0.05F, thickness, 0.0F, band),
                    thickness * 0.25F);
}

TEST(ScreenSpaceReflectionMaths, DepthAwareStepGrowsMonotonicallyWithTheGap) {
    // The step never shrinks as the gap widens: each wider gap keeps at
    // least the step the gap before it took.
    const float thickness = 0.1F;
    const float band = 0.002F;
    float previous = 0.0F;
    for (const float gap :
         {0.0F, 0.25F * band, 0.5F * band, band, 4.0F * band}) {
        const float step = DepthAwareStepLength(0.5F, thickness, gap, band);
        EXPECT_GE(step, previous);
        previous = step;
    }
}

TEST(ScreenSpaceReflectionMaths, DepthAwareStepIgnoresADegenerateBand) {
    // A degenerate projection has no positive conversion factor: the band
    // falls to zero and the step stays unscaled rather than dividing by
    // zero, the same guard the slack's conversion takes.
    const float band = 0.1F * WindowDepthPerWorldUnit(10.0F, 1000.0F, 0.1F);
    EXPECT_FLOAT_EQ(band, 0.0F);
    EXPECT_FLOAT_EQ(DepthAwareStepLength(0.5F, 0.1F, 0.001F, band), 0.5F);
}

TEST(ScreenSpaceReflectionMaths, HitBlurRadiusIsZeroForAMirror) {
    // Roughness zero collapses the kernel onto its centre tap: true
    // mirrors stay sharp however far the hit lies.
    EXPECT_FLOAT_EQ(HitBlurRadius(0.0F, 0.0F, 10.0F, 8.0F, 1.0F, 3.0F), 0.0F);
    EXPECT_FLOAT_EQ(HitBlurRadius(0.0F, 10.0F, 10.0F, 8.0F, 1.0F, 3.0F), 0.0F);
}

TEST(ScreenSpaceReflectionMaths, HitBlurRadiusGrowsWithRoughnessAndDistance) {
    // Linear in each factor: the roughness scales the radius at the
    // march's start, and the hit's fraction of the budget stretches it.
    EXPECT_NEAR(HitBlurRadius(0.1F, 0.0F, 10.0F, 8.0F, 1.0F, 3.0F), 0.8F,
                1e-6F);
    EXPECT_NEAR(HitBlurRadius(0.2F, 0.0F, 10.0F, 8.0F, 1.0F, 3.0F), 1.6F,
                1e-6F);
    EXPECT_NEAR(HitBlurRadius(0.1F, 5.0F, 10.0F, 8.0F, 1.0F, 3.0F), 1.2F,
                1e-6F);
    EXPECT_NEAR(HitBlurRadius(0.1F, 10.0F, 10.0F, 8.0F, 1.0F, 3.0F), 1.6F,
                1e-6F);
    // Monotone in both: a rougher surface or a farther hit never blurs
    // less.
    float previousRoughness = 0.0F;
    for (const float roughness : {0.0F, 0.1F, 0.22F, 0.5F}) {
        const float radius =
            HitBlurRadius(roughness, 5.0F, 10.0F, 8.0F, 1.0F, 3.0F);
        EXPECT_GE(radius, previousRoughness);
        previousRoughness = radius;
    }
    float previousDistance = 0.0F;
    for (const float distance : {0.0F, 2.5F, 5.0F, 10.0F}) {
        const float radius =
            HitBlurRadius(0.22F, distance, 10.0F, 8.0F, 1.0F, 3.0F);
        EXPECT_GE(radius, previousDistance);
        previousDistance = radius;
    }
}

TEST(ScreenSpaceReflectionMaths, HitBlurRadiusClampsAtTheMaximum) {
    // The clamp holds the worst hit to the maximum: Mechapunk-style glass
    // at roughness 0.22 blurs 1.76 pixels near and reaches the clamp of
    // three at the march's end — a couple of pixels of coherence,
    // whatever the distance.
    EXPECT_NEAR(HitBlurRadius(0.22F, 0.0F, 10.0F, 8.0F, 1.0F, 3.0F), 1.76F,
                1e-5F);
    EXPECT_FLOAT_EQ(HitBlurRadius(0.22F, 10.0F, 10.0F, 8.0F, 1.0F, 3.0F),
                    3.0F);
    EXPECT_FLOAT_EQ(HitBlurRadius(1.0F, 10.0F, 10.0F, 8.0F, 1.0F, 3.0F),
                    3.0F);
}

TEST(ScreenSpaceReflectionMaths, HitBlurKernelIsANormalisedCross) {
    // The weights sum to one, so the blurred colour conserves the hit's
    // energy; the centre carries the most and the four arms share the
    // rest equally.
    float sum = 0.0F;
    for (const float weight : kHitBlurKernelWeights)
        sum += weight;
    EXPECT_NEAR(sum, 1.0F, 1e-6F);
    EXPECT_FLOAT_EQ(kHitBlurKernelWeights[0], 0.4F);
    for (std::size_t i = 1; i < kHitBlurKernelWeights.size(); ++i)
        EXPECT_FLOAT_EQ(kHitBlurKernelWeights[i], 0.15F);
    // The offsets are the unit cross the shader mirrors, centre first.
    const std::array<glm::vec2, 5> expectedCross = {
        glm::vec2(0.0F, 0.0F),
        glm::vec2(1.0F, 0.0F),
        glm::vec2(-1.0F, 0.0F),
        glm::vec2(0.0F, 1.0F),
        glm::vec2(0.0F, -1.0F),
    };
    EXPECT_EQ(kHitBlurKernelOffsets, expectedCross);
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

TEST(ScreenSpaceReflectionMaths, JitterStaysWithinHalfAPixel) {
    // The bound the accumulation leans on: at the default scale every
    // component lands within half a pixel, so the reflected direction —
    // the shader applies the offset through the pixel footprint — moves
    // by at most half a pixel's worth of angle, whatever the pixel or
    // the frame. The scale multiplies the offset, and the bound scales
    // with it.
    for (const int x : {0, 1, 191, 1023}) {
        for (const int y : {0, 3, 64, 511}) {
            for (const std::uint32_t frame : {0U, 1U, 47U, 100000U}) {
                const glm::vec2 jitter = JitterOffset({x, y}, frame, 1.0F);
                EXPECT_GE(jitter.x, -0.5F);
                EXPECT_LE(jitter.x, 0.5F);
                EXPECT_GE(jitter.y, -0.5F);
                EXPECT_LE(jitter.y, 0.5F);
            }
        }
    }
    const glm::vec2 scaled = JitterOffset({128, 64}, 0, 2.0F);
    EXPECT_GE(scaled.x, -1.0F);
    EXPECT_LE(scaled.x, 1.0F);
    EXPECT_GE(scaled.y, -1.0F);
    EXPECT_LE(scaled.y, 1.0F);
}

TEST(ScreenSpaceReflectionMaths, JitterDecorrelatesFramesAndPixels) {
    // The same pixel on two frames, and neighbouring pixels on one
    // frame, land on different offsets: the hash mixes the frame counter
    // into the pixel, so consecutive frames sample different rays and
    // neighbouring pixels do not share one offset.
    const glm::vec2 atFrameZero = JitterOffset({128, 64}, 0, 1.0F);
    EXPECT_NE(atFrameZero, JitterOffset({128, 64}, 1, 1.0F));
    EXPECT_NE(atFrameZero, JitterOffset({129, 64}, 0, 1.0F));
    EXPECT_NE(atFrameZero, JitterOffset({128, 65}, 0, 1.0F));
    // Determinism: the same inputs land on the same offset — the jitter
    // is a hash, not a random draw.
    EXPECT_EQ(JitterOffset({128, 64}, 0, 1.0F), atFrameZero);
    EXPECT_EQ(JitterOffset({128, 64}, 1, 1.0F),
              JitterOffset({128, 64}, 1, 1.0F));
}

TEST(ScreenSpaceReflectionMaths, RejectAcceptsMatchingDepth) {
    // The steady state: a static surface five metres from the previous
    // camera, the history storing exactly its distance — the reprojected
    // pixel's depth matches and the history is kept. A disagreement
    // within the threshold — the jitter's and the reprojection's slack —
    // is kept too.
    const glm::vec3 previousCamera{0.0F, 0.0F, 0.0F};
    const glm::vec3 position{0.0F, 0.0F, -5.0F};
    EXPECT_TRUE(HistoryDepthConsistent(previousCamera, position, 5.0F,
                                       0.05F));
    EXPECT_TRUE(HistoryDepthConsistent(previousCamera, position, 5.2F,
                                       0.05F));
}

TEST(ScreenSpaceReflectionMaths, RejectRejectsDisplacement) {
    // The surface that was visible at the history uv lies elsewhere now:
    // it slid a metre further along the view, well past the threshold at
    // five metres, and the pixel takes its own colour. Disocclusion
    // reads the same way — the history stored a nearer surface's depth
    // where the reflection now lands.
    const glm::vec3 previousCamera{0.0F, 0.0F, 0.0F};
    EXPECT_FALSE(HistoryDepthConsistent(previousCamera,
                                        {0.0F, 0.0F, -6.0F}, 5.0F, 0.05F));
    EXPECT_FALSE(HistoryDepthConsistent(previousCamera,
                                        {0.0F, 0.0F, -2.0F}, 5.0F, 0.05F));
}

TEST(ScreenSpaceReflectionMaths, RejectThresholdScalesWithDistance) {
    // The threshold is the scale's fraction of the distance: at the
    // default scale the same half-metre disagreement is noise a hundred
    // metres out — inside the five-metre threshold — and a stale history
    // a metre out.
    const glm::vec3 previousCamera{0.0F, 0.0F, 0.0F};
    EXPECT_TRUE(HistoryDepthConsistent(previousCamera,
                                       {0.0F, 0.0F, -100.5F}, 100.0F, 0.05F));
    EXPECT_FALSE(HistoryDepthConsistent(previousCamera,
                                        {0.0F, 0.0F, -1.5F}, 1.0F, 0.05F));
}

TEST(ScreenSpaceReflectionMaths, BlendKeepsTheHistoryWeight) {
    // The mix's twin: at the default weight the accumulated pixel keeps
    // three quarters of the history and takes a quarter of the current
    // frame. The default is the plan's starting point, to tune against
    // Mechapunk's motion.
    const glm::vec3 blended = BlendWithHistory({1.0F, 0.0F, 0.0F},
                                               {0.0F, 1.0F, 0.0F},
                                               0.75F);
    EXPECT_NEAR(blended.x, 0.75F, 1e-6F);
    EXPECT_NEAR(blended.y, 0.25F, 1e-6F);
    EXPECT_NEAR(blended.z, 0.0F, 1e-6F);
}

TEST(ScreenSpaceReflectionMaths, ARejectedPixelTakesItsOwnColour) {
    // Weight zero — a rejected pixel — lands on the current frame's
    // colour: the stale history drops out entirely. Weight one keeps
    // the history whole.
    EXPECT_EQ(BlendWithHistory({1.0F, 2.0F, 3.0F}, {4.0F, 5.0F, 6.0F}, 0.0F),
              glm::vec3(4.0F, 5.0F, 6.0F));
    EXPECT_EQ(BlendWithHistory({1.0F, 2.0F, 3.0F}, {4.0F, 5.0F, 6.0F}, 1.0F),
              glm::vec3(1.0F, 2.0F, 3.0F));
}

TEST(ScreenSpaceReflectionSettings, DefaultsAreThePlansDecisions) {
    // Off by default; a screen-constant march of up to 48 steps over 10
    // metres; the roughness band 0.45 to 0.75; a tenth of a metre of
    // thickness; the slack's widen term off; steps at their natural
    // length; the hit blur at eight pixels of radius per unit roughness,
    // stretched by the hit's fraction of the budget and held to three
    // pixels — Mechapunk-style glass at 0.22 lands at 1.76 pixels, and
    // roughness zero stays sharp.
    const ScreenSpaceReflectionSettings settings;
    EXPECT_FALSE(settings.enabled);
    EXPECT_EQ(settings.maxSteps, 48);
    EXPECT_FLOAT_EQ(settings.maxDistance, 10.0F);
    EXPECT_FLOAT_EQ(settings.roughnessStart, 0.45F);
    EXPECT_FLOAT_EQ(settings.roughnessEnd, 0.75F);
    EXPECT_FLOAT_EQ(settings.thickness, 0.1F);
    EXPECT_FLOAT_EQ(settings.slackWidenScale, 0.0F);
    EXPECT_FLOAT_EQ(settings.stepScale, 1.0F);
    EXPECT_FLOAT_EQ(settings.hitBlurScale, 8.0F);
    EXPECT_FLOAT_EQ(settings.hitBlurDistanceStretch, 1.0F);
    EXPECT_FLOAT_EQ(settings.hitBlurMaxRadius, 3.0F);
}

TEST(ScreenSpaceReflectionSettings, TheTemporalPathDefaultsOff) {
    // Off by default so existing single-frame tests and consumers keep
    // their behaviour. The tuning defaults are the plan's starting
    // points: the jitter at its natural sub-pixel scale, the reject
    // threshold at five per cent of the surface's distance, and the
    // accumulation keeping three quarters of the history.
    const ScreenSpaceReflectionSettings settings;
    EXPECT_FALSE(settings.temporalEnabled);
    EXPECT_FLOAT_EQ(settings.jitterScale, 1.0F);
    EXPECT_FLOAT_EQ(settings.historyRejectScale, 0.05F);
    EXPECT_FLOAT_EQ(settings.historyWeight, 0.75F);
}

TEST(ScreenSpaceReflectionHistory, ASteadyEnabledFrameKeepsTheHistory) {
    // The accumulation's steady state: a valid history at the allocated
    // size, with neither the disabled-to-enabled edge nor an explicit
    // invalidation on the frame, carries into the next frame. An invalid
    // history is never resurrected by a quiet frame.
    EXPECT_TRUE(HistoryIsValid(true, true, false, false));
    EXPECT_FALSE(HistoryIsValid(false, true, false, false));
}

TEST(ScreenSpaceReflectionHistory, ResizeDropsTheHistory) {
    // A size that no longer matches the allocated targets: the history
    // texels belong to the old frame, and the targets are reallocated.
    EXPECT_FALSE(HistoryIsValid(true, false, false, false));
}

TEST(ScreenSpaceReflectionHistory, TheEnableEdgeDropsTheHistory) {
    // The frame the pass re-enables after a disabled stretch: the
    // history predates it, and whatever changed meanwhile is invisible
    // to the pass.
    EXPECT_FALSE(HistoryIsValid(true, true, true, false));
}

TEST(ScreenSpaceReflectionHistory, AnExplicitCallDropsTheHistory) {
    // InvalidateHistory() for a camera cut: teleport detection via
    // matrix deltas is fragile; an explicit call is honest.
    EXPECT_FALSE(HistoryIsValid(true, true, false, true));
}
