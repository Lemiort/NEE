#include "ForwardPipeline.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <functional>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "Billboard.hpp"
#include "CubeShadowMapFBO.hpp"
#include "GBuffer.hpp"
#include "LightShadowMatrices.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "ParticleSystem.hpp"
#include "PostProcess.hpp"
#include "spdlog/spdlog.h"

namespace {
// The camera's pre-exposure: HDR light written by the shaders is scaled by
// 2^(-EV100) so sunlit values stay inside the half-float light target.
float ExposureScale(const Camera& camera) {
    return std::pow(2.0F, -camera.GetExposure().ev100);
}

// The unit the forward shader's shadow sampler reads: Material's fixed
// layout keeps 0-2 and 4 for its maps, leaving unit 3 to this array. A
// unit keeps one binding per target, so the two coexist on unit 3.
constexpr int kShadowTextureUnit = 3;

// Fills one kind's map-availability flags from a ShadowPass getter; the
// getter returns 0 past the pass's keys, so an unrendered light reads
// unshadowed.
template <typename MapAt>
void RefreshMapFlags(std::vector<std::uint8_t>& flags, std::size_t lightCount,
                     MapAt mapAt) {
    flags.resize(lightCount);
    for (std::size_t index = 0; index < lightCount; ++index) {
        flags[index] = mapAt(index) ? 1U : 0U;
    }
}

// True when a light past the kind's slot cap would cast this frame.
template <typename Light>
bool CastsBeyondSlots(std::span<const Light> lights,
                      const std::vector<std::uint8_t>& mapFlags, int slots) {
    for (std::size_t index = static_cast<std::size_t>(slots);
         index < lights.size(); ++index) {
        if (mapFlags[index] != 0 && lights[index].AreShadowsEnabled()) {
            return true;
        }
    }
    return false;
}

// The sun's angular size: the first directional light that emits, the
// same pick the shadow debug view makes. No emitting light means the
// shader's penumbrae stay at the fixed window's width.
float SunAngularSize(const SceneView& scene) {
    for (const DirectionalLight& light : scene.directionalLights) {
        if (light.GetColor() != glm::vec3(0.0F) &&
            light.GetIlluminance().Get() > 0.0F) {
            return light.GetSunAngularSize();
        }
    }
    return 0.0F;
}
}  // namespace

ForwardPipeline::ForwardPipeline(
    gsl_lite::not_null<std::shared_ptr<Shader>> meshShader)
    : meshShader_(std::move(meshShader)),
      meshBindings_(MeshShaderBindings::FromShader(*meshShader_)) {
    cameraViewProjectionUniform_ = meshShader_->GetUniformLocation("gVC");
    cameraPositionUniform_ = meshShader_->GetUniformLocation("s_vCamPos");
    cameraForwardUniform_ = meshShader_->GetUniformLocation("cameraForward");
    shadowSplitsUniform_ =
        meshShader_->GetUniformLocation("shadowSplits[0]");
    sunAngularSizeUniform_ =
        meshShader_->GetUniformLocation("sunAngularSize");
    cascadeTexelsPerDepthUniform_ =
        meshShader_->GetUniformLocation("cascadeTexelsPerDepth[0]");
    lightCountUniform_ = meshShader_->GetUniformLocation("forwardLightCount");
    exposureScaleUniform_ = meshShader_->GetUniformLocation("exposureScale");
    shadowTexSamplerUniform_ =
        meshShader_->GetUniformLocation("shadowTexSampler");
    forwardDirLightVPUniform_ =
        meshShader_->GetUniformLocation("forwardDirLightVP");
    forwardSpotLightVPUniform_ =
        meshShader_->GetUniformLocation("forwardSpotLightVP");
    forwardCubeLightVPUniform_ =
        meshShader_->GetUniformLocation("forwardCubeLightVP");
    shadowFaceScaleUniform_ =
        meshShader_->GetUniformLocation("shadowFaceScale");
    // State the sampler pairing too, so the shader reads unit 3 even
    // before any Material binds.
    glProgramUniform1i(meshShader_->GetShaderProgramId(),
                       shadowTexSamplerUniform_, kShadowTextureUnit);
}

ForwardPipeline::~ForwardPipeline() {
    if (shadowArray_ != 0) {
        glDeleteTextures(1, &shadowArray_);
    }
}

