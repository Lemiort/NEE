#include "Sky.hpp"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <numbers>

// The same model as shaders/sky.fsh, step for step: keep them in step.
namespace {
constexpr int kViewSteps = 20;
constexpr int kLightSteps = 8;
constexpr float kPi = std::numbers::pi_v<float>;

struct Air {
    const SkyAtmosphere& air;
    float top;  // radius of the top of the air
    explicit Air(const SkyAtmosphere& atmosphere)
        : air(atmosphere),
          top(atmosphere.planetRadiusKm + atmosphere.thicknessKm) {}
};

// Where a ray from inside a sphere around the planet's center leaves it.
float LeaveSphere(glm::vec3 origin, glm::vec3 direction, float radius) {
    const float b = glm::dot(origin, direction);
    const float length = glm::length(origin);
    const float c = (length - radius) * (length + radius);
    const float discriminant = (b * b) - c;
    return discriminant < 0.0F ? -1.0F : -b + std::sqrt(discriminant);
}

// Where a ray hits the planet, or -1 when it misses.
float HitGround(glm::vec3 origin, glm::vec3 direction, float radius) {
    const float b = glm::dot(origin, direction);
    const float length = glm::length(origin);
    const float c = (length - radius) * (length + radius);
    const float discriminant = (b * b) - c;
    if (discriminant < 0.0F || b > 0.0F) {
        return -1.0F;
    }
    const float distance = -b - std::sqrt(discriminant);
    return distance >= 0.0F ? distance : -1.0F;
}

// Rayleigh, Mie and ozone density at a height.
glm::vec3 Densities(const SkyAtmosphere& air, float height) {
    return {std::exp(-height / air.rayleighScaleHeightKm),
            std::exp(-height / air.mieScaleHeightKm),
            std::max(0.0F, 1.0F - (std::abs(height - air.ozoneAltitudeKm) /
                                   air.ozoneHalfWidthKm))};
}

glm::vec3 Extinction(const SkyAtmosphere& air, glm::vec3 depth) {
    return (air.rayleighScattering * depth.x) +
           glm::vec3(air.mieExtinction * depth.y) +
           (air.ozoneAbsorption * depth.z);
}

// Optical depth from a point toward a light; false in the planet's shadow.
bool LightDepth(const Air& air, glm::vec3 point, glm::vec3 light,
                glm::vec3& depth) {
    if (HitGround(point, light, air.air.planetRadiusKm) >= 0.0F) {
        return false;
    }
    const float step = LeaveSphere(point, light, air.top) / kLightSteps;
    depth = glm::vec3(0.0F);
    for (int i = 0; i < kLightSteps; ++i) {
        const glm::vec3 sample =
            point + (light * ((static_cast<float>(i) + 0.5F) * step));
        depth +=
            Densities(air.air, glm::length(sample) - air.air.planetRadiusKm) *
            step;
    }
    return true;
}

float RayleighPhase(float mu) {
    return 3.0F / (16.0F * kPi) * (1.0F + (mu * mu));
}

float MiePhase(float mu, float g) {
    const float g2 = g * g;
    const float denominator =
        std::pow(std::max(1.0F + g2 - (2.0F * g * mu), 1.0e-4F), 1.5F);
    return 3.0F / (8.0F * kPi) * ((1.0F - g2) * (1.0F + (mu * mu))) /
           ((2.0F + g2) * denominator);
}

glm::vec3 Unit(glm::vec3 v) {
    const float length = glm::length(v);
    return length > 0.0F ? v / length : glm::vec3(0.0F);
}

// The light a body gives: its tint times its illuminance in lux. The sky
// shader receives this product as the body's color uniform.
glm::vec3 BodyLight(const SkyBody& body) {
    return body.color * body.illuminance.Get();
}

glm::vec3 Viewer(const SkyAtmosphere& air) {
    return {0.0F, air.planetRadiusKm + std::max(air.viewerAltitudeKm, 0.001F),
            0.0F};
}

// Light scattered toward the viewer along a ray, plus the ground seen
// through the air where the ray hits it; also the ray's transmittance.
glm::vec3 Scatter(const SkySettings& sky, glm::vec3 ray,
                  glm::vec3& transmittance) {
    const Air air(sky.atmosphere);
    const glm::vec3 origin = Viewer(sky.atmosphere);
    const float ground = HitGround(origin, ray, sky.atmosphere.planetRadiusKm);
    const float far =
        ground >= 0.0F ? ground : LeaveSphere(origin, ray, air.top);
    const float step = far / kViewSteps;
    const SkyBody* bodies[2] = {&sky.sun, &sky.moon};
    glm::vec3 rayleigh[2] = {glm::vec3(0.0F), glm::vec3(0.0F)};
    glm::vec3 mie[2] = {glm::vec3(0.0F), glm::vec3(0.0F)};
    glm::vec3 depth(0.0F);
    for (int i = 0; i < kViewSteps; ++i) {
        const glm::vec3 point =
            origin + (ray * ((static_cast<float>(i) + 0.5F) * step));
        const glm::vec3 density =
            Densities(sky.atmosphere,
                      glm::length(point) - sky.atmosphere.planetRadiusKm) *
            step;
        depth += density * 0.5F;
        for (int body = 0; body < 2; ++body) {
            if (bodies[body]->illuminance.Get() == 0.0F) {
                continue;
            }
            glm::vec3 lightDepth;
            if (!LightDepth(air, point, Unit(bodies[body]->direction),
                            lightDepth)) {
                continue;
            }
            const glm::vec3 through =
                glm::exp(-Extinction(sky.atmosphere, depth + lightDepth));
            rayleigh[body] += through * density.x;
            mie[body] += through * density.y;
        }
        depth += density * 0.5F;
    }
    transmittance = glm::exp(-Extinction(sky.atmosphere, depth));
    glm::vec3 light(0.0F);
    for (int body = 0; body < 2; ++body) {
        const float mu = glm::dot(ray, Unit(bodies[body]->direction));
        light += BodyLight(*bodies[body]) *
                 ((sky.atmosphere.rayleighScattering * RayleighPhase(mu) *
                   rayleigh[body]) +
                  (sky.atmosphere.mieScattering *
                   MiePhase(mu, sky.atmosphere.mieAnisotropy) * mie[body]));
    }
    if (ground >= 0.0F) {
        // The ground reflects the sunlight and moonlight that reach it.
        glm::vec3 lit(0.0F);
        for (const SkyBody* body : bodies) {
            const glm::vec3 toward = Unit(body->direction);
            glm::vec3 lightDepth;
            if (body->illuminance.Get() != 0.0F &&
                LightDepth(air, origin, toward, lightDepth)) {
                lit += BodyLight(*body) *
                       glm::exp(-Extinction(sky.atmosphere, lightDepth)) *
                       std::max(toward.y, 0.0F);
            }
        }
        light += sky.ground * lit / kPi * transmittance;
    }
    return light;
}

glm::vec3 Gradient(const SkySettings& sky, glm::vec3 ray) {
    const float up = ray.y;
    glm::vec3 color = up >= 0.0F
                          ? glm::mix(sky.horizon, sky.zenith, std::sqrt(up))
                          : glm::mix(sky.horizon, sky.ground,
                                     glm::smoothstep(0.0F, 0.1F, -up));
    if (sky.sun.direction != glm::vec3(0.0F)) {
        const float facing = glm::dot(ray, Unit(sky.sun.direction));
        color +=
            sky.glowColor * std::pow(std::max(facing, 0.0F), sky.glowExponent);
    }
    return color;
}
}  // namespace

glm::vec3 SkyRadiance(const SkySettings& sky, glm::vec3 direction) {
    const glm::vec3 ray = Unit(direction);
    glm::vec3 color(0.0F);
    if (sky.model == SkyModel::Atmosphere) {
        glm::vec3 transmittance;
        color = Scatter(sky, ray, transmittance);
    } else {
        color = Gradient(sky, ray);
    }
    color +=
        sky.horizonGlow *
        std::exp(-std::abs(ray.y) / std::max(sky.horizonGlowHeight, 1.0e-4F));
    return glm::mix(color, sky.cloudColor,
                    std::clamp(sky.cloudCover, 0.0F, 1.0F));
}

glm::vec3 LightThroughSky(const SkySettings& sky, const SkyBody& body) {
    const glm::vec3 toward = Unit(body.direction);
    if (sky.model != SkyModel::Atmosphere) {
        return toward.y >= 0.0F ? BodyLight(body) : glm::vec3(0.0F);
    }
    const Air air(sky.atmosphere);
    glm::vec3 depth;
    if (!LightDepth(air, Viewer(sky.atmosphere), toward, depth)) {
        return glm::vec3(0.0F);
    }
    return BodyLight(body) * glm::exp(-Extinction(sky.atmosphere, depth));
}
