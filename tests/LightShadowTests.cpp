#include <gtest/gtest.h>

#include <utility>

#include "Light.hpp"
#include "PhotometricUnits.hpp"

TEST(LightShadows, DirectionalLightsCastShadowsByDefault) {
    EXPECT_TRUE(DirectionalLight{}.AreShadowsEnabled());
    EXPECT_TRUE((DirectionalLight(0.0F, -1.0F, -1.0F, 1.0F, 1.0F, 1.0F, 2.0_lx))
                    .AreShadowsEnabled());
}

TEST(LightShadows, SpotLightsStayOutOfTheDirectionalDefault) {
    // SpotLight derives from DirectionalLight; its constructors must reset the
    // inherited sun default back to off.
    EXPECT_FALSE(SpotLight{}.AreShadowsEnabled());
    EXPECT_FALSE((SpotLight(0.0F, 0.0F, -2.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                            0.0F, 30.0F, 400.0_cd))
                     .AreShadowsEnabled());
    // Viewed through the directional slice, a spot still behaves as a spot.
    const SpotLight spot{};
    const DirectionalLight& slice = spot;
    EXPECT_FALSE(slice.AreShadowsEnabled());
}

TEST(LightShadows, PointLightsShadowsAreOffByDefault) {
    EXPECT_FALSE((PointLight(0.3F, 0.2F, -1.65F, 1.0F, 0.9F, 0.8F, 4.0_cd))
                     .AreShadowsEnabled());
}

TEST(LightShadows, TheToggleRoundTripsOnEveryType) {
    DirectionalLight directional{};
    directional.SetShadowsEnabled(false);
    EXPECT_FALSE(directional.AreShadowsEnabled());
    directional.SetShadowsEnabled(true);
    EXPECT_TRUE(directional.AreShadowsEnabled());

    PointLight point(1.0F, 2.0F, 3.0F, 1.0F, 1.0F, 1.0F, 400.0_cd);
    point.SetShadowsEnabled(true);
    EXPECT_TRUE(point.AreShadowsEnabled());
    point.SetShadowsEnabled(false);
    EXPECT_FALSE(point.AreShadowsEnabled());

    SpotLight spot{};
    spot.SetShadowsEnabled(true);
    EXPECT_TRUE(spot.AreShadowsEnabled());
    spot.SetShadowsEnabled(false);
    EXPECT_FALSE(spot.AreShadowsEnabled());
}

TEST(LightShadows, MoveConstructionPreservesTheFlag) {
    PointLight point(1.0F, 2.0F, 3.0F, 1.0F, 1.0F, 1.0F, 400.0_cd);
    point.SetShadowsEnabled(true);
    const PointLight movedPoint(std::move(point));
    EXPECT_TRUE(movedPoint.AreShadowsEnabled());

    SpotLight spot{};
    spot.SetShadowsEnabled(true);
    const SpotLight movedSpot(std::move(spot));
    EXPECT_TRUE(movedSpot.AreShadowsEnabled());
}
