#include "ForwardPipeline.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <functional>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "Billboard.hpp"
#include "GBuffer.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "ParticleSystem.hpp"
#include "PostProcess.hpp"

namespace {
// The camera's pre-exposure: HDR light written by the shaders is scaled by
// 2^(-EV100) so sunlit values stay inside the half-float light target.
float ExposureScale(const Camera& camera) {
    return std::pow(2.0F, -camera.GetExposure().ev100);
}
}  // namespace

ForwardPipeline::ForwardPipeline(
    gsl_lite::not_null<std::shared_ptr<Shader>> meshShader)
    : meshShader_(std::move(meshShader)),
      meshBindings_(MeshShaderBindings::FromShader(*meshShader_)) {
    cameraViewProjectionUniform_ = meshShader_->GetUniformLocation("gVC");
    cameraPositionUniform_ = meshShader_->GetUniformLocation("s_vCamPos");
    lightCountUniform_ = meshShader_->GetUniformLocation("forwardLightCount");
    exposureScaleUniform_ = meshShader_->GetUniformLocation("exposureScale");
    skyIrradianceUniform_ = meshShader_->GetUniformLocation("skyIrradiance");
}

void ForwardPipeline::Render(const SceneView& scene, GBuffer& target,
                             PostProcess& postProcess) {
    target.StartFrame();
    // The light target's depth and stencil buffers start each frame cleared.
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    const SkyIrradiance& ambient = postProcess.GetAmbient();
    PrepareLighting(scene, ambient);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    const Frustum frustum =
        Frustum::FromViewProjection(scene.camera.GetViewProjectionMatrix());
    statistics_ = instanceRenderer_.Render(scene.queue.GetOpaqueMeshes(),
                                           meshBindings_, frustum);
    statistics_ += MeshInstanceRenderer::RenderBatches(
        scene.queue.GetOpaqueBatches(), meshBindings_, frustum);
    // The sky and the transparent objects draw over the meshes without
    // writing depth.
    glDepthMask(GL_FALSE);
    postProcess.DrawSky(scene.camera);
    if (scene.skybox != nullptr) {
        scene.skybox->Draw(scene.camera);
    }
    // The sky and skybox passes bound their own shaders; RenderTransparent
    // binds the mesh shader again.
    RenderTransparent(scene, ambient);
    postProcess.Present(target.GetLightTexture(), scene.camera);
}

void ForwardPipeline::RenderTransparent(const SceneView& scene,
                                        const SkyIrradiance& ambient) {
    PrepareLighting(scene, ambient);
    RenderTransparentObjects(scene);
}

void ForwardPipeline::PrepareLighting(const SceneView& scene,
                                      const SkyIrradiance& ambient) {
    meshShader_->Use();
    const glm::mat4 viewProjection = scene.camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(cameraViewProjectionUniform_, 1, GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform1f(exposureScaleUniform_, ExposureScale(scene.camera));
    glUniform3f(cameraPositionUniform_, scene.camera.GetPos().x,
                scene.camera.GetPos().y, scene.camera.GetPos().z);
    // Every light that gives light, of every kind, as the deferred pipeline
    // lights them.
    const std::vector<ForwardLightData> lights = GatherForwardLights(
        scene.directionalLights, scene.pointLights, scene.spotLights);
    lightBuffer_.Upload(lights);
    glUniform1i(lightCountUniform_, static_cast<GLint>(lights.size()));
    glUniform3fv(skyIrradianceUniform_,
                 static_cast<GLsizei>(ambient.coefficients.size()),
                 glm::value_ptr(ambient.coefficients.front()));
}

void ForwardPipeline::RenderMeshes(std::span<const MeshRenderCommand> commands,
                                   bool applyOpacity) {
    for (const MeshRenderCommand& command : commands) {
        if (command.material != nullptr) {
            command.mesh.get().Draw(command.transform, *command.material,
                                    meshBindings_,
                                    applyOpacity ? command.opacity : 1.0F);
        }
    }
}

void ForwardPipeline::RenderTransparentObjects(const SceneView& scene) {
    using TransparentCommand =
        std::variant<std::reference_wrapper<const MeshRenderCommand>,
                     std::reference_wrapper<const BillboardRenderCommand>>;
    std::vector<TransparentCommand> sortedCommands;
    sortedCommands.reserve(scene.queue.GetTransparentMeshes().size() +
                           scene.queue.GetBillboards().size());
    for (const MeshRenderCommand& command :
         scene.queue.GetTransparentMeshes()) {
        sortedCommands.emplace_back(command);
    }
    for (const BillboardRenderCommand& command : scene.queue.GetBillboards()) {
        sortedCommands.emplace_back(command);
    }
    const glm::vec3 cameraPosition = scene.camera.GetPos();
    std::ranges::stable_sort(
        sortedCommands, std::greater{},
        [cameraPosition](const TransparentCommand& command) {
            const glm::vec3 position = std::visit(
                [](const auto value) {
                    const auto& referenced = value.get();
                    using Command = std::remove_cvref_t<decltype(referenced)>;
                    if constexpr (std::same_as<Command, MeshRenderCommand>) {
                        return referenced.transform.position;
                    } else {
                        return referenced.position;
                    }
                },
                command);
            const glm::vec3 offset = position - cameraPosition;
            return glm::dot(offset, offset);
        });

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (const TransparentCommand& command : sortedCommands) {
        std::visit(
            [this, &scene](const auto value) {
                const auto& referenced = value.get();
                using Command = std::remove_cvref_t<decltype(referenced)>;
                if constexpr (std::same_as<Command, MeshRenderCommand>) {
                    RenderMeshes(
                        std::span<const MeshRenderCommand>(&referenced, 1),
                        true);
                } else {
                    referenced.billboard.get().Draw(scene.camera,
                                                    referenced.position);
                }
            },
            command);
    }
    for (const ParticleRenderCommand& command : scene.queue.GetParticles()) {
        command.particles.get().Render(scene.camera);
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}
