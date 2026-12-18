#ifndef FORWARD_LIGHT_BUFFER_HPP_INCLUDED
#define FORWARD_LIGHT_BUFFER_HPP_INCLUDED

#include <glad/gl.h>

#include <cstdint>
#include <glm/ext/vector_float4.hpp>
#include <span>
#include <vector>

#include "Light.hpp"

// One light as the forward shader reads it from its storage buffer: the
// std430 layout of ForwardLight in shaders/fragmentShader.fsh.
struct ForwardLightData {
    enum Type : int { kDirectional = 0, kPoint = 1, kSpot = 2 };
    glm::vec4 positionType{0.0F};
    glm::vec4 directionRange{0.0F};
    glm::vec4 colorIntensity{0.0F};
    // x the cosine of the inner cone, y of the outer cone (spots only).
    glm::vec4 cone{0.0F};
    // x the shadow flag, y the array layer the light's shadow data starts
    // at - a directional light's first cascade - z the light's index within
    // its kind (ShadowPass's key), w a point light's face-matrix base
    // (zero for the other kinds).
    glm::vec4 shadowInfo{0.0F};
};
static_assert(sizeof(ForwardLightData) == 5 * sizeof(glm::vec4));

// The shadow state of one frame's lights, as GatherForwardLights needs it.
struct ForwardShadowState {
    // Layer layout: directional lights take the first directionalSlots
    // layers, spots the next spotSlots, point lights six each (one cube
    // face per layer). A light past its kind's cap casts no forward shadow.
    struct Layout {
        int directionalSlots{};
        int spotSlots{};
        int pointSlots{};
    } layout{};
    // Per kind, whether ShadowPass holds each light's map (rendered this
    // or an earlier frame), indexed by the light's position in its kind.
    // uint8_t rather than bool: callers fill these from std::vector, whose
    // bool specialization has no contiguous storage. Lights a span does
    // not cover read unshadowed.
    std::span<const std::uint8_t> directionalMaps{};
    std::span<const std::uint8_t> spotMaps{};
    std::span<const std::uint8_t> pointMaps{};
};

// The lights of a frame that give light, in the forward shader's layout.
// Black, zero-intensity and directionless lights are left out: they light
// nothing, and a zero direction would give NaN. A dropped light leaves a gap
// the kept lights' source indices do not follow: shadowInfo.z stays the
// light's index within its kind, ShadowPass's key.
[[nodiscard]] std::vector<ForwardLightData> GatherForwardLights(
    std::span<const DirectionalLight> directionalLights,
    std::span<const PointLight> pointLights,
    std::span<const SpotLight> spotLights,
    const ForwardShadowState& shadows);

// The shader storage buffer the forward shader reads its lights from.
class ForwardLightBuffer {
public:
    // The binding point of the ForwardLights block.
    static constexpr GLuint kBinding = 0;

    ForwardLightBuffer();
    ~ForwardLightBuffer();
    ForwardLightBuffer(const ForwardLightBuffer&) = delete;
    ForwardLightBuffer& operator=(const ForwardLightBuffer&) = delete;
    ForwardLightBuffer(ForwardLightBuffer&&) = delete;
    ForwardLightBuffer& operator=(ForwardLightBuffer&&) = delete;

    // Uploads the lights and binds the buffer to kBinding.
    void Upload(std::span<const ForwardLightData> lights);

private:
    GLuint buffer_{};
};

#endif  // FORWARD_LIGHT_BUFFER_HPP_INCLUDED
