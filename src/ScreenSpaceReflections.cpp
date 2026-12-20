#include "ScreenSpaceReflections.hpp"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <utility>

#include "Pbr.hpp"

namespace {
// The twin of GLSL's smoothstep; a collapsed band steps cleanly.
float SmoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0)
        return x < edge0 ? 0.0F : 1.0F;
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
}

// The 32-bit final mix the jitter hashes with: the twin of GLSL's Hash,
// the same one particle_update.vsh seeds its randomness with.
std::uint32_t JitterHash(std::uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
}  // namespace

glm::vec3 ReflectionDirection(const glm::vec3& toViewer,
                              const glm::vec3& normal) {
    return glm::reflect(-glm::normalize(toViewer), glm::normalize(normal));
}

std::optional<glm::vec2> ReprojectToScreen(const glm::mat4& viewProjection,
                                           const glm::vec3& position) {
    const glm::vec4 clip = viewProjection * glm::vec4(position, 1.0F);
    if (clip.w <= 1e-6F)
        return std::nullopt;
    return glm::vec2(0.5F * clip.x / clip.w + 0.5F,
                     0.5F * clip.y / clip.w + 0.5F);
}

float ScreenPixelFootprint(float fovDegrees, GLsizei viewportHeight) {
    return 2.0F * std::tan(glm::radians(fovDegrees) * 0.5F) /
           std::max(viewportHeight, 1);
}

float WindowDepthPerWorldUnit(float distance, float nearPlane,
                              float farPlane) {
    // Window depth compresses as dw/dd = f*n/((f-n)*d*d); a degenerate
    // projection (far <= near) has no positive factor and gives zero.
    const float depthSpan = farPlane - nearPlane;
    if (depthSpan <= 0.0F)
        return 0.0F;
    return nearPlane * farPlane /
           (depthSpan * std::max(distance * distance, 1e-6F));
}

float DepthSlack(float distance, float thickness, float depthBiasScale,
                 float slackWidenScale, float nearPlane, float farPlane) {
    // The world tolerance, constant or widened with distance, converted
    // into window depth; a degenerate projection gives zero slack and the
    // compare runs strict.
    const float worldTolerance =
        thickness * depthBiasScale * (1.0F + distance * slackWidenScale);
    return worldTolerance *
           WindowDepthPerWorldUnit(distance, nearPlane, farPlane);
}

float DepthAwareStepLength(float stepLength, float thickness, float gap,
                           float band) {
    // Inside the band the step shrinks by the gap's ratio, floored at
    // kMinStepScale; the quarter thickness still stands below it. A
    // non-positive band leaves the step unscaled.
    const float ratio =
        band > 0.0F ? std::clamp(gap / band, kMinStepScale, 1.0F) : 1.0F;
    return std::max(stepLength * ratio, thickness * 0.25F);
}

float HitBlurRadius(float roughness, float hitDistance, float maxDistance,
                    float hitBlurScale, float hitBlurDistanceStretch,
                    float hitBlurMaxRadius) {
    // The roughness scaled, stretched by the hit's fraction of the march's
    // budget and clamped to the maximum: roughness zero gives a zero
    // radius and the kernel collapses onto its centre tap.
    const float radius =
        roughness * hitBlurScale * (1.0F + hitDistance / maxDistance *
                                        hitBlurDistanceStretch);
    return std::clamp(radius, 0.0F, hitBlurMaxRadius);
}

float RoughnessWeight(float roughness, float roughnessStart,
                      float roughnessEnd) {
    return 1.0F - SmoothStep(roughnessStart, roughnessEnd, roughness);
}

float DistanceFade(float distance, float maxDistance, float fadeStart,
                   float fadeEnd) {
    return 1.0F -
           SmoothStep(fadeStart * maxDistance, fadeEnd * maxDistance, distance);
}

float ScreenEdgeFade(const glm::vec2& uv, float screenFadeStart) {
    const float edge =
        2.0F * std::max(std::abs(uv.x - 0.5F), std::abs(uv.y - 0.5F));
    return 1.0F - SmoothStep(screenFadeStart, 1.0F, edge);
}

