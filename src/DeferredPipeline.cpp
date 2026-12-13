#include "DeferredPipeline.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "ForwardPipeline.hpp"
#include "Light.hpp"
#include "Mesh.hpp"
#include "RenderQueue.hpp"

namespace {
// A light with zero color adds nothing to the light accumulation buffer, so
// its stencil and light passes can be skipped without changing the image.
bool EmitsLight(const Light& light) {
    return light.GetColor() != glm::vec3(0.0F);
}

void SetLightColor(GLint location, const glm::vec3& color) {
    const glm::mat4 matrix = glm::scale(glm::mat4(1.0F), color);
    glUniformMatrix4fv(location, 1, GL_FALSE, glm::value_ptr(matrix));
}

Transform PointLightVolumeTransform(const PointLight& light) {
    return {.position = light.GetPosition(),
            .rotationDegrees = glm::vec3(0.0F),
            .scale = glm::vec3(light.GetRadius())};
}

std::optional<Transform> SpotLightVolumeTransform(const SpotLight& light) {
    const glm::vec3 position = light.GetPosition();
    const glm::vec3 direction = light.GetDirection();
    const float distance = glm::length(direction);
    if (distance <= 1e-6F) {
        return std::nullopt;
    }

    const glm::vec3 unit = direction / distance;
    const float x = glm::degrees(glm::asin(glm::clamp(unit.z, -1.0F, 1.0F)));
    const float z = glm::abs(unit.z) >= 1.0F - 1e-6F
                        ? 0.0F
                        : glm::degrees(glm::atan(-unit.x, unit.y));
    const float radius = distance * glm::tan(glm::radians(light.GetCutoff()));
    return Transform{.position = position,
                     .rotationDegrees = glm::vec3(x, 0.0F, z),
                     .scale = glm::vec3(radius, distance, radius)};
}

// The shader `material` asks the geometry pass to draw it with; null keeps
// the pass's own.
Shader* GeometryPassShaderOf(const Material* material) {
    return material != nullptr ? material->GetGeometryPassShader().get()
                               : nullptr;
}
}  // namespace

DeferredPipeline::DeferredPipeline(DeferredPipelineResources resources)
    : gBuffer_(std::move(resources.gBuffer)),
      geometryShader_(std::move(resources.geometryShader)),
      stencilShader_(std::move(resources.stencilShader)),
      pointLightShader_(std::move(resources.pointLightShader)),
      spotLightShader_(std::move(resources.spotLightShader)),
      directionalLightShader_(std::move(resources.directionalLightShader)),
      toneMapShader_(std::move(resources.toneMapShader)),
      skyShader_(std::move(resources.skyShader)),
      bloomPass_(std::move(resources.bloomDownsampleShader),
                 std::move(resources.bloomUpsampleShader)),
      geometryBindings_(MeshShaderBindings::FromShader(*geometryShader_)),
      stencilBindings_(MeshShaderBindings::FromShader(*stencilShader_)),
      pointLightBindings_(MeshShaderBindings::FromShader(*pointLightShader_)),
      spotLightBindings_(MeshShaderBindings::FromShader(*spotLightShader_)),
      stencilMaterial_(std::move(resources.stencilMaterial)),
      pointLightMaterial_(std::move(resources.pointLightMaterial)),
      spotLightMaterial_(std::move(resources.spotLightMaterial)),
      directionalLightMaterial_(std::move(resources.directionalLightMaterial)),
      pointLightVolume_(gsl_lite::not_null{pointLightMaterial_},
                        "models/normal_geosphere.obj"),
      spotLightVolume_(gsl_lite::not_null{spotLightMaterial_},
                       "models/cone.obj") {}

