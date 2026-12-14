#ifndef SPOT_LIGHT_CONE_HPP_INCLUDED
#define SPOT_LIGHT_CONE_HPP_INCLUDED

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "Light.hpp"

// What the light shaders need of a spot light's cone. Both pipelines use it,
// so a spot looks the same in each.
struct SpotLightCone {
    // How far the light reaches: the slant length of the cone, from the light
    // to the rim of its base, which is as far as the deferred light volume
    // goes. The light fades smoothly to nothing there.
    float range;
    // The beam is at full strength inside the inner cone and fades out
    // between it and the outer cone, whose half-angle is the cutoff.
    float innerCos;
    float outerCos;
    // The radius of the cone's base, at the end of its range: the deferred
    // light volume's width.
    float baseRadius;
};

// The share of the cutoff angle at which the beam starts to fade.
inline constexpr float kSpotInnerConeFraction = 0.8F;
// The cutoff is clamped to a cone the shaders can light: at 0 degrees the
// inner and outer cones meet and smoothstep is undefined, at 90 or more the
// cone opens into a plane and its range runs to infinity.
inline constexpr float kMinSpotCutoffDegrees = 0.5F;
inline constexpr float kMaxSpotCutoffDegrees = 89.0F;

[[nodiscard]] inline SpotLightCone ConeOf(const SpotLight& light) {
    const float cutoff = glm::radians(glm::clamp(
        light.GetCutoff(), kMinSpotCutoffDegrees, kMaxSpotCutoffDegrees));
    const float outerCos = glm::cos(cutoff);
    const float range = glm::length(light.GetDirection()) / outerCos;
    return {.range = range,
            .innerCos = glm::cos(cutoff * kSpotInnerConeFraction),
            .outerCos = outerCos,
            .baseRadius = range * glm::tan(cutoff)};
}

#endif  // SPOT_LIGHT_CONE_HPP_INCLUDED
