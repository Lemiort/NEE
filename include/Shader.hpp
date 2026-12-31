#ifndef SHADER_H
#define SHADER_H
#include <glad/gl.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <glm/ext/vector_float4.hpp>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class ShaderType { Vertex, Geometry, Fragment, Compute };

std::string ReadFile(const std::filesystem::path& filepath);

// Replaces each line of the form #include "name" in a shader source with the
// named file's text, found relative to `directory` (and the includes inside
// that file relative to its own directory). Each file is included at most once
// per source, so shared files need no include guards and cycles end. #line
// directives keep compiler messages pointing at the right file and line: the
// source itself is source string 0 and each included file gets the next number
// in the order it is first included. Throws std::runtime_error naming the file
// when an included file cannot be read.
std::string ExpandShaderIncludes(std::string_view source,
                                 const std::filesystem::path& directory);

// ReadFile, then ExpandShaderIncludes relative to the file's directory.
std::string ReadShaderSource(const std::filesystem::path& path);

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
    // Asks OpenGL once per name; -1 when the program has no such uniform.
    [[nodiscard]] GLint GetUniformLocation(std::string_view name) const;

    [[nodiscard]] GLuint GetShaderProgramId() const { return shaderProgramID; };

    // Sets the vec4 uniforms materials name with Material::SetVector. A name
    // an earlier material set but `vectors` lacks goes back to its value
    // after linking, so materials sharing this shader don't inherit each
    // other's vectors. The program must be linked.
    void SetMaterialVectors(
        std::span<const std::pair<std::string, glm::vec4>> vectors);

    // A shader that writes nothing but depth has no use for a material:
    // Material::UseWithShader then binds none of its textures and sets none
    // of its uniforms.
    void IgnoreMaterials() noexcept { ignoresMaterials_ = true; }
    [[nodiscard]] bool IgnoresMaterials() const noexcept {
        return ignoresMaterials_;
    }

protected:
private:
    [[nodiscard]] bool TryLoadCachedProgram();
    void CompileAndAttachShaders();
    void SaveProgramBinary() const;

    GLuint shaderProgramID{0};
    GLuint vShader{0};
    GLuint gShader{0};
    GLuint fShader{0};
    GLuint cShader{0};
    std::string vertexSource_;
    std::string geometrySource_;
    std::string fragmentSource_;
    std::string computeSource_;
    bool initialized{false};
    bool ignoresMaterials_{false};
    mutable std::map<std::string, GLint, std::less<>> uniformLocations_;
    struct MaterialVector {
        std::string name;
        GLint location;
        glm::vec4 linkedValue;
    };
    std::vector<MaterialVector> materialVectors_;
};

#endif  // SHADER_H