void DeferredPipeline::Render(const SceneView& scene,
                              ForwardPipeline& transparentPipeline) {
    gBuffer_->StartFrame();
    GeometryPass(scene);
    gBuffer_->CopyEmissiveToLight();
    // The light materials only record texture names here; each draw binds
    // them, so one update per frame covers every light of a type.
    BindGBufferTextures(*pointLightMaterial_);
    BindGBufferTextures(*spotLightMaterial_);
    BindGBufferTextures(*directionalLightMaterial_);
    glEnable(GL_STENCIL_TEST);
    for (const PointLight& light : scene.pointLights) {
        if (!EmitsLight(light)) {
            continue;
        }
        const Transform volume = PointLightVolumeTransform(light);
        StencilPass(pointLightVolume_, volume, scene.camera);
        PointLightPass(light, volume, scene.camera);
    }
    for (const SpotLight& light : scene.spotLights) {
        if (!EmitsLight(light)) {
            continue;
        }
        // A spot light without a direction has no cone to light.
        const std::optional<Transform> volume = SpotLightVolumeTransform(light);
        if (!volume) {
            continue;
        }
        StencilPass(spotLightVolume_, *volume, scene.camera);
        SpotLightPass(light, *volume, scene.camera);
    }
    glDisable(GL_STENCIL_TEST);
    for (const DirectionalLight& light : scene.directionalLights) {
        if (EmitsLight(light)) {
            DirectionalLightPass(light, scene.camera);
        }
    }
    gBuffer_->BindForLightPass();
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    if (sky_.enabled) {
        SkyPass(scene.camera);
    }
    if (scene.skybox != nullptr) {
        scene.skybox->Draw(scene.camera);
    }
    transparentPipeline.RenderTransparent(scene);
    FinalPass(scene.camera);
}

void DeferredPipeline::RenderDebug(const SceneView& scene,
                                   GBufferDebugView view) {
    GeometryPass(scene);
    debugPass_.Render(*gBuffer_, scene.camera, view);
}

void DeferredPipeline::GeometryPass(const SceneView& scene) {
    gBuffer_->BindForGeomPass();
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    const glm::mat4 viewProjection = scene.camera.GetViewProjectionMatrix();
    const glm::vec3 eye = scene.camera.GetPos();
    // Only what the camera can see: per-frame meshes and static batches.
    const Frustum frustum = Frustum::FromViewProjection(viewProjection);
    const auto meshes = scene.queue.GetOpaqueMeshes();
    const auto batches = scene.queue.GetOpaqueBatches();

    // The shaders to draw with, the pass's own (null) first, then each one a
    // material names, in the order the queue first names it.
    std::vector<Shader*> shaders{nullptr};
    const auto addShaderOf = [&shaders](const Material* material) {
        Shader* shader = GeometryPassShaderOf(material);
        if (std::ranges::find(shaders, shader) == shaders.end()) {
            shaders.push_back(shader);
        }
    };
    for (const MeshRenderCommand& command : meshes) {
        addShaderOf(command.material.get());
    }
    for (const MeshBatch& batch : batches) {
        addShaderOf(&batch.GetMaterial());
    }

    statistics_ = {};
    std::vector<MeshRenderCommand> shaderMeshes;
    std::vector<std::reference_wrapper<const MeshBatch>> shaderBatches;
    for (Shader* materialShader : shaders) {
        Shader& shader =
            materialShader != nullptr ? *materialShader : *geometryShader_;
        const MeshShaderBindings bindings =
            materialShader != nullptr
                ? MeshShaderBindings::FromShader(*materialShader)
                : geometryBindings_;
        shader.Use();
        glUniformMatrix4fv(shader.GetUniformLocation("gVC"), 1, GL_FALSE,
                           glm::value_ptr(viewProjection));
        glUniform3fv(shader.GetUniformLocation("cameraPosition"), 1,
                     glm::value_ptr(eye));
        // When every material uses the pass's shader, draw the queue as it
        // is; otherwise only the part whose material uses this shader.
        std::span<const MeshRenderCommand> drawMeshes = meshes;
        std::span<const std::reference_wrapper<const MeshBatch>> drawBatches =
            batches;
        if (shaders.size() > 1) {
            shaderMeshes.clear();
            shaderBatches.clear();
            for (const MeshRenderCommand& command : meshes) {
                if (GeometryPassShaderOf(command.material.get()) ==
                    materialShader) {
                    shaderMeshes.push_back(command);
                }
            }
            for (const MeshBatch& batch : batches) {
                if (GeometryPassShaderOf(&batch.GetMaterial()) ==
                    materialShader) {
                    shaderBatches.emplace_back(batch);
                }
            }
            drawMeshes = shaderMeshes;
            drawBatches = shaderBatches;
        }
        statistics_ +=
            instanceRenderer_.Render(drawMeshes, bindings, frustum, &shader);
        statistics_ += MeshInstanceRenderer::RenderBatches(
            drawBatches, bindings, frustum, &shader);
    }
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
}

void DeferredPipeline::StencilPass(const Mesh& volume,
                                   const Transform& transform,
                                   const Camera& camera) {
    stencilShader_->Use();
    GBuffer::BindForStencilPass();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilFunc(GL_ALWAYS, 0, 0);
    glStencilOpSeparate(GL_BACK, GL_KEEP, GL_INCR, GL_KEEP);
    glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_DECR, GL_KEEP);
    const glm::mat4 matrix = camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(stencilShader_->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(matrix));
    volume.Draw(transform, *stencilMaterial_, stencilBindings_);
}

