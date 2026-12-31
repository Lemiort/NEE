#include "Material.hpp"

#include <glad/gl.h>

#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "Shader.hpp"
#include "Texture.hpp"
#include "Util.hpp"
#include "spdlog/spdlog.h"

namespace {
std::shared_ptr<Texture2D> LoadRequiredTexture(const std::string& path,
                                               ColorSpace colorSpace) {
    auto texture = std::make_shared<Texture2D>();
    if (!texture->Load(path, colorSpace)) {
        spdlog::error("Unable to load required material texture '{}'", path);
        throw std::runtime_error("Unable to load required material texture: " +
                                 path);
    }
    return texture;
}
}  // namespace

// The base color is a color image stored sRGB-encoded; normals and the white
// masks are linear data. White leaves the metallic-roughness, occlusion and
// emissive factors as they are.
struct Material::DefaultTextures {
    std::shared_ptr<Texture2D> checker =
        LoadRequiredTexture("textures/checker.tga", ColorSpace::Srgb);
    std::shared_ptr<Texture2D> normal =
        LoadRequiredTexture("textures/normal_map.tga", ColorSpace::Linear);
    std::shared_ptr<Texture2D> white =
        LoadRequiredTexture("textures/white.png", ColorSpace::Linear);
};

std::shared_ptr<const Material::DefaultTextures>
Material::SharedDefaultTextures() {
    // Weak, so the textures are deleted with the last material, while the GL
    // context is still current, rather than at exit.
    static std::weak_ptr<const DefaultTextures> shared;
    auto textures = shared.lock();
    if (textures == nullptr) {
        textures = std::make_shared<const DefaultTextures>();
        shared = textures;
    }
    return textures;
}

Material::Material(gsl_lite::not_null<std::shared_ptr<Shader>> shader)
    : shaderProgram(std::move(shader)),
      defaultTextures_(SharedDefaultTextures()) {
    colorMap = defaultTextures_->checker;
    normalMap = defaultTextures_->normal;
    shadowMap = defaultTextures_->white;
    metallicRoughnessMap = shadowMap;
    occlusionMap = shadowMap;
    emissiveMap = shadowMap;

    shaderProgram->Link();
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &max_texture_units);
    texturesID.resize(max_texture_units);
    abstractSamplersID.resize(max_texture_units, -1);
    const GLuint program = shaderProgram->GetShaderProgramId();
    colTexID = shaderProgram->GetUniformLocation("colTexSampler");
    normSamplerID = shaderProgram->GetUniformLocation("normTexSampler");
    metalRoughSamplerID =
        shaderProgram->GetUniformLocation("metalRoughTexSampler");
    occlusionSamplerID =
        shaderProgram->GetUniformLocation("occlusionTexSampler");
    shadowSamplerID = shaderProgram->GetUniformLocation("shadowTexSampler");
    glProgramUniform1i(program, colTexID, 0);
    glProgramUniform1i(program, normSamplerID, 1);
    glProgramUniform1i(program, metalRoughSamplerID, 2);
    glProgramUniform1i(program, shadowSamplerID, 3);
    glProgramUniform1i(program, occlusionSamplerID,
                       static_cast<GLint>(kOcclusionTextureUnit));
    opacityID = shaderProgram->GetUniformLocation("opacity");
    emissiveID = shaderProgram->GetUniformLocation("emissiveColor");
    emissiveSamplerID = shaderProgram->GetUniformLocation("emissiveTexSampler");
    glProgramUniform1i(program, emissiveSamplerID,
                       static_cast<GLint>(GetEmissiveTextureUnit()));
    // Light materials read the G-buffer as gSampler4 and up (see
    // SetGBufferTexture), so the names start at the occlusion unit.
    for (GLint unit = kOcclusionTextureUnit; unit < max_texture_units - 1;
         ++unit) {
        auto& location = abstractSamplersID.at(static_cast<std::size_t>(unit));
        location = shaderProgram->GetUniformLocation("gSampler" +
                                                     ConvertToString(unit));
        glProgramUniform1i(program, location, unit);
    }
}

Material::~Material() = default;

void Material::BindTextures() const {
    // Unit 4 holds the occlusion map, unless the material was handed a
    // G-buffer texture there (light materials, which have no occlusion).
    const GLuint unit4 = texturesID.at(kOcclusionTextureUnit) != 0
                             ? texturesID.at(kOcclusionTextureUnit)
                             : occlusionMap->GetTextureID();
    const std::array textures{
        colorMap->GetTextureID(), normalMap->GetTextureID(),
        metallicRoughnessMap->GetTextureID(), shadowMap->GetTextureID(), unit4};
    glBindTextures(0, static_cast<GLsizei>(textures.size()), textures.data());
    const GLuint emissiveUnit = GetEmissiveTextureUnit();
    if (emissiveUnit > kFirstCustomTextureUnit)
        glBindTextures(
            kFirstCustomTextureUnit,
            static_cast<GLsizei>(emissiveUnit - kFirstCustomTextureUnit),
            texturesID.data() + kFirstCustomTextureUnit);
    const GLuint emissive = emissiveMap->GetTextureID();
    glBindTextures(emissiveUnit, 1, &emissive);
}

