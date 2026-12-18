#include "Light.hpp"

#include <cmath>
#include <glm/geometric.hpp>

namespace {
// The radius of the sphere a light of this tint and intensity lights: brighter
// lights reach further. The deferred pipeline scales its stencil volume by it.
float CalculateLightRadius(float red, float green, float blue,
                           float intensity) {
    return ((8.0F *
             std::sqrt(glm::length(glm::vec3(red, green, blue)) * intensity)) +
            1.0F) /
           2.0F;
}
}  // namespace

const glm::vec3& Light::GetColor() const noexcept { return color_; }

void Light::SetColorValue(glm::vec3 value) noexcept { color_ = value; }

DirectionalLight::DirectionalLight(float d1, float d2, float d3, float r,
                                   float g, float b, Illuminance illuminance)
    : direction_{d1, d2, d3}, illuminance_(illuminance) {
    SetColorValue({r, g, b});
    SetShadowsEnabled(true);
}

const glm::vec3& DirectionalLight::GetDirection() const noexcept {
    return direction_;
}

void DirectionalLight::SetDirection(glm::vec3 value) noexcept {
    direction_ = value;
}

void DirectionalLight::SetColor(glm::vec3 value) noexcept {
    SetColorValue(value);
}

float DirectionalLight::GetSunAngularSize() const noexcept {
    return sunAngularSize_;
}

void DirectionalLight::SetSunAngularSize(float radians) noexcept {
    sunAngularSize_ = radians;
}

PointLight::PointLight(float x, float y, float z, float r, float g, float b,
                       LuminousIntensity lightIntensity)
    : radius_(CalculateLightRadius(r, g, b, lightIntensity.Get())),
      intensity_(lightIntensity) {
    SetPosition(x, y, z);
    SetColorValue({r, g, b});
}

void PointLight::SetPos(glm::vec3 position) { SetPosition(position); }

void PointLight::SetColor(glm::vec3 value) noexcept {
    SetColorValue(value);
    radius_ = CalculateRadius();
}

void PointLight::SetIntensity(LuminousIntensity intensity) noexcept {
    intensity_ = intensity;
    radius_ = CalculateRadius();
}

float PointLight::GetRadius() const noexcept { return radius_; }

float PointLight::CalculateRadius() const {
    const auto& color = GetColor();
    return CalculateLightRadius(color.r, color.g, color.b, intensity_.Get());
}

SpotLight::SpotLight(float targetX, float targetY, float targetZ, float r,
                     float g, float b, float positionX, float positionY,
                     float positionZ, float cutoff,
                     LuminousIntensity lightIntensity)
    : DirectionalLight(targetX - positionX, targetY - positionY,
                       targetZ - positionZ, r, g, b, Illuminance{0.0F}),
      cutoff_(cutoff),
      target_(targetX, targetY, targetZ),
      intensity_(lightIntensity) {
    SetPosition(positionX, positionY, positionZ);
    // Spot shadows stay off even though the directional base turns them on.
    SetShadowsEnabled(false);
}

glm::vec3 SpotLight::GetPos() const { return GetPosition(); }

glm::vec3 SpotLight::GetDirection() const {
    return GetTarget() - GetPosition();
}

glm::vec3 SpotLight::GetTarget() const { return target_; }

float SpotLight::GetCutoff() const noexcept { return cutoff_; }

void SpotLight::SetPos(glm::vec3 position) {
    SetPosition(position);
    SetDirection(GetDirection());
}

void SpotLight::SetTarget(glm::vec3 targetPosition) {
    target_ = targetPosition;
    SetDirection(GetDirection());
}
