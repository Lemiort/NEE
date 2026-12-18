#include <gtest/gtest.h>

#include <cstdint>
#include <cstddef>
#include <limits>
#include <glm/geometric.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ForwardLightBuffer.hpp"
#include "ForwardPipeline.hpp"
#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "PhotometricUnits.hpp"
#include "Shader.hpp"
#include "SpotLightCone.hpp"

namespace {

// A white sun the gather keeps: the tests quote its direction, tint and
// illuminance so every field the gather forwards is checkable.
DirectionalLight Sun(float x = 0.0F, float y = -1.0F, float z = -1.0F) {
    return DirectionalLight(x, y, z, 1.0F, 1.0F, 1.0F, 2.0_lx);
}

SpotLight Beam() {
    // Target (0, 0, -2) from the origin: a straight-down beam of 30 degrees.
    return SpotLight(0.0F, 0.0F, -2.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F, 0.0F,
                     30.0F, 400.0_cd);
}

// The empty spans of the kinds a test does not light.
const std::vector<DirectionalLight> kNoDirectional{};
const std::vector<PointLight> kNoPoint{};
const std::vector<SpotLight> kNoSpot{};

// A shadow state with the given slot caps; the map spans stay empty unless a
// test fills them.
ForwardShadowState Layout(int directionalSlots, int spotSlots,
                          int pointSlots) {
    ForwardShadowState shadows;
    shadows.layout.directionalSlots = directionalSlots;
    shadows.layout.spotSlots = spotSlots;
    shadows.layout.pointSlots = pointSlots;
    return shadows;
}

// The integer a shader's `#define name value` line carries, -1 if absent.
int ShaderDefine(const std::string& source, std::string_view name) {
    const std::string marker = "#define " + std::string(name) + " ";
    const std::size_t start = source.find(marker);
    if (start == std::string::npos) return -1;
    return std::stoi(source.substr(start + marker.size()));
}

// The float a shader's `#define name value` line carries, NaN if absent.
float ShaderFloatDefine(const std::string& source, std::string_view name) {
    const std::string marker = "#define " + std::string(name) + " ";
    const std::size_t start = source.find(marker);
    if (start == std::string::npos)
        return std::numeric_limits<float>::quiet_NaN();
    return std::stof(source.substr(start + marker.size()));
}

}  // namespace

TEST(GatherForwardLights, NoLightsGiveNoEntries) {
    EXPECT_TRUE(GatherForwardLights(kNoDirectional, kNoPoint, kNoSpot,
                                    ForwardShadowState{})
                    .empty());
}

TEST(GatherForwardLights, LightsGatherInKindOrderWithTheirShaderFields) {
    const std::vector<DirectionalLight> directional{Sun(0.0F, -2.0F, -2.0F)};
    std::vector<PointLight> point;
    point.emplace_back(1.0F, 2.0F, 3.0F, 0.8F, 0.9F, 1.0F, 400.0_cd);
    std::vector<SpotLight> spot;
    spot.emplace_back(0.0F, 0.0F, -2.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F, 0.0F,
                      30.0F, 400.0_cd);

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(directional, point, spot, ForwardShadowState{});
    ASSERT_EQ(lights.size(), 3U);

    // Directional first: position zero, the unit direction in directionRange,
    // the lux in colorIntensity.w, no cone.
    const ForwardLightData& sun = lights[0];
    EXPECT_EQ(sun.positionType,
              glm::vec4(0.0F, 0.0F, 0.0F, ForwardLightData::kDirectional));
    EXPECT_EQ(sun.directionRange,
              glm::vec4(glm::normalize(glm::vec3(0.0F, -2.0F, -2.0F)), 0.0F));
    EXPECT_EQ(sun.colorIntensity, glm::vec4(1.0F, 1.0F, 1.0F, 2.0F));
    EXPECT_EQ(sun.cone, glm::vec4(0.0F));

    // Point second: its position, its reach as the range, its candela.
    const ForwardLightData& lamp = lights[1];
    EXPECT_EQ(lamp.positionType,
              glm::vec4(1.0F, 2.0F, 3.0F, ForwardLightData::kPoint));
    EXPECT_EQ(glm::vec3(lamp.directionRange.x, lamp.directionRange.y,
                        lamp.directionRange.z),
              glm::vec3(0.0F));
    EXPECT_EQ(lamp.directionRange.w, point[0].GetRadius());
    EXPECT_EQ(lamp.colorIntensity, glm::vec4(0.8F, 0.9F, 1.0F, 400.0F));

    // Spot last: its position, the normalized beam direction with the cone's
    // slant range, the cone cosines, its candela.
    const ForwardLightData& beam = lights[2];
    const SpotLightCone cone = ConeOf(spot[0]);
    EXPECT_EQ(beam.positionType,
              glm::vec4(0.0F, 0.0F, 0.0F, ForwardLightData::kSpot));
    EXPECT_EQ(beam.directionRange,
              glm::vec4(glm::normalize(glm::vec3(0.0F, 0.0F, -2.0F)),
                        cone.range));
    EXPECT_EQ(beam.cone, glm::vec4(cone.innerCos, cone.outerCos, 0.0F, 0.0F));
    EXPECT_EQ(beam.colorIntensity, glm::vec4(1.0F, 1.0F, 1.0F, 400.0F));
}

