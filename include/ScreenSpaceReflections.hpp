#ifndef SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
#define SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED

#include <glad/gl.h>

#include <array>
#include <cstdint>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float2.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_int2.hpp>
#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <optional>

#include "Camera.hpp"
#include "GBuffer.hpp"
#include "Shader.hpp"
#include "Sky.hpp"
#include "VertexArray.hpp"

// Screen-space reflections over the deferred G-buffer (see
// docs/screen-space-reflections-plan.md): a world-space march along the
// reflection ray takes the light target's own colour at the hit pixel, or
// the analytic sky where the march leaves the screen. The result lands in a
// scratch target the pass owns and folds into the light target with one
// additive blend, so the march never samples a bound draw buffer.
struct ScreenSpaceReflectionSettings {
    bool enabled{false};
    int maxSteps{48};
    float maxDistance{10.0F};
    // Full reflection weight at or below roughnessStart, none at or above
    // roughnessEnd, faded between.
    float roughnessStart{0.45F};
    float roughnessEnd{0.75F};
    // The march starts this far in front of a surface, and the depth
    // compare gives it the same slack as a world tolerance.
    float thickness{0.1F};
    // The slack's widen term: the world tolerance grows by this fraction
    // of the point's distance, so it grows where the noise does. Zero,
    // the default, keeps the tolerance constant with distance.
    float slackWidenScale{0.0F};
    float stepScale{1.0F};
    // The hit blur kernel: a coherence filter smearing the lit hit colour
    // by a couple of pixels to hide the march's hit disagreement between
    // neighbouring pixels — not the prefiltered-environment blur the main
    // plan's decision 5 rejected. The radius in pixels is the roughness
    // times hitBlurScale, stretched by the hit's fraction of maxDistance
    // and clamped to hitBlurMaxRadius; roughness zero collapses the
    // kernel to its centre tap, so true mirrors stay sharp.
    float hitBlurScale{8.0F};
    float hitBlurDistanceStretch{1.0F};
    float hitBlurMaxRadius{3.0F};
    // The temporal path: jitter, reprojection, reject and accumulate over
    // the history targets. Off by default so existing single-frame
    // consumers keep their behaviour.
    bool temporalEnabled{false};
    // The jitter's magnitude: the hash's sub-pixel offset in pixels,
    // scaled before it steers the reflection direction through the pixel
    // footprint. One, the default, keeps each component within half a
    // pixel.
    float jitterScale{1.0F};
    // The reject threshold's scale: the history depth must match the
    // surface's distance from the previous camera within this fraction
    // of that distance, so the tolerance grows where the reprojection
    // error does.
    float historyRejectScale{0.05F};
    // The accumulation's blend weight: the fraction of the history a
    // kept pixel keeps, the plan's starting point to tune against
    // Mechapunk's motion. A rejected pixel takes zero and keeps its own
    // colour.
    float historyWeight{0.75F};
};

// The pure maths of the march, kept in step with
// shaders/DSScreenSpaceReflections.fsh by hand.

[[nodiscard]] glm::vec3 ReflectionDirection(const glm::vec3& toViewer,
                                            const glm::vec3& normal);

// nullopt when the point is behind the camera.
[[nodiscard]] std::optional<glm::vec2> ReprojectToScreen(
    const glm::mat4& viewProjection, const glm::vec3& position);

[[nodiscard]] float ScreenPixelFootprint(float fovDegrees,
                                         GLsizei viewportHeight);

// The projection's depth compression dw/dd = f*n/((f-n)*d*d): the factor
// that converts a world length at distance d into window depth. A
// degenerate far <= near projection has no positive factor and gives zero,
// so the window quantities derived through it fall to zero.
[[nodiscard]] float WindowDepthPerWorldUnit(float distance, float nearPlane,
                                            float farPlane);

// The window-depth slack the depth compare allows: the march's world
// tolerance, widened by slackWidenScale, converted through the
// projection's dw/dd = f*n/((f-n)*d*d). A degenerate far <= near
// projection has no positive factor and gives zero slack.
[[nodiscard]] float DepthSlack(float distance, float thickness,
                               float depthBiasScale, float slackWidenScale,
                               float nearPlane, float farPlane);