glm::vec3 ReflectionF0(const glm::vec3& baseColor, float metallic) {
    return glm::mix(glm::vec3(kDielectricReflectance), baseColor, metallic);
}

bool HistoryIsValid(bool previousHistoryValid, bool sizeMatches,
                    bool enabledEdge, bool explicitlyInvalidated) {
    // The history carries into the next frame only when all four stand
    // together: a valid history, a size matching the allocated targets,
    // and neither the disabled-to-enabled edge nor an explicit
    // invalidation on this frame.
    return previousHistoryValid && sizeMatches && !enabledEdge &&
           !explicitlyInvalidated;
}

glm::vec2 JitterOffset(glm::ivec2 screenCoord, std::uint32_t frameIndex,
                       float jitterScale) {
    // The pixel's coordinates hash mixed with the frame counter, nested
    // so the counter decorrelates the coordinates: each frame lands on a
    // different sub-pixel offset, and the hash's two halves feed the two
    // axes. Each component lands within half a pixel times the scale, so
    // the reflected direction moves by at most that much angle.
    const std::uint32_t hash = JitterHash(
        static_cast<std::uint32_t>(screenCoord.x) ^
        JitterHash(static_cast<std::uint32_t>(screenCoord.y) ^ frameIndex));
    const float u = static_cast<float>(hash & 0xFFFFU) / 65535.0F;
    const float v = static_cast<float>(hash >> 16) / 65535.0F;
    return jitterScale * glm::vec2{u - 0.5F, v - 0.5F};
}

bool HistoryDepthConsistent(glm::vec3 previousCameraPosition,
                            glm::vec3 position, float storedViewDepth,
                            float historyRejectScale) {
    // The surface's distance from the previous camera is the view depth
    // the history stored for it; the compare runs against that, and the
    // threshold grows with the distance so the tolerance tracks the
    // reprojection error.
    const float distance = glm::length(previousCameraPosition - position);
    return std::abs(distance - storedViewDepth) <=
           historyRejectScale * distance;
}

glm::vec3 BlendWithHistory(glm::vec3 history, glm::vec3 current,
                           float historyWeight) {
    // The mix's twin: the history keeps its weight, the current frame
    // takes the rest; at weight zero — a rejected pixel — the pixel
    // lands on the current frame's colour.
    return glm::mix(history, current, 1.0F - historyWeight);
}

ScreenSpaceReflections::ScreenSpaceReflections(
    gsl_lite::not_null<std::shared_ptr<Shader>> marchShader,
    gsl_lite::not_null<std::shared_ptr<Shader>> foldShader,
    std::shared_ptr<Shader> temporalBlendShader,
    std::shared_ptr<Shader> historyWriteShader)
    : marchShader_(std::move(marchShader)),
      foldShader_(std::move(foldShader)),
      temporalBlendShader_(std::move(temporalBlendShader)),
      historyWriteShader_(std::move(historyWriteShader)) {
    glCreateFramebuffers(1, &scratchFbo_);
    glCreateFramebuffers(1, &foldFbo_);
    glCreateFramebuffers(1, &historyFbo_);
}

ScreenSpaceReflections::~ScreenSpaceReflections() {
    Release();
    glDeleteFramebuffers(1, &scratchFbo_);
    glDeleteFramebuffers(1, &foldFbo_);
    glDeleteFramebuffers(1, &historyFbo_);
}

void ScreenSpaceReflections::SetSky(const SkySettings& sky) {
    sky_ = sky;
}

