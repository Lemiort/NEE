#include "ForwardLightBuffer.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cstddef>
#include <glm/geometric.hpp>
#include <span>
#include <vector>

#include "Light.hpp"
#include "SpotLightCone.hpp"

namespace {
bool HasDirection(const glm::vec3& direction) {
    return glm::dot(direction, direction) > 1e-12F;
}

bool Black(const glm::vec3& color) { return color == glm::vec3(0.0F); }
}  // namespace

std::vector<ForwardLightData> GatherForwardLights(
    std::span<const DirectionalLight> directionalLights,
    std::span<const PointLight> pointLights,
    std::span<const SpotLight> spotLights) {
    std::vector<ForwardLightData> lights;
    lights.reserve(directionalLights.size() + pointLights.size() +
                   spotLights.size());
    for (const DirectionalLight& light : directionalLights) {
        const glm::vec3 direction = light.GetDirection();
        if (Black(light.GetColor()) || !HasDirection(direction) ||
            light.GetIlluminance().Get() <= 0.0F) {
            continue;
        }
        lights.push_back(
            {.positionType = glm::vec4(0.0F, 0.0F, 0.0F,
                                       ForwardLightData::kDirectional),
             .directionRange = glm::vec4(glm::normalize(direction), 0.0F),
             .colorIntensity =
                 glm::vec4(light.GetColor(), light.GetIlluminance().Get())});
    }
    for (const PointLight& light : pointLights) {
        if (Black(light.GetColor()) || light.GetIntensity().Get() <= 0.0F) {
            continue;
        }
        lights.push_back(
            {.positionType =
                 glm::vec4(light.GetPosition(), ForwardLightData::kPoint),
             .directionRange = glm::vec4(0.0F, 0.0F, 0.0F, light.GetRadius()),
             .colorIntensity =
                 glm::vec4(light.GetColor(), light.GetIntensity().Get())});
    }
    for (const SpotLight& light : spotLights) {
        const glm::vec3 direction = light.GetDirection();
        if (Black(light.GetColor()) || !HasDirection(direction) ||
            light.GetIntensity().Get() <= 0.0F) {
            continue;
        }
        const SpotLightCone cone = ConeOf(light);
        lights.push_back(
            {.positionType =
                 glm::vec4(light.GetPosition(), ForwardLightData::kSpot),
             .directionRange = glm::vec4(glm::normalize(direction), cone.range),
             .colorIntensity =
                 glm::vec4(light.GetColor(), light.GetIntensity().Get()),
             .cone = glm::vec4(cone.innerCos, cone.outerCos, 0.0F, 0.0F)});
    }
    return lights;
}

ForwardLightBuffer::ForwardLightBuffer() { glCreateBuffers(1, &buffer_); }

ForwardLightBuffer::~ForwardLightBuffer() { glDeleteBuffers(1, &buffer_); }

void ForwardLightBuffer::Upload(std::span<const ForwardLightData> lights) {
    // A buffer of no size cannot be bound, so it always holds one light at
    // least; the shader reads only as many as it is told.
    const std::size_t count = std::max<std::size_t>(lights.size(), 1);
    std::vector<ForwardLightData> data(lights.begin(), lights.end());
    data.resize(count);
    glNamedBufferData(buffer_,
                      static_cast<GLsizeiptr>(count * sizeof(ForwardLightData)),
                      data.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kBinding, buffer_);
}
