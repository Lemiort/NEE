#include "Pbr.hpp"

#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>

// The same model as shaders/pbr.glsl, step for step: keep them in step.
namespace {
constexpr float kPi = 3.14159265358979F;
// The floor of the viewer's cosine: a viewer at the horizon would divide by
// zero.
constexpr float kMinViewCosine = 1e-4F;
// The largest roughness: the GGX width alpha is the square of roughness.
constexpr float kMaxRoughness = 1.0F;
}  // namespace

float DistributionGgx(float nDotH, float alpha) {
    const float a2 = alpha * alpha;
    const float d = nDotH * nDotH * (a2 - 1.0F) + 1.0F;
    return a2 / (kPi * d * d);
}

float VisibilitySmithGgxCorrelated(float nDotV, float nDotL, float alpha) {
    const float a2 = alpha * alpha;
    const float gv = nDotL * std::sqrt(nDotV * nDotV * (1.0F - a2) + a2);
    const float gl = nDotV * std::sqrt(nDotL * nDotL * (1.0F - a2) + a2);
    return 0.5F / (gv + gl);
}

glm::vec3 FresnelSchlick(float vDotH, const glm::vec3& f0) {
    const float cosine = glm::clamp(vDotH, 0.0F, 1.0F);
    // The fifth power by multiplying, not by std::pow.
    const float oneMinus = 1.0F - cosine;
    const float fifth = oneMinus * oneMinus * oneMinus * oneMinus * oneMinus;
    return f0 + ((glm::vec3(1.0F) - f0) * fifth);
}

glm::vec3 PbrReflectance(const PbrSurface& surface, const glm::vec3& normal,
                         const glm::vec3& toViewer, const glm::vec3& toLight) {
    const float nDotL = glm::dot(normal, toLight);
    if (nDotL <= 0.0F) {
        return glm::vec3(0.0F);
    }
    // The viewer at the horizon would divide by zero.
    const float nDotV = glm::max(glm::dot(normal, toViewer), kMinViewCosine);
    const glm::vec3 h = glm::normalize(toViewer + toLight);
    const float nDotH = glm::clamp(glm::dot(normal, h), 0.0F, 1.0F);
    const float vDotH = glm::clamp(glm::dot(toViewer, h), 0.0F, 1.0F);
    const float roughness =
        glm::clamp(surface.roughness, kMinPbrRoughness, kMaxRoughness);
    const float alpha = roughness * roughness;
    const glm::vec3 f0 = glm::mix(glm::vec3(kDielectricReflectance),
                                  surface.baseColor, surface.metallic);
    const glm::vec3 fresnel = FresnelSchlick(vDotH, f0);
    const glm::vec3 specular =
        fresnel * (DistributionGgx(nDotH, alpha) *
                   VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha));
    const glm::vec3 diffuse = (glm::vec3(1.0F) - fresnel) *
                              (1.0F - surface.metallic) * surface.baseColor /
                              kPi;
    return (diffuse + specular) * nDotL;
}
