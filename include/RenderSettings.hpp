#ifndef RENDER_SETTINGS_HPP_INCLUDED
#define RENDER_SETTINGS_HPP_INCLUDED

#include <filesystem>
#include <optional>

#include "BloomPass.hpp"
#include "PostProcess.hpp"
#include "ScreenSpaceReflections.hpp"
#include "ShadowPass.hpp"

class DeferredPipeline;
class ForwardPipeline;

// The settings a game offers its players, as one value to apply and store.
struct RenderSettings {
    ShadowSettings shadows;
    ScreenSpaceReflectionSettings reflections;
    BloomSettings bloom;
    ToneMapping toneMapping;
};

// Takes effect from the next frame.
void ApplyRenderSettings(const RenderSettings& settings,
                         DeferredPipeline& deferred, ForwardPipeline& forward,
                         PostProcess& postProcess);

// Settings the file leaves out keep their value from `defaults`; nullopt when
// the file is missing or malformed.
[[nodiscard]] std::optional<RenderSettings> LoadRenderSettings(
    const std::filesystem::path& path, const RenderSettings& defaults = {});

// Writes JSON; false when the file cannot be written.
bool SaveRenderSettings(const RenderSettings& settings,
                        const std::filesystem::path& path);

#endif  // RENDER_SETTINGS_HPP_INCLUDED
