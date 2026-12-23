#ifndef MODEL_LOADER_H_INCLUDED
#define MODEL_LOADER_H_INCLUDED

#include <array>
#include <cstdint>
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

struct ModelData {
    std::vector<ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
};

bool LoadModel(const std::string& path, ModelData& model);

#endif  // MODEL_LOADER_H_INCLUDED
