#ifndef LIGHT_H_INCLUDED
#define LIGHT_H_INCLUDED

#include <glm/ext/vector_float3.hpp>

#include "PhotometricUnits.hpp"
#include "Transformable.hpp"

// A light's color is its tint: a multiplier on its photometric intensity, so
// a white light of 100 cd stays 100 cd whatever the tint. Point and spot
// lights quote their intensity in candela, directional lights in lux.
class Light {
public:
    [[nodiscard]] const glm::vec3& GetColor() const noexcept;

protected:
    void SetColorValue(glm::vec3 color) noexcept;

private:
    glm::vec3 color_{0.0F};
};

class DirectionalLight : public Light {
public:
    DirectionalLight() = default;
    DirectionalLight(float d1, float d2, float d3, float r, float g, float b,
                     Illuminance illuminance);

    [[nodiscard]] const glm::vec3& GetDirection() const noexcept;
    void SetDirection(glm::vec3 direction) noexcept;
    void SetColor(glm::vec3 color) noexcept;
    // The illuminance the light casts: lux arriving on a surface facing it.
    [[nodiscard]] Illuminance GetIlluminance() const noexcept {
        return illuminance_;
    }
    void SetIlluminance(Illuminance illuminance) noexcept {
        illuminance_ = illuminance;
    }

private:
    glm::vec3 direction_{0.0F};
    Illuminance illuminance_{};
};

class PointLight : public Light, public Transformable {
public:
    PointLight(float x, float y, float z, float r, float g, float b,
               LuminousIntensity intensity);
    PointLight(PointLight&&) noexcept = default;
    PointLight& operator=(PointLight&&) noexcept = default;

    void SetPos(glm::vec3 position);
    void SetColor(glm::vec3 color) noexcept;
    [[nodiscard]] float GetRadius() const noexcept;
    // The luminous intensity of the source: candela it sends in its direction.
    [[nodiscard]] LuminousIntensity GetIntensity() const noexcept {
        return intensity_;
    }
    void SetIntensity(LuminousIntensity intensity) noexcept;

private:
    [[nodiscard]] float CalculateRadius() const;

    float radius_{};
    LuminousIntensity intensity_{};
};

class SpotLight : public DirectionalLight, public Transformable {
public:
    SpotLight() = default;
    SpotLight(float targetX, float targetY, float targetZ, float r, float g,
              float b, float positionX, float positionY, float positionZ,
              float cutoff, LuminousIntensity intensity);
    SpotLight(SpotLight&&) noexcept = default;
    SpotLight& operator=(SpotLight&&) noexcept = default;

    [[nodiscard]] glm::vec3 GetPos() const;
    [[nodiscard]] glm::vec3 GetDirection() const;
    [[nodiscard]] glm::vec3 GetTarget() const;
    [[nodiscard]] float GetCutoff() const noexcept;
    // The luminous intensity of the source: candela it sends in its direction.
    [[nodiscard]] LuminousIntensity GetIntensity() const noexcept {
        return intensity_;
    }
    void SetIntensity(LuminousIntensity intensity) noexcept {
        intensity_ = intensity;
    }
    void SetPos(glm::vec3 position);
    void SetTarget(glm::vec3 targetPosition);

private:
    float cutoff_{};
    glm::vec3 target_{0.0F};
    LuminousIntensity intensity_{};
};

#endif  // LIGHT_H_INCLUDED