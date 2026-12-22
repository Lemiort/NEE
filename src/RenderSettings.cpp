#include "RenderSettings.hpp"

#include <glaze/glaze.hpp>
#include <string>

#include "DeferredPipeline.hpp"
#include "ForwardPipeline.hpp"
#include "spdlog/spdlog.h"

template <>
struct glz::meta<ToneMapOperator> {
    using enum ToneMapOperator;
    static constexpr auto value =
        enumerate("None", None, "Reinhard", Reinhard, "Aces", Aces);
};

void ApplyRenderSettings(const RenderSettings& settings,
                         DeferredPipeline& deferred, ForwardPipeline& forward,
                         PostProcess& postProcess) {
    deferred.SetShadows(settings.shadows);
    forward.SetShadows(settings.shadows);
    deferred.SetScreenSpaceReflections(settings.reflections);
    postProcess.SetBloom(settings.bloom);
    postProcess.SetToneMapping(settings.toneMapping);
}

std::optional<RenderSettings> LoadRenderSettings(
    const std::filesystem::path& path, const RenderSettings& defaults) {
    if (!std::filesystem::exists(path)) {
        return std::nullopt;
    }
    RenderSettings settings = defaults;
    std::string buffer;
    // Unknown keys: a file from another version still loads.
    const auto error =
        glz::read_file_json<glz::opts{.error_on_unknown_keys = false}>(
            settings, path.string(), buffer);
    if (error) {
        spdlog::warn("Cannot read render settings '{}': {}", path.string(),
                     glz::format_error(error, buffer));
        return std::nullopt;
    }
    return settings;
}

bool SaveRenderSettings(const RenderSettings& settings,
                        const std::filesystem::path& path) {
    const auto error = glz::write_file_json<glz::opts{.prettify = true}>(
        settings, path.string(), std::string{});
    if (error) {
        spdlog::warn("Cannot write render settings '{}': {}", path.string(),
                     glz::format_error(error));
        return false;
    }
    return true;
}
