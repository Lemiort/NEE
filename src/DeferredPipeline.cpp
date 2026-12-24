#include "DeferredPipeline.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ForwardPipeline.hpp"
#include "InstanceGroup.hpp"
#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "Mesh.hpp"
#include "RenderQueue.hpp"
#include "SpotLightCone.hpp"

namespace {
// The unit the light shaders' shadow samplers read: Material's fixed
// layout keeps 0-2 and 4 for its maps, leaving unit 3.
constexpr int kShadowTextureUnit = 3;

// The directional light pass binds one map per cascade: cascade 0 rides
// kShadowTextureUnit, the higher cascades the units just above the
// G-buffer's five targets (4..8), which the pass sets after the
// material's Use() so its per-draw rebinding cannot clobber them.
constexpr int kFirstExtraCascadeTextureUnit =
    4 + static_cast<int>(GBuffer::GBUFFER_NUM_TEXTURES);

// A light with zero color adds nothing, so its passes can be skipped.
bool EmitsLight(const Light& light) {
    return light.GetColor() != glm::vec3(0.0F);
}

void SetLightColor(GLint location, const glm::vec3& color) {
    glUniform3fv(location, 1, glm::value_ptr(color));
}

// The camera's pre-exposure: HDR light written by the shaders is scaled by
// 2^(-EV100) so sunlit values stay inside the half-float light target.
float ExposureScale(const Camera& camera) {
    return std::pow(2.0F, -camera.GetExposure().ev100);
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
    // The cone reaches as far as the light does (its range, the slant length
    // to the target's rim), so the forward pipeline, which has no volume,
    // lights the same fragments.
    const SpotLightCone cone = ConeOf(light);
    return Transform{
        .position = position,
        .rotationDegrees = glm::vec3(x, 0.0F, z),
        .scale = glm::vec3(cone.baseRadius, cone.range, cone.baseRadius)};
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
      postProcess_(std::move(resources.postProcess)),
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
                       "models/cone.obj"),
      shadowDebugShader_(std::move(resources.shadowDebugShader)) {
    if (resources.ssrMarchShader != nullptr &&
        resources.ssrFoldShader != nullptr) {
        ssrPass_ = std::make_unique<ScreenSpaceReflections>(
            gsl_lite::not_null{std::move(resources.ssrMarchShader)},
            gsl_lite::not_null{std::move(resources.ssrFoldShader)});
    }
}

void DeferredPipeline::Render(const SceneView& scene,
                              ForwardPipeline& transparentPipeline) {
    gBuffer_->StartFrame();
    GeometryPass(scene);
    // Rendered from each light's viewpoint before any light pass reads
    // them. ShadowPass keys each map by the light's index in the scene's
    // per-kind list — the index the loops below keep across skips.
    shadowPass_.Render(scene);
    // The shadow pass left its own map bound and its viewport at the map
    // resolution; the passes below restore the camera-sized target.
    gBuffer_->BindForWriting();
    glViewport(0, 0, scene.camera.GetWidth(), scene.camera.GetHeight());
    gBuffer_->CopyEmissiveToLight();
    // The light materials only record texture names here; each draw binds
    // them, so one update per frame covers every light of a type. Each
    // binds its shadowMap — a white fallback until a pass replaces it —
    // to unit 3, the shadow samplers' unit. A unit keeps one binding per
    // target, so the per-draw 2D rebinding clobbers a 2D shadow map but
    // leaves a cube map alone. A pass with no map sets strength 0 and
    // the shader returns full light before sampling.
    BindGBufferTextures(*pointLightMaterial_);
    BindGBufferTextures(*spotLightMaterial_);
    BindGBufferTextures(*directionalLightMaterial_);
    glEnable(GL_STENCIL_TEST);
    for (std::size_t index = 0; index < scene.pointLights.size(); ++index) {
        const PointLight& light = scene.pointLights[index];
        if (!EmitsLight(light)) {
            continue;
        }
        const Transform volume = PointLightVolumeTransform(light);
        StencilPass(pointLightVolume_, volume, scene.camera);
        PointLightPass(light, volume, scene.camera,
                       shadowPass_.GetPointShadow(index));
    }
    for (std::size_t index = 0; index < scene.spotLights.size(); ++index) {
        const SpotLight& light = scene.spotLights[index];
        if (!EmitsLight(light)) {
            continue;
        }
        // No direction, no cone to light.
        const std::optional<Transform> volume = SpotLightVolumeTransform(light);
        if (!volume) {
            continue;
        }
        StencilPass(spotLightVolume_, *volume, scene.camera);
        SpotLightPass(light, *volume, scene.camera,
                      shadowPass_.GetSpotShadow(index));
    }
    glDisable(GL_STENCIL_TEST);
    for (std::size_t index = 0;
         index < scene.directionalLights.size(); ++index) {
        const DirectionalLight& light = scene.directionalLights[index];
        if (EmitsLight(light)) {
            DirectionalLightPass(light, scene.camera,
                                 shadowPass_.GetDirectionalShadow(index));
        }
    }
    // After the last light pass and before the sky, so the sky still
    // overwrites its own pixels (decision 3 of the plan).
    if (ssrPass_ != nullptr && ssrSettings_.enabled) {
        ssrPass_->SetSky(postProcess_->GetSky());
        ssrPass_->Render(*gBuffer_, scene.camera, gBuffer_->GetWidth(),
                         gBuffer_->GetHeight(), ssrSettings_);
        // The pass drew into framebuffers of its own with cull face off;
        // the sky and what follow need the G-buffer at the camera's size.
        gBuffer_->BindForWriting();
        glViewport(0, 0, scene.camera.GetWidth(), scene.camera.GetHeight());
        glEnable(GL_CULL_FACE);
    }
    gBuffer_->BindForLightPass();
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    postProcess_->DrawSky(scene.camera);
    if (scene.skybox != nullptr) {
        scene.skybox->Draw(scene.camera);
    }
    // The forward pipeline folds this pass's shadow maps into its array.
    transparentPipeline.RenderTransparent(scene, shadowPass_);
    postProcess_->Present(gBuffer_->GetLightTexture(), scene.camera);
}

void DeferredPipeline::RenderDebug(const SceneView& scene,
                                   GBufferDebugView view) {
    GeometryPass(scene);
    debugPass_.Render(*gBuffer_, scene.camera, view);
}

void DeferredPipeline::RenderShadowDebug(const SceneView& scene) {
    if (shadowDebugShader_ == nullptr) {
        return;
    }
    // The view reads the scene's position and normal from the G-buffer.
    GeometryPass(scene);
    shadowPass_.Render(scene);
    // The sun: the first directional light that emits, whether or not it
    // has cast - with shadows off the view still shows the cascade bands.
    const DirectionalLight* sun = nullptr;
    DirectionalShadow shadow{};
    for (std::size_t index = 0; index < scene.directionalLights.size();
         ++index) {
        const DirectionalLight& light = scene.directionalLights[index];
        if (!EmitsLight(light)) {
            continue;
        }
        sun = &light;
        shadow = shadowPass_.GetDirectionalShadow(index);
        break;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const float width = static_cast<float>(scene.camera.GetWidth());
    const float height = static_cast<float>(scene.camera.GetHeight());
    glViewport(0, 0, scene.camera.GetWidth(), scene.camera.GetHeight());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClear(GL_COLOR_BUFFER_BIT);
    if (sun == nullptr) {
        glEnable(GL_CULL_FACE);
        return;
    }
    shadowDebugShader_->Use();
    // The G-buffer's position and normal on the units the light passes'
    // G-buffer samplers read, one map per cascade as the directional
    // light pass binds them.
    glBindTextureUnit(
        4, gBuffer_->GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_POSITION));
    glBindTextureUnit(
        6, gBuffer_->GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_NORMAL));
    glBindTextureUnit(kShadowTextureUnit, shadow.maps[0]);
    for (std::size_t cascade = 1; cascade < shadow.maps.size(); ++cascade) {
        glBindTextureUnit(kFirstExtraCascadeTextureUnit +
                              static_cast<int>(cascade) - 1,
                          shadow.maps[cascade]);
    }
    const auto sampler = [&shader = *shadowDebugShader_](
                             const std::string& name, GLint unit) {
        glUniform1i(shader.GetUniformLocation(name.c_str()), unit);
    };
    sampler("gSampler4", 4);
    sampler("gSampler6", 6);
    sampler("shadowTexSampler", kShadowTextureUnit);
    for (std::size_t cascade = 1; cascade < shadow.maps.size(); ++cascade) {
        sampler("cascadeShadowSampler" + std::to_string(cascade),
                kFirstExtraCascadeTextureUnit +
                    static_cast<int>(cascade) - 1);
    }
    glUniformMatrix4fv(
        shadowDebugShader_->GetUniformLocation("lightVP[0]"),
        static_cast<GLsizei>(shadow.matrices.size()), GL_FALSE,
        glm::value_ptr(shadow.matrices[0]));
    // The cascade boundaries in view depth and the axis they measure
    // along: the same upload the directional light pass makes.
    const float nearZ = scene.camera.GetZNear();
    const float farZ = scene.camera.GetZFar();
    const std::array<float, kDirectionalShadowCascades + 1> splits =
        CascadeSplitDepths(nearZ, farZ);
    glUniform1fv(
        shadowDebugShader_->GetUniformLocation("shadowSplits[0]"),
        static_cast<GLsizei>(splits.size()), splits.data());
    const glm::vec3 forward = scene.camera.GetTarget();
    glUniform3f(shadowDebugShader_->GetUniformLocation("cameraForward"),
                forward.x, forward.y, forward.z);
    const glm::vec3 eye = scene.camera.GetPos();
    glUniform3f(shadowDebugShader_->GetUniformLocation("s_vCamPos"), eye.x,
                eye.y, eye.z);
    const glm::vec3 direction = sun->GetDirection();
    glUniform3f(shadowDebugShader_->GetUniformLocation("dirLightDirection"),
                direction.x, direction.y, direction.z);
    glUniform1f(
        shadowDebugShader_->GetUniformLocation("shadowStrength"),
        sun->AreShadowsEnabled() && shadow.maps[0] != 0 ? 1.0F : 0.0F);
    // The fullscreen triangle passes no uv, so the shader derives it from
    // its own coordinates over the target size.
    glUniform2f(shadowDebugShader_->GetUniformLocation("targetSize"), width,
                height);
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_CULL_FACE);
}

