#ifndef SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
#define SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED

#include <glad/gl.h>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>
#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <optional>

#include "Camera.hpp"
#include "GBuffer.hpp"
#include "Shader.hpp"
#include "Sky.hpp"
#include "VertexArray.hpp"

// Screen-space reflections over the deferred G-buffer (see
// docs/screen-space-reflections-plan.md): for every pixel with geometry, a
// world-space march along the reflection ray through the G-buffer's depth,
// with reprojection and binary refinement, taking the light accumulation
// target's own colour at the hit pixel — the surface exactly as it appears
// on screen, sunlit, lamp-lit and emissive included — or the analytic sky
// where the march leaves the screen. The result lands in a half-float
// scratch target the pass owns and folds into the light target with one
// additive blend, so the march never samples a bound draw buffer. The pass
// runs after the last light pass and before DrawSky.

// The pass's knobs; the defaults are the plan's decisions.
struct ScreenSpaceReflectionSettings {
    // Off by default: the application opts in per scene.
    bool enabled{false};
    // The march's budget: up to maxSteps steps, at most maxDistance world
    // units in total.
    int maxSteps{48};
    float maxDistance{10.0F};
    // The roughness band: full reflection weight at or below roughnessStart,
    // none at or above roughnessEnd, faded between (decision 5).
    float roughnessStart{0.45F};
    float roughnessEnd{0.75F};
    // How far in front of a surface the march starts, and the slack the
    // depth compare gives it.
    float thickness{0.1F};
    // Multiplier on the screen-constant step's length.
    float stepScale{1.0F};
};

// The pure maths of the march, kept in step with
// shaders/DSScreenSpaceReflections.fsh by hand; the CPU tests pin them.

// The direction a reflection ray leaves a surface towards its viewer
// `toViewer` (from the surface to the camera) about its `normal`: the view
// ray mirrored. Both directions are normalised here, as the shader's are.
[[nodiscard]] glm::vec3 ReflectionDirection(const glm::vec3& toViewer,
                                            const glm::vec3& normal);

// A world-space point back to its screen uv, through the frame's
// view-projection: nullopt when the point is behind the camera; the caller
// checks the uv is on screen. Keep in step with the shader's screenUv.
[[nodiscard]] std::optional<glm::vec2> ReprojectToScreen(
    const glm::mat4& viewProjection, const glm::vec3& position);

// The world-space size of one pixel at unit distance: the camera's vertical
// field of view spans 2 tan(fov/2) world units at distance one, over the
// viewport's height in pixels. The march's screen-constant step grows from
// it with the point's distance from the camera.
[[nodiscard]] float ScreenPixelFootprint(float fovDegrees,
                                         GLsizei viewportHeight);

// The roughness band's weight: 1 at or below roughnessStart, easing to 0 by
// roughnessEnd. Keep in step with the shader's smoothstep.
[[nodiscard]] float RoughnessWeight(float roughness, float roughnessStart,
                                    float roughnessEnd);

// The distance fade: 1 until the hit reaches fadeStart * maxDistance,
// easing to 0 by fadeEnd * maxDistance.
[[nodiscard]] float DistanceFade(float distance, float maxDistance,
                                 float fadeStart, float fadeEnd);

// The screen-edge fade: 1 in the middle of the screen, easing to 0 by its
// edge, where rays cannot resolve what lies off-frame. `uv` is in [0, 1].
[[nodiscard]] float ScreenEdgeFade(const glm::vec2& uv,
                                   float screenFadeStart);

// The reflection's F0: the glTF dielectric-conductor mix, the twin of
// pbr.glsl's and Pbr.hpp's kDielectricReflectance.
[[nodiscard]] glm::vec3 ReflectionF0(const glm::vec3& baseColor,
                                     float metallic);

// Screen-space reflections over the deferred G-buffer: the march of
// shaders/DSScreenSpaceReflections.fsh into a scratch target it owns, folded
// into the light target with the additive blend of shaders/DSAddToLight.fsh.
class ScreenSpaceReflections {
public:
    // shaders/fullscreen.vsh with DSScreenSpaceReflections.fsh for the march
    // and DSAddToLight.fsh for the fold.
    ScreenSpaceReflections(
        gsl_lite::not_null<std::shared_ptr<Shader>> marchShader,
        gsl_lite::not_null<std::shared_ptr<Shader>> foldShader);
    ~ScreenSpaceReflections();
    ScreenSpaceReflections(const ScreenSpaceReflections&) = delete;
    ScreenSpaceReflections& operator=(const ScreenSpaceReflections&) = delete;
    ScreenSpaceReflections(ScreenSpaceReflections&&) = delete;
    ScreenSpaceReflections& operator=(ScreenSpaceReflections&&) = delete;

    // The sky the march falls back to where it leaves the screen: the same
    // settings PostProcess::SetSky draws with, so the reflection and the sky
    // agree.
    void SetSky(const SkySettings& sky);
    [[nodiscard]] const SkySettings& GetSky() const noexcept {
        return sky_;
    }

    // Marches the reflections of `gBuffer`'s pixels over a width x height
    // frame and folds the result into the light target additively. The
    // G-buffer must hold the frame that was just rendered; runs after the
    // last light pass and before DrawSky. Does nothing while the settings
    // leave the pass disabled.
    void Render(GBuffer& gBuffer, const Camera& camera, GLsizei width,
                GLsizei height,
                const ScreenSpaceReflectionSettings& settings);

private:
    void Resize(GLsizei width, GLsizei height);
    void Release();
    void UploadSkyUniforms(Shader& shader) const;

    gsl_lite::not_null<std::shared_ptr<Shader>> marchShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> foldShader_;
    // The scratch target the march writes into, and the fold's framebuffer,
    // which carries the G-buffer's light texture only while the fold draws.
    GLuint scratchFbo_{};
    GLuint scratchTexture_{};
    GLuint foldFbo_{};
    GLsizei width_{};
    GLsizei height_{};
    SkySettings sky_{};
    VertexArray vertexArray_;
};

#endif  // SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
