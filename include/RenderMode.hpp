#ifndef RENDER_MODE_HPP_INCLUDED
#define RENDER_MODE_HPP_INCLUDED

#include <array>
#include <cstddef>
#include <string_view>

enum class RenderMode {
    DeferredShading,
    PositionBuffer,
    BaseColorBuffer,
    NormalBuffer,
    MetallicRoughnessBuffer,
    EmissiveBuffer,
    ForwardRendering,
    ShadowMap
};

struct RenderModeDescriptor {
    RenderMode mode;
    std::string_view description;
};

inline constexpr std::array kRenderModes{
    RenderModeDescriptor{RenderMode::DeferredShading, "Deferred shading"},
    RenderModeDescriptor{RenderMode::PositionBuffer, "Position buffer"},
    RenderModeDescriptor{RenderMode::BaseColorBuffer, "Base color buffer"},
    RenderModeDescriptor{RenderMode::NormalBuffer, "Normal buffer"},
    RenderModeDescriptor{RenderMode::MetallicRoughnessBuffer,
                         "Metallic-roughness buffer"},
    RenderModeDescriptor{RenderMode::EmissiveBuffer, "Emissive buffer"},
    RenderModeDescriptor{RenderMode::ForwardRendering, "Forward rendering"},
    RenderModeDescriptor{RenderMode::ShadowMap, "Shadow map"},
};

[[nodiscard]] constexpr std::string_view GetRenderModeDescription(
    RenderMode mode) {
    for (const auto& descriptor : kRenderModes) {
        if (descriptor.mode == mode) {
            return descriptor.description;
        }
    }
    return "Unknown rendering mode";
}

[[nodiscard]] constexpr RenderMode GetNextRenderMode(RenderMode mode) {
    for (std::size_t index = 0; index < kRenderModes.size(); ++index) {
        if (kRenderModes.at(index).mode == mode) {
            return kRenderModes.at((index + 1) % kRenderModes.size()).mode;
        }
    }
    return kRenderModes.front().mode;
}

#endif  // RENDER_MODE_HPP_INCLUDED