TEST(GatherForwardLights, DroppedLightsLeaveKeptLightsSourceIndicesIntact) {
    // The gather drops lights that light nothing: no direction, a black tint,
    // no intensity. A kept light's shadowInfo.z stays its place in its kind —
    // the key ShadowPass stores maps under — however many were dropped before.
    const std::vector<DirectionalLight> directional{
        Sun(0.0F, 0.0F, 0.0F),  // no direction
        DirectionalLight(0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 2.0_lx),
        Sun(),                               // kept, index 2
        DirectionalLight(0.0F, -1.0F, -1.0F, 1.0F, 1.0F, 1.0F, 0.0_lx),
        Sun(1.0F, 0.0F, 0.0F),               // kept, index 4
    };
    const std::vector<ForwardLightData> lights =
        GatherForwardLights(directional, kNoPoint, kNoSpot,
                            ForwardShadowState{});
    ASSERT_EQ(lights.size(), 2U);
    EXPECT_EQ(lights[0].shadowInfo.z, 2.0F);
    EXPECT_EQ(lights[1].shadowInfo.z, 4.0F);

    // The same drops meet the point and spot kinds (points have no direction
    // to check).
    std::vector<PointLight> point;
    point.push_back(PointLight(0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
                               400.0_cd));  // black
    point.push_back(PointLight(1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               0.0_cd));  // no intensity
    point.push_back(PointLight(2.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               400.0_cd));  // kept, index 2
    std::vector<SpotLight> spot;
    spot.push_back(Beam());  // kept, index 0
    spot.push_back(SpotLight(0.0F, 0.0F, -2.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
                             0.0F, 30.0F, 400.0_cd));  // black
    spot.push_back(SpotLight(0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                             0.0F, 30.0F, 400.0_cd));  // no direction
    const std::vector<ForwardLightData> kept =
        GatherForwardLights(kNoDirectional, point, spot,
                            ForwardShadowState{});
    ASSERT_EQ(kept.size(), 2U);
    EXPECT_EQ(kept[0].positionType.w, ForwardLightData::kPoint);
    EXPECT_EQ(kept[0].shadowInfo.z, 2.0F);
    EXPECT_EQ(kept[1].positionType.w, ForwardLightData::kSpot);
    EXPECT_EQ(kept[1].shadowInfo.z, 0.0F);
}

TEST(GatherForwardLights, DegenerateDirectionsLeaveTheFrame) {
    // HasUsableDirection drops a direction of 1e-6 or shorter - the same
    // boundary the shadow pass skips a light at.
    const std::vector<DirectionalLight> directional{
        Sun(1e-7F, 0.0F, 0.0F),  // length 1e-7: dropped
        Sun(1e-5F, 0.0F, 0.0F),  // length 1e-5: kept, normalized
    };
    const std::vector<ForwardLightData> lights =
        GatherForwardLights(directional, kNoPoint, kNoSpot,
                            ForwardShadowState{});
    ASSERT_EQ(lights.size(), 1U);
    EXPECT_NEAR(lights[0].directionRange.x, 1.0F, 1e-6F);
    EXPECT_NEAR(lights[0].directionRange.y, 0.0F, 1e-6F);
    EXPECT_NEAR(lights[0].directionRange.z, 0.0F, 1e-6F);
}

