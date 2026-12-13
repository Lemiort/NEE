#ifndef SHADER_H
#define SHADER_H
#include <glad/gl.h>

#include <cstddef>
#include <filesystem>
#include <glm/ext/vector_float4.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

enum class ShaderType { Vertex, Geometry, Fragment };

std::string ReadFile(const std::filesystem::path& filepath);
class Shader {
public:
    Shader();
    virtual ~Shader();
    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&&) = delete;
    Shader& operator=(Shader&&) = delete;
    void Link();
    void AddShader(const std::string& source, ShaderType type);

    void Use();
    template <std::size_t Size>
    [[nodiscard]] GLint GetAttribLocation(const char (&attribute)[Size]) const {
        return glGetAttribLocation(shaderProgramID, attribute);
    }
    [[nodiscard]] GLint GetAttribLocation(const std::string& attribute) const;
    template <std::size_t Size>
    [[nodiscard]] GLint GetUniformLocation(
        const char (&attribute)[Size]) const {
        return glGetUniformLocation(shaderProgramID, attribute);
    }
    [[nodiscard]] GLint GetUniformLocation(const std::string& attribute) const;

    [[nodiscard]] GLuint GetShaderProgramId() const { return shaderProgramID; };

    // Sets the vec4 uniforms materials name with Material::SetVector. A name
    // an earlier material set but `vectors` lacks goes back to its value
    // after linking, so materials sharing this shader don't inherit each
    // other's vectors. The program must be linked.
    void SetMaterialVectors(
        std::span<const std::pair<std::string, glm::vec4>> vectors);

protected:
private:
    [[nodiscard]] bool TryLoadCachedProgram();
    void CompileAndAttachShaders();
    void SaveProgramBinary() const;

    GLuint shaderProgramID{0};
    GLuint vShader{0};
    GLuint gShader{0};
    GLuint fShader{0};
    std::string vertexSource_;
    std::string geometrySource_;
    std::string fragmentSource_;
    bool initialized{false};
    struct MaterialVector {
        std::string name;
        GLint location;
        glm::vec4 linkedValue;
    };
    std::vector<MaterialVector> materialVectors_;
};

#endif  // SHADER_H