void DeferredPipeline::GeometryPass(const SceneView& scene) {
    gBuffer_->BindForGeomPass();
    // The base-color target is sRGB: the shader writes linear color and the
    // hardware encodes it. Other targets are not sRGB, so this leaves them be.
    glEnable(GL_FRAMEBUFFER_SRGB);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    const glm::mat4 viewProjection = scene.camera.GetViewProjectionMatrix();
    const glm::vec3 eye = scene.camera.GetPos();
    // Only what the camera can see: per-frame meshes and static batches.
    const Frustum frustum = Frustum::FromViewProjection(viewProjection);
    const LodSettings lod =
        LodSettings::FromCamera(scene.camera, scene.lodPixelError);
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
    const auto instances = scene.queue.GetInstances();
    for (const InstanceGroupCommand& command : instances) {
        for (std::size_t part = 0; part < command.group.get().GetPartCount();
             ++part) {
            addShaderOf(&command.group.get().GetPartMaterial(part));
        }
    }

    statistics_ = {};
    // Each of `shaders` with its bindings, for the groups below.
    std::vector<GroupShader> groupShaders;
    std::vector<MeshRenderCommand> shaderMeshes;
    std::vector<std::reference_wrapper<const MeshBatch>> shaderBatches;
    for (Shader* materialShader : shaders) {
        Shader& shader =
            materialShader != nullptr ? *materialShader : *geometryShader_;
        const MeshShaderBindings bindings =
            materialShader != nullptr
                ? MeshShaderBindings::FromShader(*materialShader)
                : geometryBindings_;
        groupShaders.push_back({shader, bindings});
        shader.Use();
        glUniformMatrix4fv(shader.GetUniformLocation("gVC"), 1, GL_FALSE,
                           glm::value_ptr(viewProjection));
        glUniform3fv(shader.GetUniformLocation("cameraPosition"), 1,
                     glm::value_ptr(eye));
        // The emissive term the shader writes is pre-exposed by the camera;
        // a shader that names no such uniform simply keeps its own values.
        const GLint exposureLocation =
            shader.GetUniformLocation("exposureScale");
        if (exposureLocation >= 0) {
            glUniform1f(exposureLocation, ExposureScale(scene.camera));
        }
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
        statistics_ += instanceRenderer_.Render(drawMeshes, bindings, frustum,
                                                lod, &shader);
        statistics_ += MeshInstanceRenderer::RenderBatches(
            drawBatches, bindings, frustum, lod, &shader);
    }
    // The loop above set the uniforms of every shader the groups use.
    statistics_ += instanceRenderer_.RenderGroups(
        instances, frustum, lod,
        [&shaders, &groupShaders](const Material& material) {
            const auto found =
                std::ranges::find(shaders, GeometryPassShaderOf(&material));
            return groupShaders.at(
                static_cast<std::size_t>(found - shaders.begin()));
        },
        DrawDots{viewProjection, ExposureScale(scene.camera)});
    glDisable(GL_FRAMEBUFFER_SRGB);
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
        material.SetGBufferTexture(gBuffer_->GetTexture(index), index + 4);
    }
}

