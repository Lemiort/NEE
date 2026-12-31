#include "ShadowPass.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Bounds.hpp"
#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "RenderQueue.hpp"
#include "SceneView.hpp"
#include "Shader.hpp"

namespace {
// A light with zero color adds nothing; its map is not worth rendering.
bool EmitsLight(const Light& light) {
    return light.GetColor() != glm::vec3(0.0F);
}

}  // namespace

ShadowPass::ShadowPass(const ShadowSettings& settings) {
    SetSettings(settings);
    shader_ = std::make_unique<Shader>();
    shader_->AddShader(ReadShaderSource("shaders/shadowDepth.vsh"),
                       ShaderType::Vertex);
    shader_->AddShader(ReadShaderSource("shaders/shadowDepth.fsh"),
                       ShaderType::Fragment);
    shader_->Link();
    shader_->IgnoreMaterials();
    bindings_ = MeshShaderBindings::FromShader(*shader_);
}

ShadowPass::~ShadowPass() = default;

void ShadowPass::SetSettings(const ShadowSettings& settings) {
    GLint maxSize = 0;
    GLint maxCubeSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE, &maxCubeSize);
    const GLsizei resolution = std::clamp(settings.resolution, 1, maxSize);
    const GLsizei pointResolution = std::clamp(
        settings.pointResolution, 1, std::min(resolution, maxCubeSize));
    if (resolution != resolution_) {
        directionalMaps_.clear();
        spotMaps_.clear();
        resolution_ = resolution;
    }
    if (pointResolution != pointResolution_) {
        pointCubeMaps_.clear();
        pointResolution_ = pointResolution;
    }
}

void ShadowPass::Render(const SceneView& scene) {
    for (std::size_t index = 0;
         index < scene.directionalLights.size(); ++index) {
        const DirectionalLight& light = scene.directionalLights[index];
        if (!light.AreShadowsEnabled() || !EmitsLight(light) ||
            light.GetIlluminance().Get() <= 0.0F ||
            !HasUsableDirection(light.GetDirection())) {
            continue;
        }
        if (directionalMaps_.size() <= index) {
            directionalMaps_.resize(index + 1);
        }
        for (std::unique_ptr<ShadowMapFBO>& map : directionalMaps_[index]) {
            if (map == nullptr) {
                map = std::make_unique<ShadowMapFBO>(resolution_);
            }
        }
        if (directionalMatrices_.size() <= index) {
            directionalMatrices_.resize(
                index + 1, IdentityMatrices<kDirectionalShadowCascades>());
        }
        const std::array<glm::mat4, kDirectionalShadowCascades> matrices =
            DirectionalShadowCascadeMatrices(light, scene.camera, resolution_);
        directionalMatrices_[index] = matrices;
        for (std::size_t cascade = 0;
             cascade < kDirectionalShadowCascades; ++cascade) {
            // The two nearest cascades draw what the camera sees; the
            // farther two may draw one level simpler.
            RenderDepth(scene, matrices[cascade],
                        *directionalMaps_[index][cascade],
                        cascade < 2 ? 0U : 1U);
        }
    }
    for (std::size_t index = 0; index < scene.spotLights.size(); ++index) {
        const SpotLight& light = scene.spotLights[index];
        if (!light.AreShadowsEnabled() || !EmitsLight(light) ||
            light.GetIntensity().Get() <= 0.0F ||
            !HasUsableDirection(light.GetDirection())) {
            continue;
        }
        if (spotMaps_.size() <= index) {
            spotMaps_.resize(index + 1);
        }
        if (spotMaps_[index] == nullptr) {
            spotMaps_[index] = std::make_unique<ShadowMapFBO>(resolution_);
        }
        if (spotMatrices_.size() <= index) {
            spotMatrices_.resize(index + 1, glm::mat4{1.0F});
        }
        const glm::mat4 matrix = SpotLightShadowMatrix(light);
        spotMatrices_[index] = matrix;
        RenderDepth(scene, matrix, *spotMaps_[index]);
    }
    for (std::size_t index = 0; index < scene.pointLights.size(); ++index) {
        const PointLight& light = scene.pointLights[index];
        // No radius: no volume to contain a shadow map either.
        if (!light.AreShadowsEnabled() || !EmitsLight(light) ||
            light.GetIntensity().Get() <= 0.0F || light.GetRadius() <= 0.0F) {
            continue;
        }
        if (pointCubeMaps_.size() <= index) {
            pointCubeMaps_.resize(index + 1);
        }
        if (pointCubeMaps_[index] == nullptr) {
            pointCubeMaps_[index] =
                std::make_unique<CubeShadowMapFBO>(pointResolution_);
        }
        if (pointMatrices_.size() <= index) {
            pointMatrices_.resize(
                index + 1, IdentityMatrices<kCubeFaceCount>());
        }
        const std::array<glm::mat4, kCubeFaceCount> matrices =
            PointLightCubeMatrices(light.GetPosition(), kShadowNearClip,
                                   light.GetRadius());
        pointMatrices_[index] = matrices;
        for (std::size_t face = 0; face < matrices.size(); ++face) {
            RenderDepth(scene, matrices[face], *pointCubeMaps_[index],
                        CubeShadowMapFBO::kFaces[face]);
        }
    }
}

