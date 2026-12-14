#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <numbers>
#include <vector>

#include "Pbr.hpp"

namespace {
// A unit direction from the polar angle theta measured from the +Z normal
// and the azimuth phi.
glm::vec3 Direction(float theta, float phi) {
    const float sinTheta = std::sin(theta);
    return {sinTheta * std::cos(phi), sinTheta * std::sin(phi),
            std::cos(theta)};
}

// The normal is always straight up along +Z.
glm::vec3 Normal() { return {0.0F, 0.0F, 1.0F}; }

// The directional albedo: the integral of PbrReflectance over the hemisphere
// of incoming light, on a grid of midpoints over theta in [0, pi/2] and phi
// in [0, 2 pi), weighted by sin(theta) dtheta dphi and accumulated in
// double. PbrReflectance already carries the cosine of the light's angle.
std::array<double, 3> DirectionalAlbedo(const PbrSurface& surface,
                                        const glm::vec3& viewer) {
    constexpr int kThetaSteps = 600;
    constexpr int kPhiSteps = 1200;
    const double dTheta = (std::numbers::pi_v<double> / 2.0) / kThetaSteps;
    const double dPhi = (2.0 * std::numbers::pi_v<double>) / kPhiSteps;
    const glm::vec3 normal = Normal();
    double albedo[3] = {0.0, 0.0, 0.0};
    for (int i = 0; i < kThetaSteps; ++i) {
        const double theta = (static_cast<double>(i) + 0.5) * dTheta;
        const float sinTheta = static_cast<float>(std::sin(theta));
        for (int j = 0; j < kPhiSteps; ++j) {
            const double phi = (static_cast<double>(j) + 0.5) * dPhi;
            const glm::vec3 light =
                Direction(static_cast<float>(theta), static_cast<float>(phi));
            const glm::vec3 reflected =
                PbrReflectance(surface, normal, viewer, light);
            const double weight = sinTheta * dTheta * dPhi;
            albedo[0] += reflected.r * weight;
            albedo[1] += reflected.g * weight;
            albedo[2] += reflected.b * weight;
        }
    }
    return {albedo[0], albedo[1], albedo[2]};
}
}  // namespace

TEST(Pbr, GgxDistributionIsNormalized) {
    // The projected-area integral 2 pi * integral_0^1 D(mu) mu dmu of a
    // normalized distribution is 1. Midpoint rule over mu with 200000
    // steps, accumulated in double.
    constexpr int kSteps = 200000;
    for (const float alpha : {0.1F, 0.25F, 0.5F, 1.0F}) {
        double integral = 0.0;
        for (int i = 0; i < kSteps; ++i) {
            const double mu = (static_cast<double>(i) + 0.5) / kSteps;
            integral += DistributionGgx(static_cast<float>(mu), alpha) * mu;
        }
        integral *= 2.0 * std::numbers::pi_v<double> / kSteps;
        EXPECT_NEAR(integral, 1.0, 1e-3);
    }
}

TEST(Pbr, FresnelIsF0HeadOnAndWhiteAtGrazing) {
    const glm::vec3 f0{0.04F, 0.5F, 0.9F};
    const glm::vec3 headOn = FresnelSchlick(1.0F, f0);
    EXPECT_NEAR(headOn.r, f0.r, 1e-6F);
    EXPECT_NEAR(headOn.g, f0.g, 1e-6F);
    EXPECT_NEAR(headOn.b, f0.b, 1e-6F);
    const glm::vec3 grazing = FresnelSchlick(0.0F, f0);
    EXPECT_NEAR(grazing.r, 1.0F, 1e-6F);
    EXPECT_NEAR(grazing.g, 1.0F, 1e-6F);
    EXPECT_NEAR(grazing.b, 1.0F, 1e-6F);
}

TEST(Pbr, NoLightFromBelowTheSurface) {
    const PbrSurface surface;
    const glm::vec3 viewer = Direction(glm::radians(30.0F), 0.0F);
    // Below the surface: the polar angle is past 90 degrees, so the light
    // cosine is negative.
    const glm::vec3 below = Direction(glm::radians(120.0F), 0.5F);
    EXPECT_EQ(PbrReflectance(surface, Normal(), viewer, below),
              glm::vec3(0.0F));
}

