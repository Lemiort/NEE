#ifndef SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
#define SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED

#include <glad/gl.h>

#include <array>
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

class ScreenSpaceReflections {
public:
    ScreenSpaceReflections(
        gsl_lite::not_null<std::shared_ptr<Shader>> marchShader,
        gsl_lite::not_null<std::shared_ptr<Shader>> foldShader);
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

    gsl_lite::not_null<std::shared_ptr<Shader>> marchShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> foldShader_;
    GLuint scratchFbo_{};
    GLuint scratchTexture_{};
    GLuint foldFbo_{};
    // The history targets: texture-only, never bound as a draw buffer.
    GLuint historyRadianceTexture_{};
    GLuint historyDepthTexture_{};
    GLsizei width_{};
    GLsizei height_{};
    // The history lifecycle: the targets hold a usable frame, an
    // InvalidateHistory() awaits the next Render, and the enabled state
    // of the last frame the pass saw.
    bool historyValid_{false};
    bool historyInvalidated_{false};
    bool enabledLastFrame_{false};
    SkySettings sky_{};
    VertexArray vertexArray_;
};

#endif  // SCREEN_SPACE_REFLECTIONS_HPP_INCLUDED