// The floor of the gap ratio in the depth-aware step cap: a step inside
// the band shrinks by at least this fraction of its length. The shader's
// kMinStepScale is its twin.
inline constexpr float kMinStepScale = 0.25F;

// The depth-aware step cap: inside the band the step shrinks by the gap's
// ratio to it, floored at kMinStepScale and never below a quarter of the
// thickness. A non-positive band, the degenerate projection's, leaves the
// step unscaled.
[[nodiscard]] float DepthAwareStepLength(float stepLength, float thickness,
                                         float gap, float band);

// The hit blur kernel: a fixed normalised cross of five taps, the twin of
// the shader's kHitBlurOffsets and kHitBlurWeights. The offsets are unit
// vectors the blur radius scales into pixels; the weights sum to one, so
// the blurred colour conserves the hit's energy.
inline constexpr std::array<glm::vec2, 5> kHitBlurKernelOffsets = {
    glm::vec2(0.0F, 0.0F),
    glm::vec2(1.0F, 0.0F),
    glm::vec2(-1.0F, 0.0F),
    glm::vec2(0.0F, 1.0F),
    glm::vec2(0.0F, -1.0F),
};
inline constexpr std::array<float, 5> kHitBlurKernelWeights = {
    0.4F, 0.15F, 0.15F, 0.15F, 0.15F,
};

// The hit blur's radius in pixels: the roughness times hitBlurScale,
// stretched by the hit's fraction of the march's budget and clamped to
// hitBlurMaxRadius. Roughness zero gives a zero radius: the kernel
// collapses onto its centre tap and true mirrors stay sharp. The shader's
// hit branch is its twin.
[[nodiscard]] float HitBlurRadius(float roughness, float hitDistance,
                                  float maxDistance, float hitBlurScale,
                                  float hitBlurDistanceStretch,
                                  float hitBlurMaxRadius);

[[nodiscard]] float RoughnessWeight(float roughness, float roughnessStart,
                                    float roughnessEnd);

[[nodiscard]] float DistanceFade(float distance, float maxDistance,
                                 float fadeStart, float fadeEnd);

[[nodiscard]] float ScreenEdgeFade(const glm::vec2& uv,
                                   float screenFadeStart);

[[nodiscard]] glm::vec3 ReflectionF0(const glm::vec3& baseColor,
                                     float metallic);

// The history targets' lifecycle decision: they carry into the next
// frame only when they were valid before, the frame's size matches the
// allocated targets, and neither the disabled-to-enabled edge nor an
// explicit InvalidateHistory() has fired. A resize, the enable edge and
// the explicit call each drop the history; a quiet, same-sized, enabled
// frame keeps it.
[[nodiscard]] bool HistoryIsValid(bool previousHistoryValid, bool sizeMatches,
                                  bool enabledEdge, bool explicitlyInvalidated);

// The jitter: a sub-pixel offset in pixels, hashed from the pixel's
// screen coordinates mixed with the frame counter, so each frame samples
// a slightly different ray at the same pixel and the accumulation
// averages the march's stepping noise. Each component lands within half
// a pixel times jitterScale — the shader applies the offset through the
// pixel footprint to the reflection direction, so the direction moves
// by at most that much angle per frame. The shader's jitterOffset and
// its Hash are the twins.
[[nodiscard]] glm::vec2 JitterOffset(glm::ivec2 screenCoord,
                                     std::uint32_t frameIndex,
                                     float jitterScale);

// The reject predicate: the surface that was visible at the history uv
// lies elsewhere now — disocclusion or motion — when the distance from
// the previous camera to the reflecting position runs past the stored
// view depth by more than the threshold, and the pixel takes its own
// colour. The shader's reject branch is its twin.
[[nodiscard]] bool HistoryDepthConsistent(glm::vec3 previousCameraPosition,
                                          glm::vec3 position,
                                          float storedViewDepth,
                                          float historyRejectScale);