TEST(GatherForwardLights, DirectionalShadowsFollowTheDeferredToggleAndMapRule) {
    // The sun enables shadows by default; the flag is the deferred rule —
    // the light's toggle on and its map present — within the slot cap.
    std::vector<DirectionalLight> directional{Sun(), Sun(), Sun()};
    directional[1].SetShadowsEnabled(false);
    ForwardShadowState shadows = Layout(3, 0, 0);
    const std::vector<std::uint8_t> dirMaps{1, 1, 0};
    shadows.directionalMaps = dirMaps;

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(directional, kNoPoint, kNoSpot, shadows);
    ASSERT_EQ(lights.size(), 3U);
    // Toggle on, map present: shadowed, layer base = the light's first
    // cascade (source index * the cascade count), no faces.
    EXPECT_EQ(lights[0].shadowInfo, glm::vec4(1.0F, 0.0F, 0.0F, 0.0F));
    // Toggle off: unshadowed, layout fields still follow the index.
    EXPECT_EQ(lights[1].shadowInfo,
              glm::vec4(0.0F, static_cast<float>(kDirectionalShadowCascades),
                        1.0F, 0.0F));
    // Map absent: unshadowed.
    EXPECT_EQ(lights[2].shadowInfo,
              glm::vec4(0.0F, 2.0F * static_cast<float>(kDirectionalShadowCascades),
                        2.0F, 0.0F));
}

TEST(GatherForwardLights, SpotShadowsStartAfterTheDirectionalSlots) {
    std::vector<SpotLight> spot;
    spot.push_back(Beam());
    spot.push_back(Beam());
    spot[0].SetShadowsEnabled(true);
    ForwardShadowState shadows = Layout(2, 2, 0);
    const std::vector<std::uint8_t> spotMaps{1, 0};
    shadows.spotMaps = spotMaps;

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(kNoDirectional, kNoPoint, spot, shadows);
    ASSERT_EQ(lights.size(), 2U);
    // Layer base = the directional block (slots * cascades) + source index;
    // spots take no face base.
    const float spotBase =
        static_cast<float>(2 * kDirectionalShadowCascades);
    EXPECT_EQ(lights[0].shadowInfo, glm::vec4(1.0F, spotBase, 0.0F, 0.0F));
    EXPECT_EQ(lights[1].shadowInfo,
              glm::vec4(0.0F, spotBase + 1.0F, 1.0F, 0.0F));
}

TEST(GatherForwardLights, PointShadowsTakeSixLayersAndAFaceMatrixBasePerSlot) {
    std::vector<PointLight> point;
    point.push_back(PointLight(1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               400.0_cd));
    point.push_back(PointLight(0.0F, 1.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               400.0_cd));
    point[0].SetShadowsEnabled(true);
    point[1].SetShadowsEnabled(true);
    // The 2D maps come first, then six layers a slot: the directional
    // block (1 slot * 4 cascades) + 2 spots = 6.
    ForwardShadowState shadows = Layout(1, 2, 2);
    const std::vector<std::uint8_t> pointMaps{1, 1};
    shadows.pointMaps = pointMaps;

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(kNoDirectional, point, kNoSpot, shadows);
    ASSERT_EQ(lights.size(), 2U);
    const float pointBase =
        static_cast<float>(kDirectionalShadowCascades + 2);
    EXPECT_EQ(lights[0].shadowInfo, glm::vec4(1.0F, pointBase, 0.0F, 0.0F));
    EXPECT_EQ(lights[1].shadowInfo,
              glm::vec4(1.0F, pointBase + 6.0F, 1.0F, 6.0F));
}