void ScreenSpaceReflections::Release() {
    if (scratchTexture_ == 0)
        return;
    glNamedFramebufferTexture(scratchFbo_, GL_COLOR_ATTACHMENT0, 0, 0);
    glDeleteTextures(1, &scratchTexture_);
    scratchTexture_ = 0;
    // The history write's attachments go with the textures they hold; the
    // framebuffer itself outlives the resize and is reattached below.
    glNamedFramebufferTexture(historyFbo_, GL_COLOR_ATTACHMENT0, 0, 0);
    glNamedFramebufferTexture(historyFbo_, GL_COLOR_ATTACHMENT1, 0, 0);
    glDeleteTextures(1, &historyRadianceTexture_);
    historyRadianceTexture_ = 0;
    glDeleteTextures(1, &historyDepthTexture_);
    historyDepthTexture_ = 0;
    glDeleteTextures(1, &blendTexture_);
    blendTexture_ = 0;
}

void ScreenSpaceReflections::Resize(GLsizei width, GLsizei height) {
    Release();
    width_ = width;
    height_ = height;
    const auto sampling = [](GLuint texture, GLint filter) {
        glTextureParameteri(texture, GL_TEXTURE_MIN_FILTER, filter);
        glTextureParameteri(texture, GL_TEXTURE_MAG_FILTER, filter);
        glTextureParameteri(texture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(texture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };
    glCreateTextures(GL_TEXTURE_2D, 1, &scratchTexture_);
    glTextureStorage2D(scratchTexture_, 1, GL_RGBA16F, width, height);
    sampling(scratchTexture_, GL_LINEAR);
    glNamedFramebufferTexture(scratchFbo_, GL_COLOR_ATTACHMENT0,
                              scratchTexture_, 0);
    glNamedFramebufferDrawBuffer(scratchFbo_, GL_COLOR_ATTACHMENT0);
    // The history targets are texture-only, read only through
    // reprojection — the scratch/fold discipline of decision 3 never
    // binds them as a draw buffer. The radiance history blends colours
    // bilinearly; the depth history stores view-space metres and compares
    // per texel, so it samples nearest.
    glCreateTextures(GL_TEXTURE_2D, 1, &historyRadianceTexture_);
    glTextureStorage2D(historyRadianceTexture_, 1, GL_RGBA16F, width, height);
    sampling(historyRadianceTexture_, GL_LINEAR);
    glCreateTextures(GL_TEXTURE_2D, 1, &historyDepthTexture_);
    glTextureStorage2D(historyDepthTexture_, 1, GL_R32F, width, height);
    sampling(historyDepthTexture_, GL_NEAREST);
    // The history write's attachments: the radiance history takes the
    // blend target's colour, the depth history its alpha.
    glNamedFramebufferTexture(historyFbo_, GL_COLOR_ATTACHMENT0,
                              historyRadianceTexture_, 0);
    glNamedFramebufferTexture(historyFbo_, GL_COLOR_ATTACHMENT1,
                              historyDepthTexture_, 0);
    const GLenum historyDrawBuffers[2] = {GL_COLOR_ATTACHMENT0,
                                          GL_COLOR_ATTACHMENT1};
    glNamedFramebufferDrawBuffers(historyFbo_, 2, historyDrawBuffers);
    // The blend target: sampled texel-for-texel by the history write, so
    // it filters nearest; the radiance history it feeds is the one that
    // samples bilinearly at the reprojected uv.
    glCreateTextures(GL_TEXTURE_2D, 1, &blendTexture_);
    glTextureStorage2D(blendTexture_, 1, GL_RGBA16F, width, height);
    sampling(blendTexture_, GL_NEAREST);
}

void ScreenSpaceReflections::UploadSkyUniforms(Shader& shader) const {
    const auto location = [&shader](const char* name) {
        return shader.GetUniformLocation(name);
    };
    const auto vector = [&location](const char* name, const glm::vec3& value) {
        glUniform3fv(location(name), 1, glm::value_ptr(value));
    };
    const auto number = [&location](const char* name, float value) {
        glUniform1f(location(name), value);
    };
    const auto cosRadius = [](float degrees) {
        return glm::cos(glm::radians(degrees));
    };
    // The same uniforms PostProcess::DrawSky uploads of the radiance chunk.
    glUniform1i(location("model"),
                sky_.model == SkyModel::Atmosphere ? 1 : 0);
    vector("zenithColor", sky_.zenith);
    vector("horizonColor", sky_.horizon);
    vector("groundColor", sky_.ground);
    vector("glowColor", sky_.glowColor);
    number("glowExponent", sky_.glowExponent);
    vector("sunDirection", sky_.sun.direction);
    vector("sunColor", sky_.sun.color * sky_.sun.illuminance.Get());
    number("sunCosRadius", cosRadius(sky_.sun.radiusDegrees));
    vector("moonDirection", sky_.moon.direction);
    vector("moonColor", sky_.moon.color * sky_.moon.illuminance.Get());
    number("moonCosRadius", cosRadius(sky_.moon.radiusDegrees));
    const SkyAtmosphere& air = sky_.atmosphere;
    number("planetRadius", air.planetRadiusKm);
    number("atmosphereRadius", air.planetRadiusKm + air.thicknessKm);
    number("viewerAltitude", air.viewerAltitudeKm);
    vector("rayleighScattering", air.rayleighScattering);
    number("rayleighScaleHeight", air.rayleighScaleHeightKm);
    number("mieScattering", air.mieScattering);
    number("mieExtinction", air.mieExtinction);
    number("mieScaleHeight", air.mieScaleHeightKm);
    number("mieAnisotropy", air.mieAnisotropy);
    vector("ozoneAbsorption", air.ozoneAbsorption);
    number("ozoneAltitude", air.ozoneAltitudeKm);
    number("ozoneHalfWidth", air.ozoneHalfWidthKm);
    vector("horizonGlow", sky_.horizonGlow);
    number("horizonGlowHeight", sky_.horizonGlowHeight);
    number("skyStrength", sky_.enabled ? 1.0F : 0.0F);
}

void ScreenSpaceReflections::Render(GBuffer& gBuffer,
                                    const Camera& camera, GLsizei width,
                                    GLsizei height,
                                    const ScreenSpaceReflectionSettings& settings) {
    if (width <= 0 || height <= 0)
        return;
    // The pass must see the disabled frames to know when it re-enables:
    // the pipeline calls Render every frame it is wired. A disabled
    // frame only updates the tracker — the history decision belongs to
    // the frames that can use it.
    const bool enabledEdge = !enabledLastFrame_ && settings.enabled;
    enabledLastFrame_ = settings.enabled;
    if (!settings.enabled)
        return;
    const bool sizeMatches = width == width_ && height == height_;
    historyValid_ = HistoryIsValid(historyValid_, sizeMatches, enabledEdge,
                                   historyInvalidated_);
    historyInvalidated_ = false;
    if (!sizeMatches)
        Resize(width, height);

    // The temporal path runs only when it is asked for and wired: the
    // march jitters its ray, the blend target accumulates over the
    // history, and the history write refreshes it. Without both temporal
    // shaders the pass folds the single-frame scratch as it always has.
    const bool temporal = settings.temporalEnabled &&
                          temporalBlendShader_ != nullptr &&
                          historyWriteShader_ != nullptr;

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    vertexArray_.Bind();

    glBindFramebuffer(GL_FRAMEBUFFER, scratchFbo_);
    glViewport(0, 0, width, height);
    // The march discards pixels it has nothing to reflect, so the scratch
    // must start empty or the fold adds stale texels onto the light target.
    const GLfloat black[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    glClearBufferfv(GL_COLOR, 0, black);
    marchShader_->Use();
    glBindTextureUnit(
        4, gBuffer.GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_POSITION));
    glBindTextureUnit(
        5, gBuffer.GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_BASECOLOR));
    glBindTextureUnit(
        6, gBuffer.GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_NORMAL));
    glBindTextureUnit(7,
                      gBuffer.GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_METALLIC_ROUGHNESS));
    glBindTextureUnit(8, gBuffer.GetDepthTexture());
    glBindTextureUnit(9, gBuffer.GetLightTexture());
    const auto location = [this](const char* name) {
        return marchShader_->GetUniformLocation(name);
    };
    glUniform1i(location("gSampler4"), 4);
    glUniform1i(location("gSampler5"), 5);
    glUniform1i(location("gSampler6"), 6);
    glUniform1i(location("gSampler7"), 7);
    glUniform1i(location("gDepthSampler"), 8);
    glUniform1i(location("gLightSampler"), 9);

    const glm::mat4 viewProjection = camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(location("gViewProjection"), 1, GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform3fv(location("cameraPosition"), 1,
                 glm::value_ptr(camera.GetPos()));
    glUniform1f(location("nearPlane"), camera.GetZNear());
    glUniform1f(location("farPlane"), camera.GetZFar());
    glUniform2f(location("targetSize"), static_cast<float>(width),
                static_cast<float>(height));
    glUniform1f(location("pixelFootprint"),
                ScreenPixelFootprint(camera.GetFov(), height));
    // The jitter's camera basis: the view matrix's rows are the world-space
    // right and up axes the sub-pixel offset steers the ray with.
    const glm::mat4 view = camera.GetViewMatrix();
    glUniform1i(location("jitterEnabled"), temporal ? 1 : 0);
    glUniform1ui(location("frameIndex"), frameIndex_);
    glUniform1f(location("jitterScale"), settings.jitterScale);
    glUniform3fv(location("cameraRight"), 1,
                 glm::value_ptr(
                     glm::vec3(view[0][0], view[1][0], view[2][0])));
    glUniform3fv(location("cameraUp"), 1,
                 glm::value_ptr(glm::vec3(view[0][1], view[1][1],
                                          view[2][1])));
    glUniform1i(location("maxSteps"), settings.maxSteps);
    glUniform1f(location("maxDistance"), settings.maxDistance);
    glUniform1f(location("stepScale"), settings.stepScale);
    glUniform1f(location("thickness"), settings.thickness);
    glUniform1f(location("slackWidenScale"), settings.slackWidenScale);
    glUniform1f(location("roughnessStart"), settings.roughnessStart);
    glUniform1f(location("roughnessEnd"), settings.roughnessEnd);
    glUniform1f(location("hitBlurScale"), settings.hitBlurScale);
    glUniform1f(location("hitBlurDistanceStretch"),
                settings.hitBlurDistanceStretch);
    glUniform1f(location("hitBlurMaxRadius"), settings.hitBlurMaxRadius);
    glUniform1f(location("exposureScale"),
                std::pow(2.0F, -camera.GetExposure().ev100));
    UploadSkyUniforms(*marchShader_);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // The temporal stages run between the march and the fold, in this
    // order: the blend reprojects, rejects and accumulates the scratch
    // over the history into the blend target; the history write then
    // copies the blend target into the history textures. The history is
    // written after it has been sampled, and neither history texture is
    // bound as a draw buffer while the blend samples it — the
    // scratch/fold discipline of decision 3 stands for the march itself.
    GLuint foldSource = scratchTexture_;
    if (temporal) {
        RenderTemporalBlend(
            scratchTexture_,
            gBuffer.GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_POSITION),
            width, height, camera, settings);
        WriteHistory(width, height);
        // The write is what makes the history valid: the predicate above
        // carries it across quiet frames, a resize, the enable edge and
        // an explicit invalidation drops it, and only this frame's write
        // seeds it — the targets now hold the frame the next blend
        // reprojects against.
        historyValid_ = true;
        foldSource = blendTexture_;
    }

    // The fold adds the source onto the light target, then detaches it so
    // the pass never holds the G-buffer's texture between frames.
    glBindFramebuffer(GL_FRAMEBUFFER, foldFbo_);
    glNamedFramebufferTexture(foldFbo_, GL_COLOR_ATTACHMENT0,
                              gBuffer.GetLightTexture(), 0);
    glNamedFramebufferDrawBuffer(foldFbo_, GL_COLOR_ATTACHMENT0);
    glViewport(0, 0, width, height);
    foldShader_->Use();
    glBindTextureUnit(0, foldSource);
    glUniform1i(foldShader_->GetUniformLocation("source"), 0);
    glUniform2f(foldShader_->GetUniformLocation("targetSize"),
                static_cast<float>(width), static_cast<float>(height));
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glNamedFramebufferTexture(foldFbo_, GL_COLOR_ATTACHMENT0, 0, 0);

    // The frame state for the next frame's reprojection: this frame's
    // camera position and view-projection — the very ones the march was
    // uploaded with — become the previous, and the counter advances so
    // the jitter lands somewhere new. The disabled frames above never
    // reach here, so they leave the state untouched.
    previousCameraPosition_ = camera.GetPos();
    previousViewProjection_ = viewProjection;
    ++frameIndex_;
}