// The accumulation: mix(history, current, 1 - historyWeight), the twin
// of the shader's temporal blend. At weight zero — a rejected pixel —
// the pixel lands on the current frame's colour.
[[nodiscard]] glm::vec3 BlendWithHistory(glm::vec3 history,
                                         glm::vec3 current,
                                         float historyWeight);

class ScreenSpaceReflections {
public:
    // The temporal shaders are optional: the pass folds the scratch onto
    // the light target as before without them, and the temporal stages run
    // only when they are wired and the settings ask for them.
    ScreenSpaceReflections(
        gsl_lite::not_null<std::shared_ptr<Shader>> marchShader,
        gsl_lite::not_null<std::shared_ptr<Shader>> foldShader,
        std::shared_ptr<Shader> temporalBlendShader = nullptr,
        std::shared_ptr<Shader> historyWriteShader = nullptr);
    ~ScreenSpaceReflections();
    ScreenSpaceReflections(const ScreenSpaceReflections&) = delete;
    ScreenSpaceReflections& operator=(const ScreenSpaceReflections&) = delete;
    ScreenSpaceReflections(ScreenSpaceReflections&&) = delete;
    ScreenSpaceReflections& operator=(ScreenSpaceReflections&&) = delete;

    // The sky the march falls back to; the same settings PostProcess draws
    // with, so the reflection and the sky agree.
    void SetSky(const SkySettings& sky);
    [[nodiscard]] const SkySettings& GetSky() const noexcept {
        return sky_;
    }

    // The G-buffer must hold the frame that was just rendered. Runs after
    // the last light pass and before DrawSky; does nothing while disabled.
    void Render(GBuffer& gBuffer, const Camera& camera, GLsizei width,
                GLsizei height,
                const ScreenSpaceReflectionSettings& settings);

    // A camera cut makes the history stale the moment it lands; the call
    // drops it and the next frame rebuilds it. Teleport detection via
    // matrix deltas is fragile — an explicit call is honest.
    void InvalidateHistory();

private:
    void Resize(GLsizei width, GLsizei height);
    void Release();
    void UploadSkyUniforms(Shader& shader) const;
    // The temporal stages: reprojection, reject and accumulate over the
    // history into the blend target, then the history write that copies
    // the blend target into the history textures. Both run between the
    // march and the fold, so the fold's additive discipline is untouched
    // and neither history texture is ever bound as a draw buffer while it
    // is sampled.
    void RenderTemporalBlend(GLuint sourceTexture, GLuint positionTexture,
                             GLsizei width, GLsizei height,
                             const Camera& camera,
                             const ScreenSpaceReflectionSettings& settings);
    void WriteHistory(GLsizei width, GLsizei height);

    gsl_lite::not_null<std::shared_ptr<Shader>> marchShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> foldShader_;
    std::shared_ptr<Shader> temporalBlendShader_;
    std::shared_ptr<Shader> historyWriteShader_;
    GLuint scratchFbo_{};
    GLuint scratchTexture_{};
    // The blend target: the temporal stage's output, folded onto the light
    // target in place of the scratch, and the history write's only source.
    GLuint blendTexture_{};
    GLuint foldFbo_{};
    // The history targets: texture-only, never bound as a draw buffer.
    GLuint historyRadianceTexture_{};
    GLuint historyDepthTexture_{};
    // The history write's framebuffer: the two history textures as its
    // colour attachments, fed only from the blend target.
    GLuint historyFbo_{};
    GLsizei width_{};
    GLsizei height_{};
    // The history lifecycle: the targets hold a usable frame, an
    // InvalidateHistory() awaits the next Render, and the enabled state
    // of the last frame the pass saw.
    bool historyValid_{false};
    bool historyInvalidated_{false};
    bool enabledLastFrame_{false};
    // The frame state the temporal path reprojects through: the camera's
    // position and view-projection, captured per rendered frame so the
    // next frame's reprojection and reject see where the camera was, and
    // the counter the jitter hash mixes in.
    glm::vec3 previousCameraPosition_{};
    glm::mat4 previousViewProjection_{};
    std::uint32_t frameIndex_{0};
    SkySettings sky_{};
    VertexArray vertexArray_;
};

#endif  // SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
