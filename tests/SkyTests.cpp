#include <gtest/gtest.h>

#include <cmath>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "PhotometricUnits.hpp"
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
    sky.sun = {.direction = Toward(sunDegrees), .illuminance = 20.0_lx};
    return sky;
}

float LuminanceOf(glm::vec3 color) {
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
    EXPECT_GT(LuminanceOf(sunSide), LuminanceOf(farSide));
    EXPECT_GT(farSide.b / farSide.r, sunSide.b / sunSide.r);
}

TEST(Sky, TwilightGlowsWhereTheSunSetThenNightIsDark) {
    const float noon =
        LuminanceOf(SkyRadiance(Atmosphere(80.0F), {0.0F, 1.0F, 0.0F}));
    const glm::vec3 glow = SkyRadiance(Atmosphere(-3.0F), Toward(2.0F));
    const glm::vec3 night = SkyRadiance(Atmosphere(-18.0F), Toward(2.0F));
    EXPECT_GT(LuminanceOf(glow), 1.0e-3F * noon);
    EXPECT_GT(LuminanceOf(glow), 10.0F * LuminanceOf(night));
    for (const glm::vec3 direction :
         {glm::vec3(0.0F, 1.0F, 0.0F), Toward(10.0F), Toward(10.0F, 1.0F)}) {
        EXPECT_LT(LuminanceOf(SkyRadiance(Atmosphere(-30.0F), direction)),
                  1.0e-4F * noon);
    }
}

TEST(Sky, MoonlightBrightensTheNightSky) {
    SkySettings sky = Atmosphere(-30.0F);
    const glm::vec3 dark = SkyRadiance(sky, Toward(30.0F, 1.0F));
    sky.moon = {.direction = {0.0F, 1.0F, 0.2F}, .illuminance = 1.0_lx};
    const glm::vec3 moonlit = SkyRadiance(sky, Toward(30.0F, 1.0F));
    EXPECT_GT(LuminanceOf(moonlit), LuminanceOf(dark) + 1.0e-3F);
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
    // The gradient model lets the sun's light through unchanged while it is
    // up: its white tint times its illuminance.
    const SkyBody sun{.direction = {0.0F, 0.5F, -1.0F},
                      .illuminance = 3.0_lx};
    EXPECT_EQ(LightThroughSky(sky, sun), glm::vec3(3.0F));
}

TEST(Sky, RealSunlightLevelsMakeRealSkyBrightness) {
    // The sun above the air on a clear day gives about 100,000 lux; the sky
    // it makes is then bright in thousands of nits, the order of a real
    // clear sky's 8,000 to 10,000 nits at the zenith, and the sun itself
    // still lights the ground with tens of thousands of lux.
    SkySettings sky = Atmosphere(80.0F);
    sky.sun.illuminance = 100000.0_lx;
    const float zenith = LuminanceOf(SkyRadiance(sky, {0.0F, 1.0F, 0.0F}));
    EXPECT_GT(zenith, 1000.0F);
    EXPECT_LT(zenith, 10000.0F);
    const glm::vec3 sunlight = LightThroughSky(sky, sky.sun);
    EXPECT_GT(sunlight.r, 10000.0F);
    EXPECT_LT(sunlight.r, 100000.0F);
}
