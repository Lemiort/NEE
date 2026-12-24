#ifndef MODEL_LOADER_H_INCLUDED
#define MODEL_LOADER_H_INCLUDED

#include <array>
#include <cstdint>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <string>
#include <vector>

#include "Animation.hpp"

struct ModelVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    // As in glTF: w is the sign of the bitangent, cross(normal, tangent) * w,
    // which is -1 where the texture is mirrored.
    std::array<float, 4> tangent{0.0F, 0.0F, 0.0F, 1.0F};
};

// The joints that move a vertex; the weights add up to 1.
struct VertexSkin {
    std::array<std::uint16_t, 4> joints{};
    std::array<float, 4> weights{};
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

struct IndexRange {
    std::uint32_t firstIndex{};
    std::uint32_t indexCount{};
};

// A simpler version of a model over the same vertices.
struct ModelLod {
    // How far it strays from the original, in the model's units.
    float error{};
    // One range per part of the model, in the same order.
    std::vector<IndexRange> parts;
};

struct ModelData {
    std::vector<ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    // One per vertex, or empty for a mesh without a skeleton.
    std::vector<VertexSkin> skin;
    // Together they cover the original indices, before the levels BuildLods
    // appends. Leave it empty in hand-made data to draw everything as one
    // part.
    std::vector<ModelPart> parts;
    // Simpler and simpler levels over the same vertices, appended to the
    // indices after the original; BuildLods fills them in.
    std::vector<ModelLod> lods;
};

struct SkinnedModelData {
    ModelData mesh;
    AnimationSet animations;
};

// Flattens the file into one static mesh, in its rest pose.
bool LoadModel(const std::string& path, ModelData& model);

// Keeps the file's node hierarchy as a skeleton, empty nodes included, and
// loads its animation clips, if it has any. Meshes without bones follow the
// node they hang from, so models animated node by node work too. Cubic spline
// keys are interpolated linearly.
bool LoadSkinnedModel(const std::string& path, SkinnedModelData& model);

// Loads only the clips of a file, which needs no mesh, for a skeleton loaded
// from another. Nodes are matched by name and take the file's transforms
// unchanged, so both files must be exported alike from one rig; what moves
// nodes the skeleton lacks is left out. False when nothing in the file moves
// the skeleton.
bool LoadAnimationClips(const std::string& path, const Skeleton& skeleton,
                        std::vector<AnimationClip>& clips);

#endif  // MODEL_LOADER_H_INCLUDED
