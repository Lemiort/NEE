#include "SkyLighting.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <glm/common.hpp>
#include <glm/ext/vector_float4.hpp>
#include <glm/geometric.hpp>
#include <numbers>

// The same math as shaders/ambient.glsl, step for step: keep them in step.
namespace {
constexpr float kPi = std::numbers::pi_v<float>;

// The real spherical harmonics of bands 0 to 2, in the order the
// coefficients are kept.
std::array<float, 9> Basis(const glm::vec3& d) {
    return {0.282095F,
            0.488603F * d.y,
            0.488603F * d.z,
            0.488603F * d.x,
            1.092548F * d.x * d.y,
            1.092548F * d.y * d.z,
            0.315392F * ((3.0F * d.z * d.z) - 1.0F),
            1.092548F * d.x * d.z,
            0.546274F * ((d.x * d.x) - (d.y * d.y))};
}

// The clamped cosine lobe's convolution weight for each band: radiance
// coefficients times these are irradiance coefficients.
constexpr std::array<float, 9> kCosineLobe{
    kPi,        2.0F * kPi / 3.0F, 2.0F * kPi / 3.0F, 2.0F * kPi / 3.0F,
    kPi / 4.0F, kPi / 4.0F,        kPi / 4.0F,        kPi / 4.0F,
    kPi / 4.0F};
}  // namespace

SkyIrradiance ProjectIrradiance(
    const std::function<glm::vec3(const glm::vec3&)>& radiance,
    int latitudeSteps, int longitudeSteps) {
    SkyIrradiance result;
    const int rows = std::max(latitudeSteps, 1);
    const int columns = std::max(longitudeSteps, 1);
    // Steps even in the height y and in longitude cover equal areas.
    const float weight = 4.0F * kPi / static_cast<float>(rows * columns);
    for (int row = 0; row < rows; ++row) {
        const float y = -1.0F + ((static_cast<float>(row) + 0.5F) * 2.0F /
                                 static_cast<float>(rows));
        const float ring = std::sqrt(std::max(1.0F - (y * y), 0.0F));
        for (int column = 0; column < columns; ++column) {
            const float longitude = (static_cast<float>(column) + 0.5F) * 2.0F *
                                    kPi / static_cast<float>(columns);
            const glm::vec3 direction{ring * std::cos(longitude), y,
                                      ring * std::sin(longitude)};
            const glm::vec3 light = radiance(direction) * weight;
            const std::array<float, 9> basis = Basis(direction);
            for (std::size_t i = 0; i < basis.size(); ++i) {
                result.coefficients.at(i) += light * basis.at(i);
            }
        }
    }
    for (std::size_t i = 0; i < kCosineLobe.size(); ++i) {
        result.coefficients.at(i) *= kCosineLobe.at(i);
    }
    return result;
}

SkyIrradiance SkyIrradianceOf(const SkySettings& sky) {
    if (!sky.enabled) {
        return {};
    }
    return ProjectIrradiance([&sky](const glm::vec3& direction) {
        return SkyRadiance(sky, direction);
    });
}

SkyIrradiance UniformIrradiance(const glm::vec3& luminance) {
    // Light L from everywhere gives pi L lux on any surface; only the
    // constant band carries it.
    SkyIrradiance result;
    result.coefficients.at(0) = luminance * (kPi / 0.282095F);
    return result;
}

glm::vec3 IrradianceAt(const SkyIrradiance& irradiance,
                       const glm::vec3& normal) {
    const std::array<float, 9> basis = Basis(normal);
    glm::vec3 sum(0.0F);
    for (std::size_t i = 0; i < basis.size(); ++i) {
        sum += irradiance.coefficients.at(i) * basis.at(i);
    }
    return glm::max(sum, glm::vec3(0.0F));
}

glm::vec2 EnvironmentBrdf(float roughness, float nDotV) {
    const glm::vec4 c0{-1.0F, -0.0275F, -0.572F, 0.022F};
    const glm::vec4 c1{1.0F, 0.0425F, 1.04F, -0.04F};
    const glm::vec4 r = (c0 * roughness) + c1;
    const float a004 =
        (std::min(r.x * r.x, std::exp2(-9.28F * nDotV)) * r.x) + r.y;
    return (glm::vec2(-1.04F, 1.04F) * a004) + glm::vec2(r.z, r.w);
}

glm::vec3 AmbientRadiance(const PbrSurface& surface, const glm::vec3& normal,
                          const glm::vec3& toViewer,
                          const SkyIrradiance& irradiance) {
    // The same floors as PbrReflectance.
    constexpr float kMinViewCosine = 1e-4F;
    const float nDotV = std::max(glm::dot(normal, toViewer), kMinViewCosine);
    const float roughness =
        std::clamp(surface.roughness, kMinPbrRoughness, 1.0F);
    const glm::vec3 f0 = glm::mix(glm::vec3(kDielectricReflectance),
                                  surface.baseColor, surface.metallic);
    const glm::vec2 brdf = EnvironmentBrdf(roughness, nDotV);
    // The fit's bias dips just below zero for dark F0; reflectance cannot.
    const glm::vec3 specular =
        glm::max((f0 * brdf.x) + glm::vec3(brdf.y), glm::vec3(0.0F));
    // Rough surfaces gather their reflection from around the normal, smooth
    // ones from the mirror direction.
    const glm::vec3 mirror = glm::reflect(-toViewer, normal);
    const glm::vec3 reflected =
        glm::normalize(glm::mix(mirror, normal, roughness * roughness));
    const glm::vec3 diffuse = surface.baseColor * (1.0F - surface.metallic) *
                              (glm::vec3(1.0F) - specular);
    return ((diffuse * IrradianceAt(irradiance, normal)) +
            (specular * IrradianceAt(irradiance, reflected))) /
           kPi;
}
