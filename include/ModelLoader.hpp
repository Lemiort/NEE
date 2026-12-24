#ifndef MODEL_LOADER_H_INCLUDED
#define MODEL_LOADER_H_INCLUDED

#include <array>
#include <cstdint>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <string>
#include <vector>

struct ModelVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    // As in glTF: w is the sign of the bitangent, cross(normal, tangent) * w,
    // which is -1 where the texture is mirrored.
    std::array<float, 4> tangent{0.0F, 0.0F, 0.0F, 1.0F};
};

// A material as its file describes it: glTF's metallic-roughness model.
// Texture paths lead from the working directory if the model's own path did,
// and are empty for textures it does not have.
struct ModelMaterial {
    std::string name;
    glm::vec4 baseColor{1.0F};
    float metallic{0.0F};
    float roughness{0.5F};
    // Luminance in nits, KHR_materials_emissive_strength included.
    glm::vec3 emissive{0.0F};
    std::string baseColorTexture;
    std::string normalTexture;
    std::string metallicRoughnessTexture;
    std::string occlusionTexture;
    std::string emissiveTexture;
};

// The triangles of one of the file's meshes, which has one material.
struct ModelPart {
    ModelMaterial material;
    std::uint32_t firstIndex{};
    std::uint32_t indexCount{};
};

struct ModelData {
    std::vector<ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    // Together they cover all indices. Leave it empty in hand-made data to
    // draw everything as one part.
    std::vector<ModelPart> parts;
};

bool LoadModel(const std::string& path, ModelData& model);

#endif  // MODEL_LOADER_H_INCLUDED