void DeferredPipeline::PointLightPass(const PointLight& light,
                                      const Transform& volume,
                                      const Camera& camera,
                                      const PointShadow& shadow) {
    gBuffer_->BindForLightPass();
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    pointLightShader_->Use();
    const GLuint cubeMap = shadow.map;
    const bool shadows = light.AreShadowsEnabled() && cubeMap != 0;
    if (shadows) {
        glBindTextureUnit(kShadowTextureUnit, cubeMap);
    }
    glUniform1i(pointLightShader_->GetUniformLocation("cubeShadowMap"),
                kShadowTextureUnit);
    // The six face matrices travel as one upload; a light that has not
    // cast keeps identities beside its (absent) map, never read.
    const std::array<glm::mat4, kCubeFaceCount>& matrices = shadow.matrices;
    glUniformMatrix4fv(pointLightShader_->GetUniformLocation("cubeLightVP[0]"),
                       static_cast<GLsizei>(matrices.size()), GL_FALSE,
                       glm::value_ptr(matrices[0]));
    glUniform1f(pointLightShader_->GetUniformLocation("shadowStrength"),
                shadows ? 1.0F : 0.0F);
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
                light.GetIntensity().Get());
    glUniform1f(pointLightShader_->GetUniformLocation("pointLightRadius"),
                light.GetRadius());
    glUniform1f(pointLightShader_->GetUniformLocation("exposureScale"),
                ExposureScale(camera));
    pointLightVolume_.Draw(volume, *pointLightMaterial_, pointLightBindings_);
    glCullFace(GL_BACK);
    glDisable(GL_BLEND);
}