void DeferredPipeline::BindGBufferTextures(Material& material) {
    for (unsigned index = 0; index < GBuffer::GBUFFER_NUM_TEXTURES; ++index) {
        material.SetTexture(gBuffer_->GetTexture(index), index + 4);
    }
}

void DeferredPipeline::PointLightPass(const PointLight& light,
                                      const Transform& volume,
                                      const Camera& camera) {
    gBuffer_->BindForLightPass();
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    pointLightShader_->Use();
    const glm::mat4 matrix = camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(pointLightShader_->GetUniformLocation("gVC"), 1,
                       GL_FALSE, glm::value_ptr(matrix));
    glUniform3f(pointLightShader_->GetUniformLocation("s_vCamPos"),
                camera.GetPos().x, camera.GetPos().y, camera.GetPos().z);
    SetLightColor(pointLightShader_->GetUniformLocation("pointLightColor"),
                  light.GetColor());
    const glm::vec3 position = light.GetPosition();
    glUniform3f(pointLightShader_->GetUniformLocation("s_vPointLightPos"),
                position.x, position.y, position.z);
    glUniform1f(pointLightShader_->GetUniformLocation("pointLightIntensity"),
                light.GetPower());
    pointLightVolume_.Draw(volume, *pointLightMaterial_, pointLightBindings_);
    glCullFace(GL_BACK);
    glDisable(GL_BLEND);
}

void DeferredPipeline::SpotLightPass(const SpotLight& light,
                                     const Transform& volume,
                                     const Camera& camera) {
    gBuffer_->BindForLightPass();
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    spotLightShader_->Use();
    const glm::mat4 matrix = camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(spotLightShader_->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(matrix));
    glUniform3f(spotLightShader_->GetUniformLocation("s_vCamPos"),
                camera.GetPos().x, camera.GetPos().y, camera.GetPos().z);
    const glm::vec3 position = light.GetPosition();
    glUniform3f(spotLightShader_->GetUniformLocation("sLightPos"), position.x,
                position.y, position.z);
    SetLightColor(spotLightShader_->GetUniformLocation("sLightCol"),
                  light.GetColor());
    const glm::vec3 direction = light.GetDirection();
    glUniform3f(spotLightShader_->GetUniformLocation("sLightDir"), direction.x,
                direction.y, direction.z);
    glUniform1f(spotLightShader_->GetUniformLocation("sLightCutoff"),
                glm::cos(glm::radians(light.GetCutoff())));
    spotLightVolume_.Draw(volume, *spotLightMaterial_, spotLightBindings_);
    glCullFace(GL_BACK);
    glDisable(GL_BLEND);
}

void DeferredPipeline::DirectionalLightPass(const DirectionalLight& light,
                                            const Camera& camera) {
    gBuffer_->BindForLightPass();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    directionalLightMaterial_->Use();
    glUniform3f(directionalLightShader_->GetUniformLocation("s_vCamPos"),
                camera.GetPos().x, camera.GetPos().y, camera.GetPos().z);
    SetLightColor(directionalLightShader_->GetUniformLocation("dirLightColor"),
                  light.GetColor());
    const glm::vec3 direction = light.GetDirection();
    glUniform3f(
        directionalLightShader_->GetUniformLocation("dirLightDirection"),
        direction.x, direction.y, direction.z);
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
}

void DeferredPipeline::SkyPass(const Camera& camera) {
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
    vector("sunColor", sky_.sun.color);
    number("sunCosRadius", cosRadius(sky_.sun.radiusDegrees));
    vector("moonDirection", sky_.moon.direction);
    vector("moonColor", sky_.moon.color);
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
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
}

void DeferredPipeline::FinalPass(const Camera& camera) {
    const bool bloom = bloom_.strength > 0.0F;
    const GLuint bloomTexture =
        bloom ? bloomPass_.Render(gBuffer_->GetLightTexture(),
                                  camera.GetWidth(), camera.GetHeight(), bloom_)
              : 0;
    // Tone-map the light into the window's framebuffer, pixel for pixel.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, camera.GetWidth(), camera.GetHeight());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    toneMapShader_->Use();
    glBindTextureUnit(0, gBuffer_->GetLightTexture());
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
