#ifndef FORWARD_LIGHT_BUFFER_HPP_INCLUDED
#define FORWARD_LIGHT_BUFFER_HPP_INCLUDED

#include <glad/gl.h>

#include <glm/ext/vector_float4.hpp>
#include <span>
#include <vector>

#include "Light.hpp"

// One light as the forward shader reads it from its storage buffer: the
// std430 layout of ForwardLight in shaders/fragmentShader.fsh.
struct ForwardLightData {
    enum Type : int { kDirectional = 0, kPoint = 1, kSpot = 2 };
    // xyz the position, w the type.
    glm::vec4 positionType{0.0F};
    // xyz the unit direction light travels, w the range of a point or spot.
    glm::vec4 directionRange{0.0F};
    // rgb the tint, a the candela of a point or spot, lux of a directional.
    glm::vec4 colorIntensity{0.0F};
    // x the cosine of the inner cone, y of the outer cone (spots only).
    glm::vec4 cone{0.0F};
};
static_assert(sizeof(ForwardLightData) == 4 * sizeof(glm::vec4));

// The lights of a frame that give light, in the forward shader's layout.
// Black lights, lights of no intensity and lights with no direction are left
// out: they light nothing, and a zero direction would give NaN.
[[nodiscard]] std::vector<ForwardLightData> GatherForwardLights(
    std::span<const DirectionalLight> directionalLights,
    std::span<const PointLight> pointLights,
    std::span<const SpotLight> spotLights);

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
