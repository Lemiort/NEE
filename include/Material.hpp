#ifndef MATERIAL_H
#define MATERIAL_H
#include <glad/gl.h>

#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Shader.hpp"
#include "Texture.hpp"

class DeferredPipeline;

class Material {
public:
    // Fixed texture units: base color, normal, metallic-roughness, shadow,
    // occlusion; custom textures start after them.
    static constexpr GLuint kOcclusionTextureUnit = 4;
    static constexpr GLuint kFirstCustomTextureUnit = 5;

    explicit Material(gsl_lite::not_null<std::shared_ptr<Shader>> shader);
    virtual ~Material();
    void Use(float drawOpacity = 1.0F) const;
    void UseWithShader(Shader& shader, float drawOpacity = 1.0F) const;
    // The glTF 2.0 metallic-roughness material. The base color texture is
    // sRGB color (load it with ColorSpace::Srgb); the others are linear data.
    // Each texture is multiplied by its factor; by default the textures are
    // a checker, a flat normal and white, and the factors make a white
    // dielectric of roughness 0.5.
    void SetBaseColorTexture(std::shared_ptr<Texture2D> _colorMap);
    // The base color texture, as SetBaseColorTexture set it; null when
    // none was set.
    [[nodiscard]] std::shared_ptr<Texture2D> GetBaseColorTexture() const {
        return colorMap;
    }
    // Linear RGBA multiplier of the base color texture; alpha is unused.
    void SetBaseColor(const glm::vec4& color);
    // glTF layout: roughness in the green channel, metallic in the blue one.
    void SetMetallicRoughnessTexture(
        std::shared_ptr<Texture2D> _metallicRoughnessMap);
    [[nodiscard]] std::shared_ptr<Texture2D> GetMetallicRoughnessTexture()
        const {
        return metallicRoughnessMap;
    }
    void SetMetallic(float metallic);
    void SetRoughness(float roughness);
    // Ambient occlusion in the red channel; it dims sky light, not lamps.
    void SetOcclusionTexture(std::shared_ptr<Texture2D> _occlusionMap);
    [[nodiscard]] std::shared_ptr<Texture2D> GetOcclusionTexture() const {
        return occlusionMap;
    }
    void SetNormalTexture(std::shared_ptr<Texture2D> _normalMap);
    void SetShadowTexture(std::shared_ptr<Texture2D> _shadowMap);
    [[nodiscard]] const glm::vec4& GetBaseColor() const noexcept {
        return baseColor_;
    }
    [[nodiscard]] float GetMetallic() const noexcept { return metallic_; }
    [[nodiscard]] float GetRoughness() const noexcept { return roughness_; }
    // Custom texture units, from kFirstCustomTextureUnit up to the emissive
    // unit, borrow handles; their owners must outlive use. Any other unit
    // throws std::out_of_range.
    void SetTexture(const std::shared_ptr<Texture2D>& _map, GLuint num);
    void SetTexture(GLuint _map, GLuint num);
    // Light the surface gives off by itself, added to the lit color whatever
    // the scene's lights are: the emissive texture times the emissive color.
    // The texture says where the surface glows and the color how strongly:
    // each of its components is the channel's luminance in nits. By default
    // the texture is white and the color black, so nothing glows; a color
    // alone makes the whole surface glow.
    void SetEmissiveColor(const glm::vec3& color) { emissiveColor_ = color; }
    [[nodiscard]] const glm::vec3& GetEmissiveColor() const noexcept {
        return emissiveColor_;
    }
    void SetEmissiveTexture(std::shared_ptr<Texture2D> _emissiveMap);
    [[nodiscard]] std::shared_ptr<Texture2D> GetEmissiveTexture() const {
        return emissiveMap;
    }
    // The emissive texture takes the last texture unit, so custom units
    // (SetTexture) run from kFirstCustomTextureUnit up to, but not
    // including, this one.
    [[nodiscard]] GLuint GetEmissiveTextureUnit() const noexcept {
        return static_cast<GLuint>(max_texture_units - 1);
    }
    [[nodiscard]] std::shared_ptr<Shader> GetShader() const {
        return shaderProgram;
    }
    // The shader the deferred geometry pass draws this material's meshes and
    // batches with, in place of the pass's own; null, the default, keeps the
    // pass's. It reads what DSGeometryPass.vsh reads (the vertex attributes,
    // gVC, the instance matrices) and writes the same G-buffer outputs; the
    // pass also sets its cameraPosition. Batches are drawn only if it has
    // the instanceWorld, instanceRotation and instanced inputs, and skinned
    // meshes are posed only if it uses shaders/skinning.glsl. Instance groups
    // are drawn only if it takes its matrices from shaders/instancing.glsl. The
    // forward pipeline ignores it.
    void SetGeometryPassShader(std::shared_ptr<Shader> shader) {
        geometryPassShader_ = std::move(shader);
    }
    [[nodiscard]] const std::shared_ptr<Shader>& GetGeometryPassShader()
        const noexcept {
        return geometryPassShader_;
    }
    // A vec4 uniform of this name, set on whichever shader draws the material
    // (its own, a pass's, or its geometry-pass shader); a shader without it
    // ignores it. Setting a name again replaces its value; a name left unset
    // keeps the shader's default, whatever other materials set.
    void SetVector(const std::string& name, const glm::vec4& value);

protected:
    void BindTextures() const;
    void SetMaterialFactors();
    void CheckCustomTextureUnit(GLuint num) const;
    gsl_lite::not_null<std::shared_ptr<Shader>> shaderProgram;
    std::shared_ptr<Texture2D> colorMap, normalMap, metallicRoughnessMap;
    std::shared_ptr<Texture2D> shadowMap;
    std::shared_ptr<Texture2D> occlusionMap;
    std::shared_ptr<Texture2D> emissiveMap;
    GLint colTexID{}, normSamplerID{};
    GLuint texBufferID{}, normBufferID{};
    GLint metalRoughSamplerID{};
    GLint occlusionSamplerID{};
    std::vector<GLint> abstractSamplersID;
    GLint shadowSamplerID{};
    GLint opacityID{-1};
    GLint emissiveID{-1};
    GLint emissiveSamplerID{-1};
    glm::vec3 emissiveColor_{0.0F};
    GLint max_texture_units{};
    std::vector<GLuint> texturesID;
    std::shared_ptr<Shader> geometryPassShader_;
    std::vector<std::pair<std::string, glm::vec4>> vectors_;
    glm::vec4 baseColor_{1.0F};
    float metallic_{0.0F};
    float roughness_{0.5F};

private:
    // The maps every material starts with. Each material keeps them all alive,
    // even the ones it replaced, so the next one need not read them again.
    struct DefaultTextures;
    [[nodiscard]] static std::shared_ptr<const DefaultTextures>
    SharedDefaultTextures();
    std::shared_ptr<const DefaultTextures> defaultTextures_;

    // The deferred pipeline hands its G-buffer to the light materials at
    // units 4 and up, unit 4 included: light shaders have no occlusion map,
    // so the position texture takes that unit.
    friend class DeferredPipeline;
    void SetGBufferTexture(GLuint texture, GLuint num);
};

#endif  // MATERIAL_H