void DeferredPipeline::SpotLightPass(const SpotLight& light,
                                     const Transform& volume,
                                     const Camera& camera,
                                     const SpotShadow& shadow) {
    gBuffer_->BindForLightPass();
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    spotLightShader_->Use();
    // The map rides SetShadowTexture so the material binds it at the
    // draw; the wrapper does not own it — ShadowPass outlives every
    // frame that samples it. Without shadows it is reset, as the last map
    // may be gone.
    const bool shadows = light.AreShadowsEnabled() && shadow.map != 0;
    const GLuint map = shadows ? shadow.map : 0;
    spotLightMaterial_->SetShadowTexture(
        std::make_shared<Texture2D>(map, /*ownsTexture=*/false));
    glBindTextureUnit(kShadowTextureUnit, map);
    glUniform1i(spotLightShader_->GetUniformLocation("shadowTexSampler"),
                kShadowTextureUnit);
    glUniformMatrix4fv(spotLightShader_->GetUniformLocation("lightVP"), 1,
                       GL_FALSE, glm::value_ptr(shadow.matrix));
    glUniform1f(spotLightShader_->GetUniformLocation("shadowStrength"),
                shadows ? 1.0F : 0.0F);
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
    glUniform1f(spotLightShader_->GetUniformLocation("sLightIntensity"),
                light.GetIntensity().Get());
    glUniform1f(spotLightShader_->GetUniformLocation("exposureScale"),
                ExposureScale(camera));
    const glm::vec3 direction = light.GetDirection();
    glUniform3f(spotLightShader_->GetUniformLocation("sLightDir"), direction.x,
                direction.y, direction.z);
    const SpotLightCone cone = ConeOf(light);
    glUniform1f(spotLightShader_->GetUniformLocation("sLightRadius"),
                cone.range);
    glUniform1f(spotLightShader_->GetUniformLocation("sLightInnerCos"),
                cone.innerCos);
    glUniform1f(spotLightShader_->GetUniformLocation("sLightOuterCos"),
                cone.outerCos);
    spotLightVolume_.Draw(volume, *spotLightMaterial_, spotLightBindings_);
    glCullFace(GL_BACK);
    glDisable(GL_BLEND);
}

