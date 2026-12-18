#ifndef SHADOW_PASS_HPP_INCLUDED
#define SHADOW_PASS_HPP_INCLUDED

#include <array>
#include <cstddef>

#include <glm/ext/matrix_float4x4.hpp>
#include <glad/gl.h>

#include <memory>
#include <vector>

#include "CubeShadowMapFBO.hpp"
#include "LightShadowMatrices.hpp"
#include "Mesh.hpp"
#include "MeshInstanceRenderer.hpp"
#include "ShadowMapFBO.hpp"

class SceneView;
class Shader;

// One light's shadow data, bundled for the per-light passes that already
// hold the light: its depth textures (0 until the light has cast) and the
// world-to-light clip matrices that project the scene into them (identity
// until it has cast). The directional light's arrays run its cascades,
// nearest first; the point light's six face matrices run +X, -X, +Y, -Y,
// +Z, -Z.
struct DirectionalShadow {
    std::array<GLuint, kDirectionalShadowCascades> maps{};
    std::array<glm::mat4, kDirectionalShadowCascades> matrices{};
    // Per-cascade PCSS scale (LightShadowMatrices.hpp), zero until the
    // light has cast.
    std::array<float, kDirectionalShadowCascades> texelsPerDepth{};
};
struct SpotShadow {
    GLuint map{0};
    glm::mat4 matrix{1.0F};
};
struct PointShadow {
    GLuint map{0};
    std::array<glm::mat4, kCubeFaceCount> matrices{};
};

// Renders the opaque scene's depth once per shadow-casting light into a
// depth-only map the light's later pass samples. Owns its maps per light,
// keyed by the light's index within its kind: a 2D map per cascade for
// directional lights, one 2D map for spot lights, a cube map for point
// lights. A light that stops casting leaves its last maps and matrices in
// place. Construct while an OpenGL context is current.
class ShadowPass {
public:
    // Edge length in texels of every 2D map; cube maps keep their own face
    // edge.
    explicit ShadowPass(GLsizei resolution = ShadowMapFBO::kDefaultResolution);
    ~ShadowPass();
    ShadowPass(const ShadowPass&) = delete;
    ShadowPass& operator=(const ShadowPass&) = delete;
    ShadowPass(ShadowPass&&) = delete;
    ShadowPass& operator=(ShadowPass&&) = delete;

    // Renders depth for every casting light: shadows enabled, a non-zero
    // color, positive intensity and a usable aim.
    void Render(const SceneView& scene);

    // Light `index`'s cascade `cascade` depth texture, 0 until that light
    // has cast.
    [[nodiscard]] GLuint GetDirectionalMap(std::size_t index,
                                           std::size_t cascade) const noexcept;
    [[nodiscard]] GLuint GetSpotMap(std::size_t index) const noexcept;
    [[nodiscard]] GLuint GetPointCubeMap(std::size_t index) const noexcept;
    // Light `index`'s cascade `cascade` world-to-light clip matrix,
    // identity until it has cast.
    [[nodiscard]] glm::mat4 GetDirectionalMatrix(std::size_t index,
                                                 std::size_t cascade) const noexcept;
    // Light `index`'s per-cascade PCSS scale, zeros until it has cast.
    [[nodiscard]] std::array<float, kDirectionalShadowCascades>
    GetDirectionalTexelsPerDepth(std::size_t index) const noexcept;
    [[nodiscard]] glm::mat4 GetSpotMatrix(std::size_t index) const noexcept;
    [[nodiscard]] std::array<glm::mat4, kCubeFaceCount> GetPointCubeMatrices(
        std::size_t index) const noexcept;
    // The same data as one bundle, still keyed by the light's index.
    [[nodiscard]] DirectionalShadow GetDirectionalShadow(
        std::size_t index) const noexcept;
    [[nodiscard]] SpotShadow GetSpotShadow(std::size_t index) const noexcept;
    [[nodiscard]] PointShadow GetPointShadow(std::size_t index) const noexcept;
    [[nodiscard]] GLsizei GetResolution() const noexcept {
        return resolution_;
    }

private:
    void RenderDepth(const SceneView& scene,
                     const glm::mat4& lightViewProjection,
                     const ShadowMapFBO& map);
    void RenderDepth(const SceneView& scene,
                     const glm::mat4& lightViewProjection,
                     const CubeShadowMapFBO& map,
                     GLenum face);
    // Draws the opaque geometry with the depth shader; the caller has bound
    // the target and set the viewport.
    void RenderDepthScene(const SceneView& scene,
                          const glm::mat4& lightViewProjection);

    GLsizei resolution_{};
    std::unique_ptr<Shader> shader_;
    MeshShaderBindings bindings_{};
    MeshInstanceRenderer instanceRenderer_;
    // Per light, one map per cascade, keyed like the matrices below.
    std::vector<std::array<std::unique_ptr<ShadowMapFBO>,
                           kDirectionalShadowCascades>>
        directionalMaps_;
    // Each map's world-to-light matrix per cascade, keyed like the maps.
    std::vector<std::array<glm::mat4, kDirectionalShadowCascades>>
        directionalMatrices_;
    // Each cascade's PCSS scale, keyed like the maps.
    std::vector<std::array<float, kDirectionalShadowCascades>>
        directionalTexelsPerDepth_;
    std::vector<std::unique_ptr<ShadowMapFBO>> spotMaps_;
    std::vector<glm::mat4> spotMatrices_;
    std::vector<std::unique_ptr<CubeShadowMapFBO>> pointCubeMaps_;
    std::vector<std::array<glm::mat4, kCubeFaceCount>> pointMatrices_;
};

#endif  // SHADOW_PASS_HPP_INCLUDED