TEST(GatherForwardLights, LightsPastTheSlotCapLightWithoutShadows) {
    // Beyond the kind's cap the light still lights — only its shadow flag is
    // off; the layout fields keep following the index.
    std::vector<DirectionalLight> directional{Sun(), Sun(), Sun()};
    ForwardShadowState shadows = Layout(2, 0, 0);
    const std::vector<std::uint8_t> dirMaps{1, 1, 1};
    shadows.directionalMaps = dirMaps;

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(directional, kNoPoint, kNoSpot, shadows);
    ASSERT_EQ(lights.size(), 3U);
    EXPECT_EQ(lights[0].shadowInfo, glm::vec4(1.0F, 0.0F, 0.0F, 0.0F));
    EXPECT_EQ(lights[1].shadowInfo,
              glm::vec4(1.0F, static_cast<float>(kDirectionalShadowCascades),
                        1.0F, 0.0F));
    EXPECT_EQ(lights[2].shadowInfo,
              glm::vec4(0.0F, 2.0F * static_cast<float>(kDirectionalShadowCascades),
                        2.0F, 0.0F));

    // A zero cap shadows nothing, however many maps the pass rendered.
    ForwardShadowState noSlots;
    noSlots.directionalMaps = dirMaps;
    const std::vector<ForwardLightData> unshadowed =
        GatherForwardLights(directional, kNoPoint, kNoSpot, noSlots);
    ASSERT_EQ(unshadowed.size(), 3U);
    for (const ForwardLightData& light : unshadowed) {
        EXPECT_EQ(light.shadowInfo.x, 0.0F);
    }
}

TEST(GatherForwardLights, ShortMapSpansLeaveTheLightsTheyMissUnshadowed) {
    std::vector<PointLight> point;
    point.push_back(PointLight(1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               400.0_cd));
    point.push_back(PointLight(2.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F,
                               400.0_cd));
    point[0].SetShadowsEnabled(true);
    point[1].SetShadowsEnabled(true);
    // The span covers the first lamp only.
    ForwardShadowState shadows = Layout(0, 0, 2);
    const std::vector<std::uint8_t> pointMaps{1};
    shadows.pointMaps = pointMaps;

    const std::vector<ForwardLightData> lights =
        GatherForwardLights(kNoDirectional, point, kNoSpot, shadows);
    ASSERT_EQ(lights.size(), 2U);
    EXPECT_EQ(lights[0].shadowInfo.x, 1.0F);
    EXPECT_EQ(lights[1].shadowInfo.x, 0.0F);
    // The uncovered light keeps its layout place for the pipeline's overflow
    // accounting.
    EXPECT_EQ(lights[1].shadowInfo.y, 6.0F);
    EXPECT_EQ(lights[1].shadowInfo.z, 1.0F);
}

// The shader's kForward*ShadowSlots and kForwardDirShadowCascades defines
// and ForwardPipeline's constants state one contract; this test is what
// keeps them in step.
TEST(GatherForwardLights, ShaderSlotCapsAndCascadeCountMatchThePipelineConstants) {
    const std::string source = ReadShaderSource("shaders/fragmentShader.fsh");
    EXPECT_EQ(ShaderDefine(source, "kForwardDirShadowSlots"),
              ForwardPipeline::kDirectionalShadowSlots);
    EXPECT_EQ(ShaderDefine(source, "kForwardSpotShadowSlots"),
              ForwardPipeline::kSpotShadowSlots);
    EXPECT_EQ(ShaderDefine(source, "kForwardPointShadowSlots"),
              ForwardPipeline::kPointShadowSlots);
    EXPECT_EQ(ShaderDefine(source, "kForwardDirShadowCascades"),
              static_cast<int>(kDirectionalShadowCascades));
}

// DSDirectionalLight.fsh's cascade count and shadow.glsl's fade band mirror
// LightShadowMatrices.hpp's constants; this test is what keeps them in step.
TEST(GatherForwardLights, ShaderFadeBandAndCascadeCountMatchTheEngineConstants) {
    const std::string deferred =
        ReadShaderSource("shaders/DSDirectionalLight.fsh");
    EXPECT_EQ(ShaderDefine(deferred, "kShadowCascadeCount"),
              static_cast<int>(kDirectionalShadowCascades));
    const std::string core = ReadShaderSource("shaders/shadow.glsl");
    EXPECT_FLOAT_EQ(ShaderFloatDefine(core, "kShadowCascadeFadeFraction"),
                    kShadowCascadeFadeFraction);
}

// The array's depth follows the layout GatherForwardLights assigns: every
// directional slot's cascades, then the spot maps, then six layers per
// point slot - 8 + 2 + 12 = 22 at the engine's caps.
TEST(GatherForwardLights, ShadowArrayDepthCoversEveryKindLayers) {
    EXPECT_EQ(ForwardPipeline::ShadowArrayDepth(), 22);
}
