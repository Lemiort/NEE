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
#include "Shader.hpp"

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
    // shaders/DSDirectionalLight.vsh with shaders/DSAmbient.fsh: adds the
    // post-process's ambient light (the sky's) to every surface. Null leaves
    // the ambient light out.
    std::shared_ptr<Shader> ambientShader{};
};

class DeferredPipeline {
public:
    explicit DeferredPipeline(DeferredPipelineResources resources);
    void Render(const SceneView& scene, ForwardPipeline& transparentPipeline);
    void RenderDebug(const SceneView& scene, GBufferDebugView view);
    // What the last frame's geometry pass drew and culled.
    [[nodiscard]] const RenderStatistics& GetStatistics() const noexcept {
        return statistics_;
    }

private:
    void GeometryPass(const SceneView& scene);
    void StencilPass(const Mesh& volume, const Transform& transform,
                     const Camera& camera);
    void PointLightPass(const PointLight& light, const Transform& volume,
                        const Camera& camera);
    void SpotLightPass(const SpotLight& light, const Transform& volume,
                       const Camera& camera);
    void DirectionalLightPass(const DirectionalLight& light,
                              const Camera& camera);
    void AmbientPass(const Camera& camera);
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
    RenderStatistics statistics_;
    VertexArray fullscreenVertexArray_;
    std::shared_ptr<Shader> ambientShader_;
    std::shared_ptr<Material> ambientMaterial_;
};

#endif  // DEFERRED_PIPELINE_HPP_INCLUDED
