#include "ForwardLightBuffer.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cstddef>
#include <glm/geometric.hpp>
#include <span>
#include <vector>

#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "SpotLightCone.hpp"

namespace {
bool Black(const glm::vec3& color) { return color == glm::vec3(0.0F); }

bool MapExists(std::span<const std::uint8_t> maps, std::size_t index) {
    return index < maps.size() && maps[index] != 0;
}

// A kind's slot cap as a non-negative count.
std::size_t SlotCount(int slots) {
    return slots > 0 ? static_cast<std::size_t>(slots) : 0U;
}

// The bases follow the layout even past the cap, where the flag is off and
// the shader never reads them.
glm::vec4 ShadowInfo(const Light& light, bool mapExists, bool slotFits,
                     std::size_t index, std::size_t layerBase,
                     std::size_t faceMatrixBase) {
    const bool enabled = light.AreShadowsEnabled() && mapExists && slotFits;
    return glm::vec4(enabled ? 1.0F : 0.0F, static_cast<float>(layerBase),
                     static_cast<float>(index),
                     static_cast<float>(faceMatrixBase));
}
}  // namespace

std::vector<ForwardLightData> GatherForwardLights(
    std::span<const DirectionalLight> directionalLights,
    std::span<const PointLight> pointLights,
    std::span<const SpotLight> spotLights, const ForwardShadowState& shadows) {
    std::vector<ForwardLightData> lights;
    lights.reserve(directionalLights.size() + pointLights.size() +
                   spotLights.size());
    const std::size_t dirSlots = SlotCount(shadows.layout.directionalSlots);
    const std::size_t spotSlots = SlotCount(shadows.layout.spotSlots);
    const std::size_t pointSlots = SlotCount(shadows.layout.pointSlots);
    // A directional light's cascades run contiguously, light i starting at
    // i * kDirectionalShadowCascades; the spot and point kinds follow the
    // directional block.
    const std::size_t spotLayerBase = dirSlots * kDirectionalShadowCascades;
    const std::size_t pointLayerBase = spotLayerBase + spotSlots;
    for (std::size_t index = 0; index < directionalLights.size(); ++index) {
        const DirectionalLight& light = directionalLights[index];
        const glm::vec3 direction = light.GetDirection();
        if (Black(light.GetColor()) || !HasUsableDirection(direction) ||
            light.GetIlluminance().Get() <= 0.0F) {
            continue;
        }
        lights.push_back(
            {.positionType = glm::vec4(0.0F, 0.0F, 0.0F,
                                       ForwardLightData::kDirectional),
             .directionRange = glm::vec4(glm::normalize(direction), 0.0F),
             .colorIntensity =
                 glm::vec4(light.GetColor(), light.GetIlluminance().Get()),
             .shadowInfo =
                 ShadowInfo(light, MapExists(shadows.directionalMaps, index),
                            index < dirSlots, index,
                            index * kDirectionalShadowCascades, 0U)});
    }
    for (std::size_t index = 0; index < pointLights.size(); ++index) {
        const PointLight& light = pointLights[index];
        if (Black(light.GetColor()) || light.GetIntensity().Get() <= 0.0F) {
            continue;
        }
        lights.push_back(
            {.positionType =
                 glm::vec4(light.GetPosition(), ForwardLightData::kPoint),
             .directionRange = glm::vec4(0.0F, 0.0F, 0.0F, light.GetRadius()),
             .colorIntensity =
                 glm::vec4(light.GetColor(), light.GetIntensity().Get()),
             .shadowInfo =
                 ShadowInfo(light, MapExists(shadows.pointMaps, index),
                            index < pointSlots, index,
                            pointLayerBase + kCubeFaceCount * index,
                             kCubeFaceCount * index)});
    }
    for (std::size_t index = 0; index < spotLights.size(); ++index) {
        const SpotLight& light = spotLights[index];
        const glm::vec3 direction = light.GetDirection();
        if (Black(light.GetColor()) || !HasUsableDirection(direction) ||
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
             .cone = glm::vec4(cone.innerCos, cone.outerCos, 0.0F, 0.0F),
             .shadowInfo =
                 ShadowInfo(light, MapExists(shadows.spotMaps, index),
                            index < spotSlots, index, spotLayerBase + index,
                            0U)});
    }
    return lights;
}

ForwardLightBuffer::ForwardLightBuffer() { glCreateBuffers(1, &buffer_); }

ForwardLightBuffer::~ForwardLightBuffer() { glDeleteBuffers(1, &buffer_); }

void ForwardLightBuffer::Upload(std::span<const ForwardLightData> lights) {
    // A buffer of no size cannot be bound; it always holds one light at
    // least, and the shader reads only as many as it is told.
    const std::size_t count = std::max<std::size_t>(lights.size(), 1);
    std::vector<ForwardLightData> data(lights.begin(), lights.end());
    data.resize(count);
    glNamedBufferData(buffer_,
                      static_cast<GLsizeiptr>(count * sizeof(ForwardLightData)),
                      data.data(), GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kBinding, buffer_);
}
