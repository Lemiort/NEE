#ifndef DEFERRED_PIPELINE_HPP_INCLUDED
#define DEFERRED_PIPELINE_HPP_INCLUDED

#include <gsl-lite/gsl-lite.hpp>
#include <memory>

#include "GBuffer.hpp"
#include "GBufferDebugPass.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "MeshInstanceRenderer.hpp"
#include "PostProcess.hpp"
#include "RenderStatistics.hpp"
#include "SceneView.hpp"
#include "ScreenSpaceReflections.hpp"
#include "Shader.hpp"
#include "ShadowPass.hpp"

class Light;
class ForwardPipeline;

struct DeferredPipelineResources {
    gsl_lite::not_null<std::shared_ptr<GBuffer>> gBuffer;
    gsl_lite::not_null<std::shared_ptr<Shader>> geometryShader;
    gsl_lite::not_null<std::shared_ptr<Shader>> stencilShader;
    gsl_lite::not_null<std::shared_ptr<Shader>> pointLightShader;
    gsl_lite::not_null<std::shared_ptr<Shader>> spotLightShader;
    gsl_lite::not_null<std::shared_ptr<Shader>> directionalLightShader;
    // Sky, bloom and tone mapping; shared with the forward pipeline.
    gsl_lite::not_null<std::shared_ptr<PostProcess>> postProcess;
    gsl_lite::not_null<std::shared_ptr<Material>> stencilMaterial;
    gsl_lite::not_null<std::shared_ptr<Material>> pointLightMaterial;
    gsl_lite::not_null<std::shared_ptr<Material>> spotLightMaterial;
    gsl_lite::not_null<std::shared_ptr<Material>> directionalLightMaterial;
    // shaders/fullscreen.vsh with shaders/shadowDebug.fsh: the shadow debug
    // view's cascade-coloured scene pass. Null leaves the view out.
    std::shared_ptr<Shader> shadowDebugShader{};
    // shaders/fullscreen.vsh with shaders/DSScreenSpaceReflections.fsh for
    // the march and shaders/DSAddToLight.fsh for the fold: the screen-space
    // reflections; the pass needs both.
    std::shared_ptr<Shader> ssrMarchShader{};
    std::shared_ptr<Shader> ssrFoldShader{};
    // The temporal path's two optional shaders: shaders/DSTemporalReflections.fsh
    // reprojects, rejects and accumulates over the history, and
    // shaders/DSWriteHistory.fsh copies the blend target into the history
    // textures. Both or neither: with them wired the settings' temporal
    // toggle runs the temporal stages, without them the pass folds the
    // single-frame scratch as before.
    std::shared_ptr<Shader> ssrBlendShader{};
    std::shared_ptr<Shader> ssrHistoryWriteShader{};
};

class DeferredPipeline {
public:
    explicit DeferredPipeline(DeferredPipelineResources resources);
    void Render(const SceneView& scene, ForwardPipeline& transparentPipeline);
    void RenderDebug(const SceneView& scene, GBufferDebugView view);
    // The shadow debug view: the scene from the camera with pure lighting -
    // every cascade its own colour, shadows black - on the default
    // framebuffer.
    void RenderShadowDebug(const SceneView& scene);
    void SetScreenSpaceReflections(
        const ScreenSpaceReflectionSettings& settings) {
        ssrSettings_ = settings;
    }
    [[nodiscard]] const ScreenSpaceReflectionSettings&
    GetScreenSpaceReflections() const noexcept {
        return ssrSettings_;
    }
    // What the last frame's geometry pass drew and culled.
    [[nodiscard]] const RenderStatistics& GetStatistics() const noexcept {
        return statistics_;
    }

private:
    void GeometryPass(const SceneView& scene);
    void StencilPass(const Mesh& volume, const Transform& transform,
                     const Camera& camera);
    void PointLightPass(const PointLight& light, const Transform& volume,
                        const Camera& camera, const PointShadow& shadow);
    void SpotLightPass(const SpotLight& light, const Transform& volume,
                       const Camera& camera, const SpotShadow& shadow);
    void DirectionalLightPass(const DirectionalLight& light,
                              const Camera& camera,
                              const DirectionalShadow& shadow);
    void BindGBufferTextures(Material& material);

    gsl_lite::not_null<std::shared_ptr<GBuffer>> gBuffer_;
    gsl_lite::not_null<std::shared_ptr<Shader>> geometryShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> stencilShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> pointLightShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> spotLightShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> directionalLightShader_;
    gsl_lite::not_null<std::shared_ptr<PostProcess>> postProcess_;
    MeshShaderBindings geometryBindings_;
    MeshShaderBindings stencilBindings_;
    MeshShaderBindings pointLightBindings_;
    MeshShaderBindings spotLightBindings_;
    gsl_lite::not_null<std::shared_ptr<Material>> stencilMaterial_;
    gsl_lite::not_null<std::shared_ptr<Material>> pointLightMaterial_;
    gsl_lite::not_null<std::shared_ptr<Material>> spotLightMaterial_;
    gsl_lite::not_null<std::shared_ptr<Material>> directionalLightMaterial_;
    Mesh pointLightVolume_;
    Mesh spotLightVolume_;
    GBufferDebugPass debugPass_;
    MeshInstanceRenderer instanceRenderer_;
    // Depth maps the light passes sample, rendered before them each frame.
    ShadowPass shadowPass_;
    RenderStatistics statistics_;
    VertexArray fullscreenVertexArray_;
    std::shared_ptr<Shader> shadowDebugShader_;
    std::unique_ptr<ScreenSpaceReflections> ssrPass_;
    ScreenSpaceReflectionSettings ssrSettings_;
};

#endif  // DEFERRED_PIPELINE_HPP_INCLUDED