void ForwardPipeline::Render(const SceneView& scene, GBuffer& target,
                             PostProcess& postProcess) {
    ShadowPass& shadows = EnsureShadowPass();
    shadows.Render(scene);
    target.StartFrame();
    // The shadow pass left its own map bound and its viewport at the map
    // resolution; the passes below draw at the camera's size.
    glViewport(0, 0, scene.camera.GetWidth(), scene.camera.GetHeight());
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    PrepareLighting(scene, shadows);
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
    RenderTransparent(scene, shadows);
    postProcess.Present(target.GetLightTexture(), scene.camera);
}

void ForwardPipeline::RenderTransparent(const SceneView& scene,
                                        const ShadowPass& shadows) {
    PrepareLighting(scene, shadows);
    RenderTransparentObjects(scene);
}

ShadowPass& ForwardPipeline::EnsureShadowPass() {
    if (ownShadowPass_ == nullptr) {
        ownShadowPass_ = std::make_unique<ShadowPass>();
    }
    return *ownShadowPass_;
}

void ForwardPipeline::PrepareLighting(const SceneView& scene,
                                      const ShadowPass& shadows) {
    meshShader_->Use();
    const glm::mat4 viewProjection = scene.camera.GetViewProjectionMatrix();
    glUniformMatrix4fv(cameraViewProjectionUniform_, 1, GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform1f(exposureScaleUniform_, ExposureScale(scene.camera));
    glUniform3f(cameraPositionUniform_, scene.camera.GetPos().x,
                scene.camera.GetPos().y, scene.camera.GetPos().z);
    // The sun's cascades: the boundaries in view depth - the same
    // fractions of the camera's depth range the matrix helper fits each
    // cascade to - and the camera's forward axis the shader measures
    // view depth along.
    const float nearZ = scene.camera.GetZNear();
    const float farZ = scene.camera.GetZFar();
    std::array<float, kDirectionalShadowCascades + 1> shadowSplits{};
    for (std::size_t i = 0; i < shadowSplits.size(); ++i) {
        shadowSplits[i] = nearZ + kShadowSplitRatios[i] * (farZ - nearZ);
    }
    glUniform1fv(shadowSplitsUniform_,
                 static_cast<GLsizei>(shadowSplits.size()),
                 shadowSplits.data());
    const glm::vec3 cameraForward = scene.camera.GetTarget();
    glUniform3f(cameraForwardUniform_, cameraForward.x, cameraForward.y,
                cameraForward.z);
    // The sun's angular size and the slots' PCSS scales: the penumbrae
    // the shader widens the PCF windows to. Slot i's four scales ride
    // its layer base, i * kDirectionalShadowCascades, like the matrix
    // block above; a light the pass never rendered reads zero and keeps
    // the fixed window.
    glUniform1f(sunAngularSizeUniform_, SunAngularSize(scene));
    std::array<float, static_cast<std::size_t>(kDirectionalShadowSlots) *
                          static_cast<std::size_t>(kDirectionalShadowCascades)>
        texelsPerDepth{};
    for (std::size_t slot = 0;
         slot < static_cast<std::size_t>(kDirectionalShadowSlots); ++slot) {
        const std::array<float, kDirectionalShadowCascades> ratios =
            shadows.GetDirectionalTexelsPerDepth(slot);
        for (std::size_t cascade = 0;
             cascade < kDirectionalShadowCascades; ++cascade) {
            texelsPerDepth[slot * kDirectionalShadowCascades + cascade] =
                ratios[cascade];
        }
    }
    glUniform1fv(cascadeTexelsPerDepthUniform_,
                 static_cast<GLsizei>(texelsPerDepth.size()),
                 texelsPerDepth.data());
    RefreshMapFlags(directionalMapFlags_, scene.directionalLights.size(),
                    [&shadows](std::size_t index) {
                        return shadows.GetDirectionalMap(index, 0) != 0;
                    });
    RefreshMapFlags(spotMapFlags_, scene.spotLights.size(),
                    [&shadows](std::size_t index) {
                        return shadows.GetSpotMap(index) != 0;
                    });
    RefreshMapFlags(pointMapFlags_, scene.pointLights.size(),
                    [&shadows](std::size_t index) {
                        return shadows.GetPointCubeMap(index) != 0;
                    });
    if (!directionalOverflowLogged_ &&
        CastsBeyondSlots(scene.directionalLights, directionalMapFlags_,
                         kDirectionalShadowSlots)) {
        spdlog::warn(
            "The forward shadow array shadows {} directional lights; "
            "further directional lights light in full, unshadowed",
            kDirectionalShadowSlots);
        directionalOverflowLogged_ = true;
    }
    if (!spotOverflowLogged_ &&
        CastsBeyondSlots(scene.spotLights, spotMapFlags_, kSpotShadowSlots)) {
        spdlog::warn(
            "The forward shadow array holds {} spot shadow maps; further "
            "spot lights light in full, unshadowed",
            kSpotShadowSlots);
        spotOverflowLogged_ = true;
    }
    if (!pointOverflowLogged_ &&
        CastsBeyondSlots(scene.pointLights, pointMapFlags_,
                         kPointShadowSlots)) {
        spdlog::warn(
            "The forward shadow array holds {} point shadow cubes; further "
            "point lights light in full, unshadowed",
            kPointShadowSlots);
        pointOverflowLogged_ = true;
    }
    const ForwardShadowState shadowState{
        .layout =
            {
                .directionalSlots = kDirectionalShadowSlots,
                .spotSlots = kSpotShadowSlots,
                .pointSlots = kPointShadowSlots,
            },
        .directionalMaps = directionalMapFlags_,
        .spotMaps = spotMapFlags_,
        .pointMaps = pointMapFlags_,
    };
    const std::vector<ForwardLightData> lights = GatherForwardLights(
        scene.directionalLights, scene.pointLights, scene.spotLights,
        shadowState);
    lightBuffer_.Upload(lights);
    glUniform1i(lightCountUniform_, static_cast<GLint>(lights.size()));
    UpdateShadowArray(shadows);
}

void ForwardPipeline::UpdateShadowArray(const ShadowPass& shadows) {
    const GLsizei resolution = shadows.GetResolution();
    glActiveTexture(GL_TEXTURE0 + kShadowTextureUnit);
    if (shadowArray_ == 0 || resolution != shadowArrayResolution_) {
        if (shadowArray_ != 0) {
            glDeleteTextures(1, &shadowArray_);
        }
        glGenTextures(1, &shadowArray_);
        glBindTexture(GL_TEXTURE_2D_ARRAY, shadowArray_);
        // The parameters ShadowMapFBO gives its 2D maps, so a layer tap
        // behaves like a 2D map tap.
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER,
                        GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER,
                        GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S,
                        GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T,
                        GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_R,
                        GL_CLAMP_TO_EDGE);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24,
                       resolution, resolution, ShadowArrayDepth());
        // Every layer starts at depth 1.0 — nothing occludes, nothing
        // reads uninitialized depth. glClearTexImage rejects the
        // depth-component pair on current drivers, so each layer takes one
        // upload of the maximum 24-bit value: depth 1.0 to the comparisons.
        std::vector<std::uint32_t> unoccluded(
            static_cast<std::size_t>(resolution) *
                static_cast<std::size_t>(resolution),
            0xFFFFFFU);
        for (std::size_t layer = 0;
             layer < static_cast<std::size_t>(ShadowArrayDepth()); ++layer) {
            glTextureSubImage3D(shadowArray_, 0, 0, 0,
                                static_cast<GLint>(layer), resolution,
                                resolution, 1, GL_DEPTH_COMPONENT,
                                GL_UNSIGNED_INT, unoccluded.data());
        }
        shadowArrayResolution_ = resolution;
    } else {
        glBindTexture(GL_TEXTURE_2D_ARRAY, shadowArray_);
    }
    // The copies run against the named textures directly: a cube face is
    // picked by its zero-based index in srcZ and lands in its layer's
    // corner at the cube's own face edge; the rest of each point layer
    // stays at the depth-1.0 initialization.
    for (std::size_t index = 0;
         index < static_cast<std::size_t>(kDirectionalShadowSlots); ++index) {
        // Every cascade of the light rides its own layer, laid out like
        // GatherForwardLights' bases: the light's first cascade at
        // index * kDirectionalShadowCascades.
        for (std::size_t cascade = 0;
             cascade < kDirectionalShadowCascades; ++cascade) {
            const GLuint map = shadows.GetDirectionalMap(index, cascade);
            if (map == 0) {
                continue;
            }
            glCopyImageSubData(map, GL_TEXTURE_2D, 0, 0, 0, 0, shadowArray_,
                               GL_TEXTURE_2D_ARRAY, 0, 0, 0,
                               static_cast<GLint>(index *
                                                      kDirectionalShadowCascades +
                                                  cascade),
                               resolution, resolution, 1);
        }
    }
    for (std::size_t index = 0;
         index < static_cast<std::size_t>(kSpotShadowSlots); ++index) {
        const GLuint map = shadows.GetSpotMap(index);
        if (map == 0) {
            continue;
        }
        glCopyImageSubData(map, GL_TEXTURE_2D, 0, 0, 0, 0, shadowArray_,
                           GL_TEXTURE_2D_ARRAY, 0, 0, 0,
                           static_cast<GLint>(
                               static_cast<std::size_t>(kDirectionalShadowSlots) *
                                   kDirectionalShadowCascades +
                               index),
                           resolution, resolution, 1);
    }
    for (std::size_t index = 0;
         index < static_cast<std::size_t>(kPointShadowSlots); ++index) {
        const GLuint cube = shadows.GetPointCubeMap(index);
        if (cube == 0) {
            continue;
        }
        // The cube's faces keep their own default edge, not this pass's
        // resolution.
        const GLsizei faceEdge = CubeShadowMapFBO::kDefaultResolution;
        const std::size_t layerBase =
            static_cast<std::size_t>(kDirectionalShadowSlots) *
                kDirectionalShadowCascades +
            static_cast<std::size_t>(kSpotShadowSlots) +
            kCubeFaceCount * index;
        for (std::size_t face = 0; face < kCubeFaceCount; ++face) {
            glCopyImageSubData(cube, GL_TEXTURE_CUBE_MAP, 0, 0, 0,
                               static_cast<GLint>(face), shadowArray_,
                               GL_TEXTURE_2D_ARRAY, 0, 0, 0,
                               static_cast<GLint>(layerBase + face), faceEdge,
                               faceEdge, 1);
        }
    }
    // The face's share of the array's cross-section: the shader scales a
    // cube face's image coordinates by it, so the PCF step stays one array
    // texel.
    glUniform1f(shadowFaceScaleUniform_,
                static_cast<float>(CubeShadowMapFBO::kDefaultResolution) /
                    static_cast<float>(shadowArrayResolution_));
    // The shader reads an entry only under its light's shadow flag, so the
    // identities past a kind's casters are never sampled. The directional
    // block runs like the array's layers: light i's cascades at
    // [i * kDirectionalShadowCascades, ...), so the shader indexes them
    // with its light's layer base.
    std::array<glm::mat4,
               static_cast<std::size_t>(kDirectionalShadowSlots) *
                   kDirectionalShadowCascades>
        dirMatrices{};
    for (std::size_t entry = 0; entry < dirMatrices.size(); ++entry) {
        dirMatrices[entry] =
            shadows.GetDirectionalMatrix(entry / kDirectionalShadowCascades,
                                         entry % kDirectionalShadowCascades);
    }
    glUniformMatrix4fv(forwardDirLightVPUniform_,
                       static_cast<GLsizei>(dirMatrices.size()), GL_FALSE,
                       glm::value_ptr(dirMatrices.front()));
    std::array<glm::mat4, static_cast<std::size_t>(kSpotShadowSlots)>
        spotMatrices{};
    for (std::size_t index = 0; index < spotMatrices.size(); ++index) {
        spotMatrices[index] = shadows.GetSpotMatrix(index);
    }
    glUniformMatrix4fv(forwardSpotLightVPUniform_,
                       static_cast<GLsizei>(spotMatrices.size()), GL_FALSE,
                       glm::value_ptr(spotMatrices.front()));
    std::array<glm::mat4,
               kCubeFaceCount * static_cast<std::size_t>(kPointShadowSlots)>
        cubeMatrices{};
    for (std::size_t slot = 0;
         slot < static_cast<std::size_t>(kPointShadowSlots); ++slot) {
        const std::array<glm::mat4, kCubeFaceCount> faces =
            shadows.GetPointCubeMatrices(slot);
        for (std::size_t face = 0; face < faces.size(); ++face) {
            cubeMatrices[kCubeFaceCount * slot + face] = faces[face];
        }
    }
    glUniformMatrix4fv(forwardCubeLightVPUniform_,
                       static_cast<GLsizei>(cubeMatrices.size()), GL_FALSE,
                       glm::value_ptr(cubeMatrices.front()));
    // Back to unit 0: every binding in the codebase states its unit.
    glActiveTexture(GL_TEXTURE0);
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
