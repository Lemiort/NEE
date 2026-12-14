#ifndef SKY_LIGHTING_HPP_INCLUDED
#define SKY_LIGHTING_HPP_INCLUDED

#include <array>
#include <functional>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>

#include "Pbr.hpp"
#include "Sky.hpp"

// The light that reaches a scene from all around: the sky's, or a constant
// for scenes without one. It is kept as the irradiance a surface receives,
// by the direction of its normal, in the nine spherical-harmonic
// coefficients of bands 0 to 2 (Ramamoorthi and Hanrahan, "An Efficient
// Representation for Irradiance Environment Maps", 2001): smooth enough for
// diffuse light, and nine vec3 uniforms for a shader. Values are in lux, so
// a surface's ambient luminance is its reflectance times irradiance / pi.
// shaders/ambient.glsl evaluates the same; tests compare the two.
struct SkyIrradiance {
    std::array<glm::vec3, 9> coefficients{};
};

// Integrates the radiance (nits) arriving from every direction into
// irradiance coefficients, over an equal-area grid of latitude x longitude
// samples.
[[nodiscard]] SkyIrradiance ProjectIrradiance(
    const std::function<glm::vec3(const glm::vec3&)>& radiance,
    int latitudeSteps = 32, int longitudeSteps = 64);

// The irradiance of the sky as SkyRadiance describes it (without the sun's
// and moon's discs: the scene's directional lights stand for those). Zero
// while the sky is off.
[[nodiscard]] SkyIrradiance SkyIrradianceOf(const SkySettings& sky);

// The irradiance of light of the same luminance (nits) from every direction.
[[nodiscard]] SkyIrradiance UniformIrradiance(const glm::vec3& luminance);

// The irradiance (lux) on a surface facing `normal` (unit length); never
// negative, though the truncated series can ring below zero.
[[nodiscard]] glm::vec3 IrradianceAt(const SkyIrradiance& irradiance,
                                     const glm::vec3& normal);

// Karis' analytic fit of the split-sum environment BRDF ("Physically Based
// Shading on Mobile", 2014): the scale and bias of F0 that give a surface's
// average specular reflectance of light from all around.
[[nodiscard]] glm::vec2 EnvironmentBrdf(float roughness, float nDotV);

// The light (nits) a surface reflects toward the viewer from the ambient
// light, before occlusion and exposure: Lambert diffuse of the irradiance
// around the normal, and the environment BRDF's specular share of the
// irradiance around the reflected view direction, which leans toward the
// normal as the surface gets rough. Unit-length directions.
[[nodiscard]] glm::vec3 AmbientRadiance(const PbrSurface& surface,
                                        const glm::vec3& normal,
                                        const glm::vec3& toViewer,
                                        const SkyIrradiance& irradiance);

#endif  // SKY_LIGHTING_HPP_INCLUDED