void DeferredPipeline::DirectionalLightPass(const DirectionalLight& light,
                                            const Camera& camera,
                                            const DirectionalShadow& shadow) {
    gBuffer_->BindForLightPass();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    directionalLightMaterial_->Use();
    // Every cascade's map rides its own unit; the draw below rebinds no
    // textures, so the bindings survive to it. A light that has not cast
    // leaves its maps absent, and the strength below switches the
    // sampling off.
    const GLuint firstMap = shadow.maps[0];
    const bool shadows = light.AreShadowsEnabled() && firstMap != 0;
    if (shadows) {
        glBindTextureUnit(kShadowTextureUnit, firstMap);
        for (std::size_t cascade = 1; cascade < shadow.maps.size(); ++cascade) {
            glBindTextureUnit(kFirstExtraCascadeTextureUnit +
                                  static_cast<int>(cascade) - 1,
                              shadow.maps[cascade]);
        }
    }
    glUniform1i(
        directionalLightShader_->GetUniformLocation("shadowTexSampler"),
        kShadowTextureUnit);
    // The cascade samplers' names run from 1; each reads the unit its map
    // rides above.
    for (std::size_t cascade = 1; cascade < shadow.maps.size(); ++cascade) {
        const std::string samplerName =
            "cascadeShadowSampler" + std::to_string(cascade);
        glUniform1i(directionalLightShader_->GetUniformLocation(samplerName),
                    kFirstExtraCascadeTextureUnit +
                        static_cast<int>(cascade) - 1);
    }
    // The cascades' world-to-light matrices travel as one upload; a light
    // that has not cast keeps identities beside its (absent) maps, never
    // read.
    glUniformMatrix4fv(
        directionalLightShader_->GetUniformLocation("lightVP[0]"),
        static_cast<GLsizei>(shadow.matrices.size()), GL_FALSE,
        glm::value_ptr(shadow.matrices[0]));
    // The cascade boundaries in view depth: the geometric progression the
    // matrix helper fits each cascade to.
    const float nearZ = camera.GetZNear();
    const float farZ = camera.GetZFar();
    const std::array<float, kDirectionalShadowCascades + 1> splits =
        CascadeSplitDepths(nearZ, farZ);
    glUniform1fv(directionalLightShader_->GetUniformLocation("shadowSplits[0]"),
                 static_cast<GLsizei>(splits.size()), splits.data());
    // View depth is measured along this: the camera's forward axis.
    const glm::vec3 forward = camera.GetTarget();
    glUniform3f(directionalLightShader_->GetUniformLocation("cameraForward"),
                forward.x, forward.y, forward.z);
    glUniform1f(
        directionalLightShader_->GetUniformLocation("shadowStrength"),
        shadows ? 1.0F : 0.0F);
    glUniform3f(directionalLightShader_->GetUniformLocation("s_vCamPos"),
                camera.GetPos().x, camera.GetPos().y, camera.GetPos().z);
    SetLightColor(directionalLightShader_->GetUniformLocation("dirLightColor"),
                  light.GetColor());
    glUniform1f(
        directionalLightShader_->GetUniformLocation("dirLightIntensity"),
        light.GetIlluminance().Get());
    glUniform1f(directionalLightShader_->GetUniformLocation("exposureScale"),
                ExposureScale(camera));
    const glm::vec3 direction = light.GetDirection();
    glUniform3f(
        directionalLightShader_->GetUniformLocation("dirLightDirection"),
        direction.x, direction.y, direction.z);
    fullscreenVertexArray_.Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
}
