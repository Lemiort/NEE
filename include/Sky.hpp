#ifndef SKY_HPP_INCLUDED
#define SKY_HPP_INCLUDED

#include <glm/ext/vector_float3.hpp>

#include "PhotometricUnits.hpp"

// The sky PostProcess::SetSky draws wherever no surface covers the
// screen, behind transparent meshes and particles. Its colors are luminance
// in nits and the sun's and moon's light is illuminance in lux, the engine's
// photometric units; like every other HDR light the sky is pre-exposed by
// the camera, so a bright sun blooms. The engine has no clock: the
// application moves the sun and moon and sets the rest.

// How the sky's color is found.
enum class SkyModel {
    // Colors given by the application: a gradient from the horizon to the
    // zenith, with a glow around the sun.
    Gradient,
    // Sunlight and moonlight scattered once by air (Rayleigh), haze (Mie)
    // and absorbed by ozone, with the planet's shadow: blue by day, red at
    // dawn and dusk, a glow after sunset, dark at night.
    Atmosphere,
};

// The sun or the moon. An illuminance of 0 (the default) leaves it out.
struct SkyBody {
    // Toward it from the viewer; need not be unit length.
    glm::vec3 direction{0.0F, 1.0F, 0.0F};
    // Its tint: a multiplier on its illuminance, like a light's color, white
    // by default.
    glm::vec3 color{1.0F};
    // The light it gives, in lux: in the atmosphere model the illuminance
    // reaching the top of the air, which also lights its disc as seen through
    // the air; in the gradient model the illuminance of its disc.
    Illuminance illuminance{};
    float radiusDegrees{0.5F};
};

// The air of the atmosphere model, by default Earth's. Lengths in
// kilometers, coefficients per kilometer (Bruneton's 2017 values).
struct SkyAtmosphere {
    float planetRadiusKm{6360.0F};
    float thicknessKm{100.0F};
    float viewerAltitudeKm{0.2F};
    glm::vec3 rayleighScattering{5.802e-3F, 13.558e-3F, 33.1e-3F};
    float rayleighScaleHeightKm{8.0F};
    float mieScattering{3.996e-3F};
    float mieExtinction{4.44e-3F};
    float mieScaleHeightKm{1.2F};
    // How strongly haze scatters forward, around the sun: 0 evenly, near 1
    // in a tight halo.
    float mieAnisotropy{0.8F};
    // Ozone, in a layer thickest at ozoneAltitudeKm and gone ozoneHalfWidthKm
    // above and below it.
    glm::vec3 ozoneAbsorption{0.65e-3F, 1.881e-3F, 0.085e-3F};
    float ozoneAltitudeKm{25.0F};
    float ozoneHalfWidthKm{15.0F};
};

struct SkySettings {
    // Off by default: the background stays black.
    bool enabled{false};
    SkyModel model{SkyModel::Gradient};

    // The gradient model: straight up, at the horizon, and the glow around
    // the sun, `glowColor` toward it and fading as
    // pow(cos(angle), glowExponent). All the colors here are luminance in
    // nits.
    glm::vec3 zenith{0.2F, 0.4F, 0.8F};
    glm::vec3 horizon{0.6F, 0.7F, 0.85F};
    glm::vec3 glowColor{0.0F};
    float glowExponent{8.0F};
    // Below the horizon: its color in the gradient model; in the atmosphere
    // model how much of the sunlight and moonlight reaching it it reflects
    // (its albedo), seen through the air.
    glm::vec3 ground{0.1F, 0.1F, 0.1F};

    SkyBody sun;
    SkyBody moon;
    SkyAtmosphere atmosphere;

    // Added in both models. Stars: how bright they are in nits (0: none);
    // they fade out where the sky is bright. A glow over the horizon all
    // around, such as a city's light, in nits, fading to 1/e above and below
    // it at the height whose sine is horizonGlowHeight.
    float stars{0.0F};
    glm::vec3 horizonGlow{0.0F};
    float horizonGlowHeight{0.1F};
    // Clouds over everything: the sky turns `cloudColor` (nits) by
    // `cloudCover` (0 to 1), and the discs and stars fade by as much.
    glm::vec3 cloudColor{0.5F};
    float cloudCover{0.0F};
};

// The sky's color in a direction from the viewer, as the pipeline draws it,
// without the discs of the sun and moon and without stars: for lighting a
// scene by its sky. Luminance in nits.
[[nodiscard]] glm::vec3 SkyRadiance(const SkySettings& sky,
                                    glm::vec3 direction);

// The light of the sun or moon that reaches the viewer, as illuminance in
// lux: its tint times its illuminance, dimmed and reddened by the air in the
// atmosphere model, black when the planet hides it. Clouds are left out.
[[nodiscard]] glm::vec3 LightThroughSky(const SkySettings& sky,
                                        const SkyBody& body);

#endif  // SKY_HPP_INCLUDED