void ScreenSpaceReflections::RenderTemporalBlend(GLuint sourceTexture,
                                                 GLuint positionTexture,
                                                 GLsizei width,
                                                 GLsizei height,
                                                 const Camera& camera,
                                                 const ScreenSpaceReflectionSettings& settings) {
    // The blend stage draws into the blend target through the fold's
    // framebuffer with its attachment swapped: the sources — the scratch,
    // the history and the G-buffer's position — are none of them the bound
    // draw buffer, so the scratch/fold discipline holds.
    glBindFramebuffer(GL_FRAMEBUFFER, foldFbo_);
    glNamedFramebufferTexture(foldFbo_, GL_COLOR_ATTACHMENT0, blendTexture_,
                              0);
    glNamedFramebufferDrawBuffer(foldFbo_, GL_COLOR_ATTACHMENT0);
    glViewport(0, 0, width, height);
    temporalBlendShader_->Use();
    glBindTextureUnit(0, sourceTexture);
    glBindTextureUnit(1, historyRadianceTexture_);
    glBindTextureUnit(2, historyDepthTexture_);
    glBindTextureUnit(3, positionTexture);
    const auto location = [this](const char* name) {
        return temporalBlendShader_->GetUniformLocation(name);
    };
    glUniform1i(location("source"), 0);
    glUniform1i(location("historyRadiance"), 1);
    glUniform1i(location("historyDepth"), 2);
    glUniform1i(location("gPosition"), 3);
    glUniformMatrix4fv(location("prevViewProjection"), 1, GL_FALSE,
                       glm::value_ptr(previousViewProjection_));
    glUniform3fv(location("cameraPosition"), 1,
                 glm::value_ptr(camera.GetPos()));
    // The reject runs against the surface from the previous camera — the
    // camera the history was written from — the twin of
    // HistoryDepthConsistent's first term.
    glUniform3fv(location("previousCameraPosition"), 1,
                 glm::value_ptr(previousCameraPosition_));
    glUniform1f(location("historyValid"), historyValid_ ? 1.0F : 0.0F);
    // The reject threshold and the accumulation's weight, straight from
    // the settings — the parameters HistoryDepthConsistent and
    // BlendWithHistory run on.
    glUniform1f(location("historyRejectScale"), settings.historyRejectScale);
    glUniform1f(location("historyWeight"), settings.historyWeight);
    glUniform2f(location("targetSize"), static_cast<float>(width),
                static_cast<float>(height));
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void ScreenSpaceReflections::WriteHistory(GLsizei width, GLsizei height) {
    // The history write copies the blend target into the two history
    // textures in one pass: the blend target is the only source, so the
    // history textures are written, never sampled-while-bound. The
    // framebuffer keeps holding them between frames — they are the
    // pass's own, unlike the G-buffer's light target the fold detaches.
    glBindFramebuffer(GL_FRAMEBUFFER, historyFbo_);
    glViewport(0, 0, width, height);
    historyWriteShader_->Use();
    glBindTextureUnit(0, blendTexture_);
    const auto location = [this](const char* name) {
        return historyWriteShader_->GetUniformLocation(name);
    };
    glUniform1i(location("source"), 0);
    glUniform2f(location("targetSize"), static_cast<float>(width),
                static_cast<float>(height));
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void ScreenSpaceReflections::InvalidateHistory() {
    historyInvalidated_ = true;
}
