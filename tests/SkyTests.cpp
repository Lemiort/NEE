#include <gtest/gtest.h>

#include <cmath>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "Sky.hpp"

namespace {
// The sun at an elevation, straight ahead (-Z).
glm::vec3 Toward(float degrees, float forward = -1.0F) {
    const float angle = glm::radians(degrees);
    return {0.0F, std::sin(angle), forward * std::cos(angle)};
}

SkySettings Atmosphere(float sunDegrees) {
    SkySettings sky;
    sky.enabled = true;
    sky.model = SkyModel::Atmosphere;
    sky.ground = glm::vec3(0.0F);
    sky.sun = {.direction = Toward(sunDegrees), .color = glm::vec3(20.0F)};
    return sky;
}

float Luminance(glm::vec3 color) {
    return glm::dot(color, glm::vec3(0.2126F, 0.7152F, 0.0722F));
}
}  // namespace

TEST(Sky, NoonIsBlueOverheadAndPalerAtTheHorizon) {
    const SkySettings sky = Atmosphere(80.0F);
    const glm::vec3 zenith = SkyRadiance(sky, {0.0F, 1.0F, 0.0F});
    const glm::vec3 horizon = SkyRadiance(sky, {1.0F, 0.02F, 0.0F});
    EXPECT_GT(zenith.b, 2.0F * zenith.r);
    EXPECT_GT(zenith.b, 0.05F);
    // The long path near the horizon whitens the blue.
    EXPECT_LT(horizon.b / horizon.r, zenith.b / zenith.r);
}

TEST(Sky, SunsetReddensTheHorizonTowardTheSun) {
    const SkySettings sky = Atmosphere(1.0F);
    const glm::vec3 sunSide = SkyRadiance(sky, Toward(3.0F));
    const glm::vec3 farSide = SkyRadiance(sky, Toward(3.0F, 1.0F));
    EXPECT_GT(sunSide.r, sunSide.b);
    EXPECT_GT(Luminance(sunSide), Luminance(farSide));
    EXPECT_GT(farSide.b / farSide.r, sunSide.b / sunSide.r);
}

TEST(Sky, TwilightGlowsWhereTheSunSetThenNightIsDark) {
    const float noon =
        Luminance(SkyRadiance(Atmosphere(80.0F), {0.0F, 1.0F, 0.0F}));
    const glm::vec3 glow = SkyRadiance(Atmosphere(-3.0F), Toward(2.0F));
    const glm::vec3 night = SkyRadiance(Atmosphere(-18.0F), Toward(2.0F));
    EXPECT_GT(Luminance(glow), 1.0e-3F * noon);
    EXPECT_GT(Luminance(glow), 10.0F * Luminance(night));
    for (const glm::vec3 direction :
         {glm::vec3(0.0F, 1.0F, 0.0F), Toward(10.0F), Toward(10.0F, 1.0F)}) {
        EXPECT_LT(Luminance(SkyRadiance(Atmosphere(-30.0F), direction)),
                  1.0e-4F * noon);
    }
}

TEST(Sky, MoonlightBrightensTheNightSky) {
    SkySettings sky = Atmosphere(-30.0F);
    const glm::vec3 dark = SkyRadiance(sky, Toward(30.0F, 1.0F));
    sky.moon = {.direction = {0.0F, 1.0F, 0.2F}, .color = glm::vec3(1.0F)};
    const glm::vec3 moonlit = SkyRadiance(sky, Toward(30.0F, 1.0F));
    EXPECT_GT(Luminance(moonlit), Luminance(dark) + 1.0e-3F);
    EXPECT_GT(moonlit.b, moonlit.r);
}

TEST(Sky, SunlightReddensNearTheHorizonAndGoesBelowIt) {
    const SkySettings noonSky = Atmosphere(80.0F);
    const glm::vec3 noon = LightThroughSky(noonSky, noonSky.sun);
    EXPECT_GT(noon.r, 0.8F * 20.0F);
    EXPECT_GT(noon.b, 0.6F * 20.0F);
    const SkySettings lowSky = Atmosphere(2.0F);
    const glm::vec3 low = LightThroughSky(lowSky, lowSky.sun);
    EXPECT_GT(low.r, 2.0F * low.b);
    EXPECT_LT(low.r, noon.r);
    const SkySettings setSky = Atmosphere(-2.0F);
    EXPECT_EQ(LightThroughSky(setSky, setSky.sun), glm::vec3(0.0F));
}

TEST(Sky, GradientGlowAndCloudsAddUp) {
    SkySettings sky;
    sky.enabled = true;
    sky.zenith = {0.0F, 0.0F, 1.0F};
    sky.horizon = {1.0F, 0.0F, 0.0F};
    sky.sun.direction = {0.0F, 0.0F, 0.0F};
    EXPECT_EQ(SkyRadiance(sky, {0.0F, 1.0F, 0.0F}), sky.zenith);
    EXPECT_EQ(SkyRadiance(sky, {0.0F, 0.0F, -1.0F}), sky.horizon);
    sky.horizonGlow = {0.0F, 0.5F, 0.0F};
    EXPECT_EQ(SkyRadiance(sky, {0.0F, 0.0F, -1.0F}),
              glm::vec3(1.0F, 0.5F, 0.0F));
    sky.cloudColor = glm::vec3(0.25F);
    sky.cloudCover = 1.0F;
    EXPECT_EQ(SkyRadiance(sky, {0.0F, 1.0F, 0.0F}), glm::vec3(0.25F));
    // The gradient model lets the sun through unchanged while it is up.
    const SkyBody sun{.direction = {0.0F, 0.5F, -1.0F},
                      .color = glm::vec3(3.0F)};
    EXPECT_EQ(LightThroughSky(sky, sun), glm::vec3(3.0F));
}
