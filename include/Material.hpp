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

class Material {
public:
    explicit Material(gsl_lite::not_null<std::shared_ptr<Shader>> shader);
    virtual ~Material();
    void Use(float drawOpacity = 1.0F) const;
    void UseWithShader(Shader& shader, float drawOpacity = 1.0F) const;
    void SetColorTexture(std::shared_ptr<Texture2D> _colorMap);
    void SetNormalTexture(std::shared_ptr<Texture2D> _normalMap);
    void SetSpecularTexture(std::shared_ptr<Texture2D> _specularMap);
    void SetShadowTexture(std::shared_ptr<Texture2D> _shadowMap);
    // Custom texture units borrow handles; their owners must outlive use.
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
    // The emissive texture takes the last texture unit, so custom units
    // (SetTexture) run from 4 up to, but not including, this one.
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
    // the instanceWorld, instanceRotation and instanced inputs. The forward
    // pipeline ignores it.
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
    gsl_lite::not_null<std::shared_ptr<Shader>> shaderProgram;
    std::shared_ptr<Texture2D> colorMap, normalMap, specularMap;
    std::shared_ptr<Texture2D> shadowMap;
    std::shared_ptr<Texture2D> emissiveMap;
    GLint colTexID{}, normSamplerID{};
    GLuint texBufferID{}, normBufferID{};
    GLuint specBufferID{};
    GLint specSamplerID{};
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
};

#endif  // MATERIAL_H
