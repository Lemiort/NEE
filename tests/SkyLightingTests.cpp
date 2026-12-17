#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <glm/geometric.hpp>
#include <numbers>

#include "Pbr.hpp"
#include "Sky.hpp"
#include "SkyLighting.hpp"

namespace {
constexpr float kPi = std::numbers::pi_v<float>;

const std::array<glm::vec3, 7> kNormals{
    glm::vec3(0, 1, 0),
    glm::vec3(0, -1, 0),
    glm::vec3(1, 0, 0),
    glm::vec3(0, 0, -1),
    glm::normalize(glm::vec3(1, 1, 1)),
    glm::normalize(glm::vec3(-0.3F, 0.2F, 0.9F)),
    glm::normalize(glm::vec3(0.5F, -0.8F, -0.1F))};

void ExpectNear(const glm::vec3& actual, const glm::vec3& expected,
                float relative) {
    for (int i = 0; i < 3; ++i) {
        EXPECT_NEAR(actual[i], expected[i],
                    relative * std::max(std::abs(expected[i]), 1e-3F))
            << "channel " << i;
    }
}
}  // namespace

TEST(SkyLighting, ProjectingAConstantSkyGivesItsIrradianceEverywhere) {
    // Light L from every direction gives pi L lux on any surface.
    const glm::vec3 luminance{2.0F, 1.0F, 0.5F};
    const SkyIrradiance projected =
        ProjectIrradiance([&luminance](const glm::vec3&) { return luminance; });
    for (const glm::vec3& normal : kNormals) {
        SCOPED_TRACE(normal.x + (10.0F * normal.y) + (100.0F * normal.z));
        ExpectNear(IrradianceAt(projected, normal), kPi * luminance, 1e-3F);
    }
    for (std::size_t i = 1; i < projected.coefficients.size(); ++i) {
        // The grid integrates the higher bands of a constant to nearly zero.
        EXPECT_LT(glm::length(projected.coefficients.at(i)),
                  1e-3F * glm::length(projected.coefficients.at(0)))
            << i;
    }
}

TEST(SkyLighting, UniformIrradianceMatchesTheProjection) {
    const glm::vec3 luminance{3.0F};
    const SkyIrradiance uniform = UniformIrradiance(luminance);
    const SkyIrradiance projected =
        ProjectIrradiance([&luminance](const glm::vec3&) { return luminance; });
    ExpectNear(uniform.coefficients.at(0), projected.coefficients.at(0), 1e-3F);
    for (const glm::vec3& normal : kNormals) {
        ExpectNear(IrradianceAt(uniform, normal), kPi * luminance, 1e-5F);
    }
}

TEST(SkyLighting, ABrightUpperHalfLightsUpFacingSurfacesMost) {
    // White above the horizon, black below: a surface facing up gets the
    // whole pi, one facing down nothing, one at the horizon half (the
    // truncated series is close, not exact, on a hard edge).
    const SkyIrradiance halfSky = ProjectIrradiance(
        [](const glm::vec3& d) { return glm::vec3(d.y > 0.0F ? 1.0F : 0.0F); },
        128, 256);
    EXPECT_NEAR(IrradianceAt(halfSky, {0, 1, 0}).r, kPi, 0.1F * kPi);
    EXPECT_NEAR(IrradianceAt(halfSky, {0, -1, 0}).r, 0.0F, 0.1F * kPi);
    EXPECT_NEAR(IrradianceAt(halfSky, {1, 0, 0}).r, kPi / 2.0F, 0.02F);
}

TEST(SkyLighting, AnOffSkyGivesNoLight) {
    SkySettings sky;
    sky.enabled = false;
    for (const glm::vec3& c : SkyIrradianceOf(sky).coefficients) {
        EXPECT_EQ(c, glm::vec3(0.0F));
    }
}

TEST(SkyLighting, AnAtmosphereSkyLightsBlueFromAboveAndWarmFromBelow) {
    SkySettings sky;
    sky.enabled = true;
    sky.model = SkyModel::Atmosphere;
    sky.sun.direction = glm::normalize(glm::vec3(0.3F, 0.6F, 0.2F));
    sky.sun.illuminance = Illuminance(100000.0F);
    const SkyIrradiance irradiance = SkyIrradianceOf(sky);
    const glm::vec3 up = IrradianceAt(irradiance, {0, 1, 0});
    const glm::vec3 down = IrradianceAt(irradiance, {0, -1, 0});
    // Daylight: thousands of lux from the blue sky above; from below, the
    // ground's reflection of sunlight reddened by the air, warmer than the
    // sky. (Single scattering keeps the sky dim, so the sunlit ground can
    // send up as much light as the sky sends down.)
    EXPECT_GT(up.b, 1000.0F);
    EXPECT_GT(up.b, up.r);
    EXPECT_GT(down.r / down.b, up.r / up.b);
}

TEST(SkyLighting, AWhiteDielectricUnderAUniformSkyShowsTheSkysLuminance) {
    // The white furnace: a white dielectric reflects every bit of light from
    // all around, diffuse or specular, so it shows the sky's own luminance;
    // a metal reflects no more than that.
    const SkyIrradiance sky = UniformIrradiance(glm::vec3(1.0F));
    const glm::vec3 normal{0, 0, 1};
    for (const float roughness : {0.1F, 0.5F, 1.0F}) {
        for (const float viewCos : {0.2F, 0.7F, 1.0F}) {
            const glm::vec3 toViewer{std::sqrt(1.0F - (viewCos * viewCos)),
                                     0.0F, viewCos};
            const glm::vec3 white =
                AmbientRadiance({.baseColor = glm::vec3(1.0F),
                                 .metallic = 0.0F,
                                 .roughness = roughness},
                                normal, toViewer, sky);
            ExpectNear(white, glm::vec3(1.0F), 1e-4F);
            const glm::vec3 metal =
                AmbientRadiance({.baseColor = glm::vec3(1.0F),
                                 .metallic = 1.0F,
                                 .roughness = roughness},
                                normal, toViewer, sky);
            EXPECT_LE(metal.r, 1.0F + 1e-4F);
            // The fit's reflectance of a rough metal at a grazing view is
            // its lowest, about 0.45.
            EXPECT_GT(metal.r, 0.4F);
        }
    }
}

TEST(SkyLighting, EnvironmentBrdfStaysInsideZeroToOne) {
    for (const float roughness : {0.045F, 0.3F, 0.7F, 1.0F}) {
        for (const float nDotV : {1e-4F, 0.1F, 0.5F, 1.0F}) {
            const glm::vec2 ab = EnvironmentBrdf(roughness, nDotV);
            // The fit's bias dips a few thousandths below zero; lighting
            // clamps the reflectance it gives at zero.
            EXPECT_GE(ab.x, 0.0F);
            EXPECT_GE(ab.y, -0.005F);
            EXPECT_LE(ab.x + ab.y, 1.0F + 1e-3F);
        }
    }
}
