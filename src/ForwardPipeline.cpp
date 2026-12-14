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
void SetLightColor(GLint uniformLocation, const glm::vec3& color) {
    glUniform3fv(uniformLocation, 1, glm::value_ptr(color));
}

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
    lightViewProjectionUniform_ = meshShader_->GetUniformLocation("gLightVC");
    cameraPositionUniform_ = meshShader_->GetUniformLocation("s_vCamPos");
    directionalLightDirectionUniform_ =
        meshShader_->GetUniformLocation("dLightDir");
    directionalLightColorUniform_ =
        meshShader_->GetUniformLocation("dLightCol");
    directionalLightIntensityUniform_ =
        meshShader_->GetUniformLocation("dLightInt");
    pointLightPositionUniform_ = meshShader_->GetUniformLocation("pLightPos");
    pointLightColorUniform_ = meshShader_->GetUniformLocation("pLightCol");
    pointLightIntensityUniform_ = meshShader_->GetUniformLocation("pLightInt");
    spotLightPositionUniform_ = meshShader_->GetUniformLocation("sLightPos");
    spotLightDirectionUniform_ = meshShader_->GetUniformLocation("sLightDir");
    spotLightColorUniform_ = meshShader_->GetUniformLocation("sLightCol");
    spotLightIntensityUniform_ = meshShader_->GetUniformLocation("sLightInt");
    spotLightCutoffUniform_ = meshShader_->GetUniformLocation("sLightCutoff");
    exposureScaleUniform_ = meshShader_->GetUniformLocation("exposureScale");
}

void ForwardPipeline::Render(const SceneView& scene, GBuffer& target,
                             PostProcess& postProcess) {
    target.StartFrame();
    // The light target's depth and stencil buffers start each frame cleared.
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    PrepareLighting(scene);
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
    RenderTransparent(scene);
    postProcess.Present(target.GetLightTexture(), scene.camera);
}

void ForwardPipeline::RenderTransparent(const SceneView& scene) {
    PrepareLighting(scene);
    RenderTransparentObjects(scene);
}

namespace {
// The forward shader lights with one light of each kind. It takes the first
// one that gives light: a black light, or one with no direction, lights
// nothing, and normalizing a zero direction in the shader gives NaN.
bool HasDirection(const glm::vec3& direction) {
    return glm::dot(direction, direction) > 1e-12F;
}

template <typename Light, typename Lights, typename Predicate>
const Light* FirstLit(const Lights& lights, Predicate lit) {
    const auto found = std::ranges::find_if(lights, lit);
    return found == lights.end() ? nullptr : &*found;
}
}  // namespace

void ForwardPipeline::PrepareLighting(const SceneView& scene) {
    meshShader_->Use();
    const glm::mat4 viewProjection = scene.camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(cameraViewProjectionUniform_, 1, GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform1f(exposureScaleUniform_, ExposureScale(scene.camera));

    const auto* directional = FirstLit<DirectionalLight>(
        scene.directionalLights, [](const DirectionalLight& light) {
            return light.GetColor() != glm::vec3(0.0F) &&
                   HasDirection(light.GetDirection());
        });
    if (directional != nullptr) {
        const DirectionalLight& directionalLight = *directional;
        SetLightColor(directionalLightColorUniform_,
                      directionalLight.GetColor());
        glUniform1f(directionalLightIntensityUniform_,
                    directionalLight.GetIlluminance().Get());
        const glm::vec3 direction = directionalLight.GetDirection();
        glUniform3f(directionalLightDirectionUniform_, direction.x, direction.y,
                    direction.z);
    } else {
        constexpr glm::vec3 noLight{0.0F};
        SetLightColor(directionalLightColorUniform_, noLight);
    }

    const auto* point =
        FirstLit<PointLight>(scene.pointLights, [](const PointLight& light) {
            return light.GetColor() != glm::vec3(0.0F) &&
                   light.GetIntensity().Get() > 0.0F;
        });
    if (point != nullptr) {
        const PointLight& pointLight = *point;
        SetLightColor(pointLightColorUniform_, pointLight.GetColor());
        const glm::vec3 pointPosition = pointLight.GetPosition();
        glUniform3f(pointLightPositionUniform_, pointPosition.x,
                    pointPosition.y, pointPosition.z);
        glUniform1f(pointLightIntensityUniform_,
                    pointLight.GetIntensity().Get());
    } else {
        constexpr glm::vec3 noLight{0.0F};
        SetLightColor(pointLightColorUniform_, noLight);
        glUniform1f(pointLightIntensityUniform_, 0.0F);
    }

    const auto* spot =
        FirstLit<SpotLight>(scene.spotLights, [](const SpotLight& light) {
            return light.GetColor() != glm::vec3(0.0F) &&
                   HasDirection(light.GetDirection());
        });
    if (spot != nullptr) {
        const SpotLight& spotLight = *spot;
        const glm::vec3 spotDirection = spotLight.GetDirection();
        SetLightColor(spotLightColorUniform_, spotLight.GetColor());
        glUniform1f(spotLightIntensityUniform_,
                    spotLight.GetIntensity().Get());
        glUniform3f(spotLightDirectionUniform_, spotDirection.x,
                    spotDirection.y, spotDirection.z);
        glUniform1f(spotLightCutoffUniform_,
                    glm::cos(glm::radians(spotLight.GetCutoff())));
        const glm::vec3 spotPosition = spotLight.GetPosition();
        glUniform3f(spotLightPositionUniform_, spotPosition.x, spotPosition.y,
                    spotPosition.z);

        const Camera lightCamera(scene.camera.GetWidth(),
                                 scene.camera.GetHeight(),
                                 scene.camera.GetFov(), scene.camera.GetZNear(),
                                 scene.camera.GetZFar(), spotPosition,
                                 spotDirection, glm::vec3(0.0F, 1.0F, 0.0F));
        const glm::mat4 lightViewProjection =
            lightCamera.GetViewProjectionMatrix();
        glUniformMatrix4fv(lightViewProjectionUniform_, 1, GL_FALSE,
                           glm::value_ptr(lightViewProjection));
    } else {
        constexpr glm::vec3 noLight{0.0F};
        SetLightColor(spotLightColorUniform_, noLight);
    }
    glUniform3f(cameraPositionUniform_, scene.camera.GetPos().x,
                scene.camera.GetPos().y, scene.camera.GetPos().z);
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
