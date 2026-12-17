#include "PostProcess.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <utility>

PostProcess::PostProcess(PostProcessResources resources)
    : toneMapShader_(std::move(resources.toneMapShader)),
      skyShader_(std::move(resources.skyShader)),
      bloomPass_(std::move(resources.bloomDownsampleShader),
                 std::move(resources.bloomUpsampleShader)) {}

void PostProcess::SetSky(const SkySettings& sky) {
    sky_ = sky;
    UpdateAmbient();
}

void PostProcess::SetAmbientLuminance(const glm::vec3& luminance) {
    ambientLuminance_ = luminance;
    UpdateAmbient();
}

void PostProcess::UpdateAmbient() {
    ambient_ = sky_.enabled ? SkyIrradianceOf(sky_)
                            : UniformIrradiance(ambientLuminance_);
}

void PostProcess::DrawSky(const Camera& camera) {
    if (!sky_.enabled) return;
    // Drawn on the far plane after the lights: the depth test leaves it only
    // where the geometry pass drew nothing, and it replaces what the lights
    // added there.
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    skyShader_->Use();
    const auto location = [this](const char* name) {
        return skyShader_->GetUniformLocation(name);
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
    const glm::mat4 inverse = glm::inverse(camera.GetViewProjectionMatrix());
    glUniformMatrix4fv(location("inverseViewProjection"), 1, GL_FALSE,
                       glm::value_ptr(inverse));
    vector("cameraPosition", camera.GetPos());
    glUniform2f(location("viewportSize"), static_cast<float>(camera.GetWidth()),
                static_cast<float>(camera.GetHeight()));
    number("pixelAngle",
           glm::radians(camera.GetFov()) /
               static_cast<float>(std::max(camera.GetHeight(), 1)));
    glUniform1i(location("model"), sky_.model == SkyModel::Atmosphere ? 1 : 0);
    vector("zenithColor", sky_.zenith);
    vector("horizonColor", sky_.horizon);
    vector("groundColor", sky_.ground);
    vector("glowColor", sky_.glowColor);
    number("glowExponent", sky_.glowExponent);
    vector("sunDirection", sky_.sun.direction);
    // The bodies' light reaches the shader pre-multiplied by their
    // illuminance: tint times lux. Zero illuminance gives black, which the
    // shader reads as the body left out.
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
    number("stars", sky_.stars);
    vector("horizonGlow", sky_.horizonGlow);
    number("horizonGlowHeight", sky_.horizonGlowHeight);
    vector("cloudColor", sky_.cloudColor);
    number("cloudCover", sky_.cloudCover);
    // The sky's HDR light is pre-exposed by the camera, like the light and
    // emissive shaders' are, so it stays inside the half-float target.
    number("exposureScale", std::pow(2.0F, -camera.GetExposure().ev100));
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
}

void PostProcess::Present(GLuint lightTexture, const Camera& camera) {
    const bool bloom = bloom_.strength > 0.0F;
    const GLuint bloomTexture =
        bloom ? bloomPass_.Render(lightTexture, camera.GetWidth(),
                                  camera.GetHeight(), bloom_)
              : 0;
    // Tone-map the light into the window's framebuffer, pixel for pixel.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, camera.GetWidth(), camera.GetHeight());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    toneMapShader_->Use();
    glBindTextureUnit(0, lightTexture);
    glUniform1i(toneMapShader_->GetUniformLocation("hdrSampler"), 0);
    glBindTextureUnit(1, bloomTexture);
    glUniform1i(toneMapShader_->GetUniformLocation("bloomSampler"), 1);
    glUniform1f(toneMapShader_->GetUniformLocation("bloomStrength"),
                bloomTexture != 0 ? bloom_.strength : 0.0F);
    glUniform1f(toneMapShader_->GetUniformLocation("exposure"),
                toneMapping_.exposure);
    glUniform1i(toneMapShader_->GetUniformLocation("toneMapOperator"),
                static_cast<GLint>(toneMapping_.op));
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_CULL_FACE);
}