GLuint ShadowPass::GetDirectionalMap(std::size_t index,
                                     std::size_t cascade) const noexcept {
    return index < directionalMaps_.size() &&
                   cascade < kDirectionalShadowCascades &&
                   directionalMaps_[index][cascade] != nullptr
               ? directionalMaps_[index][cascade]->GetTexture()
               : 0;
}

GLuint ShadowPass::GetSpotMap(std::size_t index) const noexcept {
    return index < spotMaps_.size() && spotMaps_[index] != nullptr
               ? spotMaps_[index]->GetTexture()
               : 0;
}

GLuint ShadowPass::GetPointCubeMap(std::size_t index) const noexcept {
    return index < pointCubeMaps_.size() && pointCubeMaps_[index] != nullptr
               ? pointCubeMaps_[index]->GetTexture()
               : 0;
}

glm::mat4 ShadowPass::GetDirectionalMatrix(std::size_t index,
                                           std::size_t cascade) const noexcept {
    return index < directionalMatrices_.size() &&
                   cascade < kDirectionalShadowCascades
               ? directionalMatrices_[index][cascade]
               : glm::mat4{1.0F};
}

glm::mat4 ShadowPass::GetSpotMatrix(std::size_t index) const noexcept {
    return index < spotMatrices_.size() ? spotMatrices_[index]
                                        : glm::mat4{1.0F};
}

std::array<glm::mat4, kCubeFaceCount> ShadowPass::GetPointCubeMatrices(
    std::size_t index) const noexcept {
    return index < pointMatrices_.size() ? pointMatrices_[index]
                                         : IdentityMatrices<kCubeFaceCount>();
}

DirectionalShadow ShadowPass::GetDirectionalShadow(
    std::size_t index) const noexcept {
    DirectionalShadow shadow;
    for (std::size_t cascade = 0; cascade < kDirectionalShadowCascades;
         ++cascade) {
        shadow.maps[cascade] = GetDirectionalMap(index, cascade);
        shadow.matrices[cascade] = GetDirectionalMatrix(index, cascade);
    }
    return shadow;
}

SpotShadow ShadowPass::GetSpotShadow(std::size_t index) const noexcept {
    SpotShadow shadow;
    shadow.map = GetSpotMap(index);
    shadow.matrix = GetSpotMatrix(index);
    return shadow;
}

PointShadow ShadowPass::GetPointShadow(std::size_t index) const noexcept {
    PointShadow shadow;
    shadow.map = GetPointCubeMap(index);
    shadow.matrices = GetPointCubeMatrices(index);
    return shadow;
}

void ShadowPass::RenderDepth(const SceneView& scene,
                             const glm::mat4& lightViewProjection,
                             const ShadowMapFBO& map, std::size_t simplerBy) {
    map.BindForWriting();
    glViewport(0, 0, resolution_, resolution_);
    RenderDepthScene(scene, lightViewProjection, simplerBy);
}

void ShadowPass::RenderDepth(const SceneView& scene,
                             const glm::mat4& lightViewProjection,
                             const CubeShadowMapFBO& map, GLenum face,
                             std::size_t simplerBy) {
    map.BindForWriting(face);
    // The viewport follows the face's own resolution, not this pass's.
    const GLsizei faceResolution = map.GetResolution();
    glViewport(0, 0, faceResolution, faceResolution);
    RenderDepthScene(scene, lightViewProjection, simplerBy);
}

void ShadowPass::RenderDepthScene(const SceneView& scene,
                                  const glm::mat4& lightViewProjection,
                                  std::size_t simplerBy) {
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
    // The map's contents depend on the culling state: geometry straddling
    // the light's near plane loses its light-facing faces to the clip, and
    // unculled back faces then rasterize in their place at depths closer
    // to the light, shadowing pixels they should not reach. The pass sets
    // the state it needs instead of inheriting whatever ran before it.
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glClear(GL_DEPTH_BUFFER_BIT);

    shader_->Use();
    glUniformMatrix4fv(shader_->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(lightViewProjection));
    // Cull against the light's own view volume.
    const Frustum frustum = Frustum::FromViewProjection(lightViewProjection);
    // The level follows the camera's view, not the light's: a shadow is seen
    // where the object is on screen. It may stray twice as far, which the
    // soft edges of shadows hide.
    LodSettings lod =
        LodSettings::FromCamera(scene.camera, 2.0F * scene.lodPixelError);
    lod.simplerBy = simplerBy;
    instanceRenderer_.Render(scene.queue.GetDepthMeshes(), bindings_, frustum,
                             lod, shader_.get());
    MeshInstanceRenderer::RenderBatches(scene.queue.GetOpaqueBatches(),
                                        bindings_, frustum, lod, shader_.get());
    instanceRenderer_.RenderGroups(
        scene.queue.GetInstances(), frustum, lod,
        [this](const Material&) { return GroupShader{*shader_, bindings_}; },
        DrawNothing{});

    // Leave depth state off; the next pass sets up its own.
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
}
