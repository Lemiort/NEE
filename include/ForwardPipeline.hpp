#ifndef FORWARD_PIPELINE_HPP_INCLUDED
#define FORWARD_PIPELINE_HPP_INCLUDED

#include <glad/gl.h>

#include <cstdint>
#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <span>
#include <vector>

#include "Camera.hpp"
#include "ForwardLightBuffer.hpp"
#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "Mesh.hpp"
#include "MeshInstanceRenderer.hpp"
#include "RenderQueue.hpp"
#include "RenderStatistics.hpp"
#include "SceneView.hpp"
#include "Shader.hpp"
#include "ShadowPass.hpp"
#include "Skybox.hpp"

class GBuffer;
class PostProcess;

class ForwardPipeline {
public:
    // The forward shadow array's per-kind slot caps (docs/shadows-plan.md,
    // subtask 6): unit 3 is the only texture unit that survives Material's
    // per-draw rebinding, so the forward shader folds every casting
    // light's map into one GL_TEXTURE_2D_ARRAY — every directional slot's
    // cascades, then spot, then six per point light. Lights past a cap
    // render unshadowed (warned once per kind). The shader's
    // kForward*ShadowSlots constants mirror these, and
    // kForwardDirShadowCascades the engine's cascade count.
    static constexpr int kDirectionalShadowSlots = 2;
    static constexpr int kSpotShadowSlots = 2;
    static constexpr int kPointShadowSlots = 2;

    // The array's layer count under the layout GatherForwardLights
    // assigns: every directional slot's cascades, then the spot maps,
    // then six layers per point slot.
    [[nodiscard]] static constexpr GLsizei ShadowArrayDepth() {
        return static_cast<GLsizei>(
            kDirectionalShadowSlots *
                    static_cast<int>(kDirectionalShadowCascades) +
            kSpotShadowSlots + static_cast<int>(kCubeFaceCount) *
                                   kPointShadowSlots);
    }

    explicit ForwardPipeline(
        gsl_lite::not_null<std::shared_ptr<Shader>> meshShader);
    ~ForwardPipeline();
    ForwardPipeline(const ForwardPipeline&) = delete;
    ForwardPipeline& operator=(const ForwardPipeline&) = delete;
    ForwardPipeline(ForwardPipeline&&) = delete;
    ForwardPipeline& operator=(ForwardPipeline&&) = delete;
    // Lights the scene into `target`'s light texture, using its depth
    // buffer, then lets `postProcess` add the sky and present the frame, as
    // the deferred pipeline does. Standalone, this pipeline owns its shadow
    // maps: it renders them before lighting, so the forward array is never
    // a frame behind.
    void Render(const SceneView& scene, GBuffer& target,
                PostProcess& postProcess);
    // The transparent meshes and billboards, lit by the scene's lights.
    // `shadows` holds the frame's shadow maps: the caller's ShadowPass on
    // the deferred path, this pipeline's own on the standalone one.
    void RenderTransparent(const SceneView& scene, const ShadowPass& shadows);
    // Only for the maps the standalone Render owns; RenderTransparent takes
    // the caller's.
    void SetShadows(const ShadowSettings& settings);
    // What the last Render drew and culled of the opaque meshes and batches.
    [[nodiscard]] const RenderStatistics& GetStatistics() const noexcept {
        return statistics_;
    }

private:
    void PrepareLighting(const SceneView& scene, const ShadowPass& shadows);
    void RenderMeshes(std::span<const MeshRenderCommand> commands,
                      bool applyOpacity);
    void RenderTransparentObjects(const SceneView& scene);
    // The ShadowPass standalone Render owns, created on first use: it
    // compiles its depth shader, so it must wait for a current context.
    ShadowPass& EnsureShadowPass();
    // Creates or recreates the shadow array at the pass's resolution,
    // refreshes its layers from `shadows`' maps and binds it to the
    // shader's shadow sampler unit.
    void UpdateShadowArray(const ShadowPass& shadows);

    gsl_lite::not_null<std::shared_ptr<Shader>> meshShader_;
    MeshShaderBindings meshBindings_;
    MeshInstanceRenderer instanceRenderer_;
    RenderStatistics statistics_;
    GLint cameraViewProjectionUniform_{};
    GLint cameraPositionUniform_{};
    GLint cameraForwardUniform_{};
    GLint shadowSplitsUniform_{};
    GLint lightCountUniform_{};
    GLint exposureScaleUniform_{};
    GLint shadowTexSamplerUniform_{};
    GLint forwardDirLightVPUniform_{};
    GLint forwardSpotLightVPUniform_{};
    GLint forwardCubeLightVPUniform_{};
    GLint shadowFaceScaleUniform_{};
    ForwardLightBuffer lightBuffer_;
    // The frame's shadow-map availability per kind, indexed like
    // ShadowPass's per-kind keys; GatherForwardLights reads them as spans.
    std::vector<std::uint8_t> directionalMapFlags_;
    std::vector<std::uint8_t> spotMapFlags_;
    std::vector<std::uint8_t> pointMapFlags_;
    bool directionalOverflowLogged_{};
    bool spotOverflowLogged_{};
    bool pointOverflowLogged_{};
    // The forward shadow array: one GL_TEXTURE_2D_ARRAY of
    // GL_DEPTH_COMPONENT24 layers holding the frame's shadow maps, created
    // lazily at the shadow pass's 2D resolution (UpdateShadowArray's
    // layout).
    GLuint shadowArray_{};
    GLsizei shadowArrayResolution_{};
    GLsizei shadowArrayFaceEdge_{};
    ShadowSettings shadowSettings_;
    std::unique_ptr<ShadowPass> ownShadowPass_;
};

#endif  // FORWARD_PIPELINE_HPP_INCLUDED
