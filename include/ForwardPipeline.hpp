#ifndef FORWARD_PIPELINE_HPP_INCLUDED
#define FORWARD_PIPELINE_HPP_INCLUDED

#include <glad/gl.h>

#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <span>

#include "Camera.hpp"
#include "ForwardLightBuffer.hpp"
#include "Light.hpp"
#include "Mesh.hpp"
#include "MeshInstanceRenderer.hpp"
#include "RenderQueue.hpp"
#include "RenderStatistics.hpp"
#include "SceneView.hpp"
#include "Shader.hpp"
#include "SkyLighting.hpp"
#include "Skybox.hpp"

class GBuffer;
class PostProcess;

class ForwardPipeline {
public:
    explicit ForwardPipeline(
        gsl_lite::not_null<std::shared_ptr<Shader>> meshShader);
    // Lights the scene into `target`'s light texture, using its depth
    // buffer, then lets `postProcess` add the sky and present the frame, as
    // the deferred pipeline does.
    void Render(const SceneView& scene, GBuffer& target,
                PostProcess& postProcess);
    // The transparent meshes and billboards, lit by the scene's lights and
    // the ambient light (PostProcess::GetAmbient).
    void RenderTransparent(const SceneView& scene,
                           const SkyIrradiance& ambient);
    // What the last Render drew and culled of the opaque meshes and batches.
    [[nodiscard]] const RenderStatistics& GetStatistics() const noexcept {
        return statistics_;
    }

private:
    void PrepareLighting(const SceneView& scene, const SkyIrradiance& ambient);
    void RenderMeshes(std::span<const MeshRenderCommand> commands,
                      bool applyOpacity);
    void RenderTransparentObjects(const SceneView& scene);

    gsl_lite::not_null<std::shared_ptr<Shader>> meshShader_;
    MeshShaderBindings meshBindings_;
    MeshInstanceRenderer instanceRenderer_;
    RenderStatistics statistics_;
    GLint cameraViewProjectionUniform_{};
    GLint cameraPositionUniform_{};
    GLint lightCountUniform_{};
    GLint exposureScaleUniform_{};
    GLint skyIrradianceUniform_{};
    ForwardLightBuffer lightBuffer_;
};

#endif  // FORWARD_PIPELINE_HPP_INCLUDED
