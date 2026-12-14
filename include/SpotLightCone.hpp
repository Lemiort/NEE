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
};

// The share of the cutoff angle at which the beam starts to fade.
inline constexpr float kSpotInnerConeFraction = 0.8F;

[[nodiscard]] inline SpotLightCone ConeOf(const SpotLight& light) {
    const float cutoff = glm::radians(light.GetCutoff());
    const float outerCos = glm::cos(cutoff);
    const float distance = glm::length(light.GetDirection());
    return {.range = distance / glm::max(outerCos, 1e-4F),
            .innerCos = glm::cos(cutoff * kSpotInnerConeFraction),
            .outerCos = outerCos};
}

#endif  // SPOT_LIGHT_CONE_HPP_INCLUDED