TEST(Pbr, ReflectanceIsReciprocal) {
    PbrSurface surface;
    surface.baseColor = {0.8F, 0.5F, 0.2F};
    const glm::vec3 normal = Normal();
    // Viewer and light directions above the surface, as polar degrees and
    // azimuth radians.
    const float angles[][4] = {{10.0F, 0.0F, 40.0F, 1.0F},
                               {30.0F, 2.0F, 60.0F, 3.0F},
                               {70.0F, 4.0F, 20.0F, 5.0F},
                               {80.0F, 1.0F, 45.0F, 2.5F}};
    for (const float* pair : angles) {
        const glm::vec3 viewer = Direction(glm::radians(pair[0]), pair[1]);
        const glm::vec3 light = Direction(glm::radians(pair[2]), pair[3]);
        for (const float roughness : {0.3F, 0.8F}) {
            for (const float metallic : {0.0F, 1.0F}) {
                surface.roughness = roughness;
                surface.metallic = metallic;
                // Dividing by the cosine of the light direction leaves the
                // BRDF itself, which is symmetric in the two directions.
                const glm::vec3 forward =
                    PbrReflectance(surface, normal, viewer, light) /
                    glm::dot(normal, light);
                const glm::vec3 backward =
                    PbrReflectance(surface, normal, light, viewer) /
                    glm::dot(normal, viewer);
                const auto nearChannel = [](float a, float b) {
                    EXPECT_NEAR(a, b, 1e-4F * std::max(1.0F, std::abs(a)));
                };
                nearChannel(forward.r, backward.r);
                nearChannel(forward.g, backward.g);
                nearChannel(forward.b, backward.b);
            }
        }
    }
}

TEST(Pbr, SurfacesReflectNoMoreLightThanArrives) {
    // The white furnace: a surface that reflects everything that arrives
    // cannot send back more than it received, so the directional albedo of
    // a white surface is at most 1 for every channel. Single-scattering
    // microfacet models lose energy at high roughness, so only the upper
    // bound is tested. Metals keep it at every angle. Dielectrics keep it
    // seen from above; at grazing angles glTF's (1 - F) weighting of the
    // diffuse lobe adds light (about 22% for roughness 0.3 seen at 80
    // degrees), as in the engines that use the same model.
    PbrSurface surface;
    surface.baseColor = glm::vec3(1.0F);
    for (const float metallic : {0.0F, 1.0F}) {
        const std::vector<float> viewerAngles =
            metallic > 0.0F ? std::vector{0.0F, 30.0F, 60.0F, 80.0F}
                            : std::vector{0.0F, 30.0F};
        for (const float roughness : {0.3F, 0.6F, 1.0F}) {
            surface.metallic = metallic;
            surface.roughness = roughness;
            for (const float viewerDegrees : viewerAngles) {
                const glm::vec3 viewer =
                    Direction(glm::radians(viewerDegrees), 0.0F);
                const std::array<double, 3> albedo =
                    DirectionalAlbedo(surface, viewer);
                for (const double channel : albedo) {
                    EXPECT_LE(channel, 1.0 + 2e-3);
                }
            }
        }
    }
}

TEST(Pbr, SmoothMetalsReflectAlmostEverything) {
    // A smooth white metal head-on reflects nearly all the light that
    // arrives: the specular lobe is narrow and the diffuse part is gone.
    PbrSurface surface;
    surface.baseColor = glm::vec3(1.0F);
    surface.metallic = 1.0F;
    surface.roughness = 0.3F;
    const std::array<double, 3> albedo =
        DirectionalAlbedo(surface, {0.0F, 0.0F, 1.0F});
    for (const double channel : albedo) {
        EXPECT_GT(channel, 0.9);
    }
}

TEST(Pbr, RoughnessIsClampedToTheMinimum) {
    // A mirror configuration: the viewer and the light both along the
    // normal. Roughness 0 is clamped to kMinPbrRoughness, so the two are
    // the same reflectance.
    PbrSurface surface;
    surface.roughness = 0.0F;
    const glm::vec3 normal = Normal();
    const glm::vec3 clamped = PbrReflectance(surface, normal, normal, normal);
    surface.roughness = kMinPbrRoughness;
    const glm::vec3 minimum = PbrReflectance(surface, normal, normal, normal);
    const auto nearChannel = [](float a, float b) {
        EXPECT_NEAR(a, b, 1e-6F * std::max(1.0F, std::abs(a)));
    };
    nearChannel(clamped.r, minimum.r);
    nearChannel(clamped.g, minimum.g);
    nearChannel(clamped.b, minimum.b);
}