void Material::Use(float drawOpacity) const {
    shaderProgram->Use();
    BindTextures();
    const GLuint program = shaderProgram->GetShaderProgramId();
    glProgramUniform1f(program, opacityID, drawOpacity);
    glProgramUniform3f(program, emissiveID, emissiveColor_.r, emissiveColor_.g,
                       emissiveColor_.b);
    shaderProgram->SetMaterialVectors(vectors_);
}

void Material::UseWithShader(Shader& shader, float drawOpacity) const {
    shader.Use();
    if (shader.GetMaterialUse() == MaterialUse::None) return;
    BindTextures();
    const GLuint program = shader.GetShaderProgramId();
    glProgramUniform1i(program, shader.GetUniformLocation("colTexSampler"), 0);
    glProgramUniform1i(program, shader.GetUniformLocation("normTexSampler"), 1);
    glProgramUniform1i(program,
                       shader.GetUniformLocation("metalRoughTexSampler"), 2);
    glProgramUniform1i(program, shader.GetUniformLocation("shadowTexSampler"),
                       3);
    glProgramUniform1i(program,
                       shader.GetUniformLocation("occlusionTexSampler"),
                       static_cast<GLint>(kOcclusionTextureUnit));
    glProgramUniform1f(program, shader.GetUniformLocation("opacity"),
                       drawOpacity);
    glProgramUniform3f(program, shader.GetUniformLocation("emissiveColor"),
                       emissiveColor_.r, emissiveColor_.g, emissiveColor_.b);
    glProgramUniform1i(program, shader.GetUniformLocation("emissiveTexSampler"),
                       static_cast<GLint>(GetEmissiveTextureUnit()));
    for (GLint unit = kOcclusionTextureUnit; unit < max_texture_units - 1;
         ++unit) {
        if (texturesID.at(static_cast<std::size_t>(unit)) == 0) continue;
        glProgramUniform1i(
            program,
            shader.GetUniformLocation("gSampler" + ConvertToString(unit)),
            unit);
    }
    shader.SetMaterialVectors(vectors_);
}

void Material::SetVector(const std::string& name, const glm::vec4& value) {
    for (auto& [existing, stored] : vectors_) {
        if (existing == name) {
            stored = value;
            return;
        }
    }
    vectors_.emplace_back(name, value);
}

void Material::SetBaseColorTexture(std::shared_ptr<Texture2D> _colorMap) {
    colorMap = std::move(_colorMap);
}

void Material::SetBaseColor(const glm::vec4& color) {
    baseColor_ = color;
    SetMaterialFactors();
}

void Material::SetMetallicRoughnessTexture(
    std::shared_ptr<Texture2D> _metallicRoughnessMap) {
    metallicRoughnessMap = std::move(_metallicRoughnessMap);
}

void Material::SetMetallic(float metallic) {
    metallic_ = metallic;
    SetMaterialFactors();
}

void Material::SetRoughness(float roughness) {
    roughness_ = roughness;
    SetMaterialFactors();
}

void Material::SetOcclusionTexture(std::shared_ptr<Texture2D> _occlusionMap) {
    occlusionMap = std::move(_occlusionMap);
}

// The factors reach the shaders as material vectors, so they follow the
// material to whichever shader draws it.
void Material::SetMaterialFactors() {
    SetVector("baseColorFactor", baseColor_);
    SetVector("metallicRoughnessFactor",
              glm::vec4(metallic_, roughness_, 0.0F, 0.0F));
}

void Material::SetNormalTexture(std::shared_ptr<Texture2D> _normalMap) {
    normalMap = std::move(_normalMap);
}

void Material::SetShadowTexture(std::shared_ptr<Texture2D> _shadowMap) {
    shadowMap = std::move(_shadowMap);
}

void Material::SetEmissiveTexture(std::shared_ptr<Texture2D> _emissiveMap) {
    emissiveMap = std::move(_emissiveMap);
}

void Material::CheckCustomTextureUnit(GLuint num) const {
    // Units below kFirstCustomTextureUnit belong to the material's own maps
    // (unit 4 is the occlusion map since the PBR switch), the last one to
    // the emissive map. Binding over them would silently drop a texture, so
    // a wrong unit is a programming error that stops here.
    if (num < kFirstCustomTextureUnit || num >= GetEmissiveTextureUnit()) {
        throw std::out_of_range(std::format(
            "Custom texture unit {} is outside {}..{}; units 0-4 are the "
            "material's maps and {} is the emissive map",
            num, kFirstCustomTextureUnit, GetEmissiveTextureUnit() - 1,
            GetEmissiveTextureUnit()));
    }
}

void Material::SetTexture(const std::shared_ptr<Texture2D>& _map, GLuint num) {
    CheckCustomTextureUnit(num);
    texturesID.at(num) = _map->GetTextureID();
}

void Material::SetTexture(GLuint _map, GLuint num) {
    CheckCustomTextureUnit(num);
    texturesID.at(num) = _map;
}

void Material::SetGBufferTexture(GLuint texture, GLuint num) {
    if (num < kOcclusionTextureUnit || num >= GetEmissiveTextureUnit()) {
        spdlog::error("G-buffer texture unit {} is outside the available range",
                      num);
        return;
    }
    texturesID.at(num) = texture;
}
