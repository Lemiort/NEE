#ifndef SKY_HPP_INCLUDED
#define SKY_HPP_INCLUDED

#include <glm/ext/vector_float3.hpp>

// A sky drawn wherever no surface covers the screen, behind transparent
// meshes and particles. Colors are HDR light, like emissive colors, so a sun
// brighter than 1 blooms. The sky is off (the background stays black) until
// set with `enabled`.
struct SkySettings {
    bool enabled{false};
    // Straight up, at the horizon, and below it: the sky blends from the
    // horizon up to the zenith, and fades to the ground just under the
    // horizon.
    glm::vec3 zenith{0.2F, 0.4F, 0.8F};
    glm::vec3 horizon{0.6F, 0.7F, 0.85F};
    glm::vec3 ground{0.1F, 0.1F, 0.1F};
    // From the viewer toward the sun, the opposite of the direction its
    // light travels; need not be unit length. Zero length hides the sun.
    glm::vec3 sunDirection{0.0F, 1.0F, 0.0F};
    // The sun's disc, hidden below the horizon; black hides it.
    glm::vec3 sunColor{0.0F};
    float sunRadiusDegrees{0.5F};
    // Haze around the sun, `glowColor` toward it and fading as
    // pow(cos(angle), glowExponent): a larger exponent is a tighter glow.
    glm::vec3 glowColor{0.0F};
    float glowExponent{8.0F};
};

#endif  // SKY_HPP_INCLUDED
