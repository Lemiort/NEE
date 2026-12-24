#include "ModelLoader.hpp"

#include <assimp/anim.h>
#include <assimp/config.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <assimp/Importer.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace {
// The side of cross(normal, tangent) the texture's V axis is on. Not taken
// from assimp's bitangents: the ones it calculates point against V.
float BitangentSign(const aiMesh& mesh, const aiFace& face) {
    const unsigned int first = face.mIndices[0];
    const unsigned int second = face.mIndices[1];
    const unsigned int third = face.mIndices[2];
    const aiVector3D& origin = mesh.mVertices[first];
    const float facing =
        ((mesh.mVertices[second] - origin) ^ (mesh.mVertices[third] - origin)) *
        mesh.mNormals[first];
    const aiVector3D* uv = mesh.mTextureCoords[0];
    const aiVector3D uvEdge1 = uv[second] - uv[first];
    const aiVector3D uvEdge2 = uv[third] - uv[first];
    const float uvArea = uvEdge1.x * uvEdge2.y - uvEdge1.y * uvEdge2.x;
    return facing * uvArea < 0.0F ? -1.0F : 1.0F;
}

// Appends the mesh's geometry as stored; logs why when it returns false.
bool AppendMesh(const aiMesh* mesh, const std::string& modelPath,
                ModelData& imported) {
    if (mesh == nullptr || mesh->mNumVertices == 0) {
        spdlog::error("Model '{}' contains an empty mesh", modelPath);
        return false;
    }
    if (imported.vertices.size() >
            std::numeric_limits<std::uint32_t>::max() -
                mesh->mNumVertices ||
        imported.vertices.size() + mesh->mNumVertices >
            imported.vertices.max_size()) {
        spdlog::error("Model '{}' contains too many vertices", modelPath);
        return false;
    }

    const auto vertexOffset =
        static_cast<std::uint32_t>(imported.vertices.size());
    imported.vertices.reserve(imported.vertices.size() +
                              mesh->mNumVertices);
    for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices;
         ++vertexIndex) {
        const aiVector3D& position = mesh->mVertices[vertexIndex];
        ModelVertex vertex;
        vertex.position = {position.x, position.y, position.z};
        if (mesh->HasNormals()) {
            const aiVector3D& normal = mesh->mNormals[vertexIndex];
            vertex.normal = {normal.x, normal.y, normal.z};
        }
        if (mesh->HasTextureCoords(0)) {
            const aiVector3D& uv = mesh->mTextureCoords[0][vertexIndex];
            vertex.uv = {uv.x, uv.y};
        }
        if (mesh->HasTangentsAndBitangents()) {
            const aiVector3D& tangent = mesh->mTangents[vertexIndex];
            vertex.tangent = {tangent.x, tangent.y, tangent.z, 1.0F};
        }
        imported.vertices.push_back(vertex);
    }

    for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces;
         ++faceIndex) {
        const aiFace& face = mesh->mFaces[faceIndex];
        if (face.mNumIndices != 3) {
            spdlog::error("Model '{}' contains a non-triangle face",
                          modelPath);
            return false;
        }
        if (imported.indices.size() >
            imported.indices.max_size() - face.mNumIndices) {
            spdlog::error("Model '{}' contains too many indices",
                          modelPath);
            return false;
        }
        for (unsigned int index = 0; index < face.mNumIndices; ++index) {
            if (face.mIndices[index] >= mesh->mNumVertices) {
                spdlog::error(
                    "Model '{}' contains an invalid face index",
                    modelPath);
                return false;
            }
            imported.indices.push_back(vertexOffset + face.mIndices[index]);
        }
        if (mesh->HasNormals() && mesh->HasTextureCoords(0)) {
            const float sign = BitangentSign(*mesh, face);
            for (unsigned int index = 0; index < face.mNumIndices;
                 ++index) {
                imported.vertices[vertexOffset + face.mIndices[index]]
                    .tangent[3] = sign;
            }
        }
    }
    return true;
}

bool HasGeometry(const ModelData& imported, const std::string& modelPath) {
    if (imported.vertices.empty() || imported.indices.empty()) {
        spdlog::error("Model '{}' contains no renderable geometry",
                      modelPath);
        return false;
    }
    return true;
}

std::string TexturePath(const aiScene& scene, const aiMaterial& material,
                        aiTextureType type, const std::string& modelPath) {
    aiString file;
    if (material.GetTexture(type, 0, &file) != aiReturn_SUCCESS) {
        return {};
    }
    if (scene.GetEmbeddedTexture(file.C_Str()) != nullptr) {
        spdlog::warn("Model '{}': textures inside the file are not supported",
                     modelPath);
        return {};
    }
    return (std::filesystem::path(modelPath).parent_path() / file.C_Str())
        .lexically_normal()
        .generic_string();
}

ModelMaterial ConvertMaterial(const aiScene& scene, const aiMaterial& source,
                              const std::string& modelPath) {
    const auto texture = [&](aiTextureType type) {
        return TexturePath(scene, source, type, modelPath);
    };
    ModelMaterial material{
        .name = source.GetName().C_Str(),
        .baseColorTexture = texture(aiTextureType_BASE_COLOR),
        .normalTexture = texture(aiTextureType_NORMALS),
        .metallicRoughnessTexture = texture(aiTextureType_METALNESS),
        // Where assimp puts glTF's occlusion texture.
        .occlusionTexture = texture(aiTextureType_LIGHTMAP),
        .emissiveTexture = texture(aiTextureType_EMISSIVE)};
    // A key the file does not have leaves its default.
    aiColor4D baseColor(1.0F, 1.0F, 1.0F, 1.0F);
    source.Get(AI_MATKEY_BASE_COLOR, baseColor);
    material.baseColor = {baseColor.r, baseColor.g, baseColor.b, baseColor.a};
    source.Get(AI_MATKEY_METALLIC_FACTOR, material.metallic);
    source.Get(AI_MATKEY_ROUGHNESS_FACTOR, material.roughness);
    aiColor3D emissive;
    float strength = 1.0F;
    source.Get(AI_MATKEY_COLOR_EMISSIVE, emissive);
    source.Get(AI_MATKEY_EMISSIVE_INTENSITY, strength);
    material.emissive =
        glm::vec3(emissive.r, emissive.g, emissive.b) * strength;
    return material;
}

// Makes a part of the indices added since the last one, which are `mesh`'s.
void AppendPart(const aiScene& scene, const aiMesh& mesh,
                const std::string& path, ModelData& imported) {
    const std::uint32_t first =
        imported.parts.empty() ? 0
                               : imported.parts.back().firstIndex +
                                     imported.parts.back().indexCount;
    imported.parts.push_back(
        {.material = ConvertMaterial(
             scene, *scene.mMaterials[mesh.mMaterialIndex], path),
         .firstIndex = first,
         .indexCount =
             static_cast<std::uint32_t>(imported.indices.size()) - first});
}

std::string DisplayPath(const std::string& path) {
    std::error_code error;
    const auto resolvedPath = std::filesystem::absolute(path, error);
    return error ? path : resolvedPath.string();
}

constexpr unsigned int kMeshSteps = aiProcess_Triangulate |
                                    aiProcess_GenSmoothNormals |
                                    aiProcess_CalcTangentSpace;

const aiScene* ImportScene(Assimp::Importer& importer, const std::string& path,
                           unsigned int steps, const std::string& modelPath) {
    const aiScene* scene = importer.ReadFile(path, steps);
    if (scene == nullptr || scene->mRootNode == nullptr) {
        spdlog::error("Unable to import model '{}': {}", modelPath,
                      importer.GetErrorString());
        return nullptr;
    }
    return scene;
}

glm::vec3 ToGlm(const aiVector3D& vector) {
    return {vector.x, vector.y, vector.z};
}

glm::quat ToGlm(const aiQuaternion& rotation) {
    return {rotation.w, rotation.x, rotation.y, rotation.z};
}

glm::mat4 ToGlm(const aiMatrix4x4& matrix) {
    // assimp stores rows, glm columns.
    return glm::transpose(glm::make_mat4(&matrix.a1));
}

using NodeIndices = std::unordered_map<std::string, std::size_t>;

// The file's nodes as a skeleton, and what else the import looks up by node.
struct NodeHierarchy {
    std::vector<SkeletonNode> nodes;
    std::vector<const aiNode*> sources;
    NodeIndices indexByName;
};

// assimp splits an FBX node into one per pivot unless told not to, and how
// many depends on the file, so clips would not fit a model from another file.
void KeepNodesWhole(Assimp::Importer& importer) {
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
}

void AppendNode(const aiNode& source, std::optional<std::size_t> parent,
                NodeHierarchy& hierarchy) {
    aiVector3D scale;
    aiVector3D translation;
    aiQuaternion rotation;
    source.mTransformation.Decompose(scale, rotation, translation);
    const std::size_t index = hierarchy.nodes.size();
    const std::string name = source.mName.C_Str();
    hierarchy.nodes.push_back({.name = name,
                               .parent = parent,
                               .rest = {.translation = ToGlm(translation),
                                        .rotation = ToGlm(rotation),
                                        .scale = ToGlm(scale)}});
    hierarchy.sources.push_back(&source);
    hierarchy.indexByName.emplace(name, index);
    for (unsigned int child = 0; child < source.mNumChildren; ++child) {
        AppendNode(*source.mChildren[child], index, hierarchy);
    }
}

// The index of the joint, added unless meshes before this one already use it.
std::optional<std::uint16_t> JointIndex(std::vector<SkinJoint>& joints,
                                        std::size_t node,
                                        const glm::mat4& inverseBind) {
    const auto found =
        std::ranges::find_if(joints, [&](const SkinJoint& joint) {
            return joint.node == node && joint.inverseBind == inverseBind;
        });
    const auto index =
        static_cast<std::size_t>(std::distance(joints.begin(), found));
    if (index > std::numeric_limits<std::uint16_t>::max()) {
        return std::nullopt;
    }
    if (found == joints.end()) {
        joints.push_back({.node = node, .inverseBind = inverseBind});
    }
    return static_cast<std::uint16_t>(index);
}

// Binds the vertices AppendMesh just added for `mesh`, which hangs from
// `meshNode`; logs why when it returns false.
bool AppendSkin(const aiMesh& mesh, std::size_t meshNode,
                const NodeHierarchy& hierarchy, const std::string& modelPath,
                std::vector<SkinJoint>& joints, std::vector<VertexSkin>& skin) {
    std::vector<VertexSkin> vertices(mesh.mNumVertices);
    std::vector<std::size_t> used(mesh.mNumVertices, 0);
    const auto tooManyJoints = [&modelPath] {
        spdlog::error("Model '{}' contains too many joints", modelPath);
        return false;
    };
    for (unsigned int boneIndex = 0; boneIndex < mesh.mNumBones; ++boneIndex) {
        const aiBone& bone = *mesh.mBones[boneIndex];
        const auto node = hierarchy.indexByName.find(bone.mName.C_Str());
        if (node == hierarchy.indexByName.end()) {
            spdlog::error("Model '{}' has a bone '{}' without a node",
                          modelPath, bone.mName.C_Str());
            return false;
        }
        const auto joint =
            JointIndex(joints, node->second, ToGlm(bone.mOffsetMatrix));
        if (!joint) {
            return tooManyJoints();
        }
        for (unsigned int index = 0; index < bone.mNumWeights; ++index) {
            const aiVertexWeight& weight = bone.mWeights[index];
            if (weight.mVertexId >= mesh.mNumVertices) {
                spdlog::error("Model '{}' contains an invalid bone weight",
                              modelPath);
                return false;
            }
            std::size_t& slot = used[weight.mVertexId];
            VertexSkin& vertex = vertices[weight.mVertexId];
            // The import keeps the four largest weights of each vertex.
            if (weight.mWeight <= 0.0F || slot == vertex.joints.size()) {
                continue;
            }
            vertex.joints[slot] = *joint;
            vertex.weights[slot] = weight.mWeight;
            ++slot;
        }
    }
    for (VertexSkin& vertex : vertices) {
        const float total =
            std::accumulate(vertex.weights.begin(), vertex.weights.end(), 0.0F);
        if (total > 0.0F) {
            for (float& weight : vertex.weights) {
                weight /= total;
            }
            continue;
        }
        // Nothing deforms this vertex: it follows the mesh's own node.
        const auto joint = JointIndex(joints, meshNode, glm::mat4(1.0F));
        if (!joint) {
            return tooManyJoints();
        }
        vertex.joints[0] = *joint;
        vertex.weights[0] = 1.0F;
    }
    skin.insert(skin.end(), vertices.begin(), vertices.end());
    return true;
}

template <typename T, typename Key>
std::vector<Keyframe<T>> ConvertKeys(const Key* keys, unsigned int count,
                                     double ticksPerSecond) {
    // assimp's glTF importer stores a cubic spline key as three: the incoming
    // tangent, the value and the outgoing tangent, all at the same time.
    const bool cubic =
        count >= 3 && count % 3 == 0 &&
        keys[0].mInterpolation == aiAnimInterpolation_Cubic_Spline &&
        keys[0].mTime == keys[2].mTime;
    const unsigned int stride = cubic ? 3 : 1;
    std::vector<Keyframe<T>> converted;
    converted.reserve(count / stride);
    for (unsigned int index = cubic ? 1 : 0; index < count; index += stride) {
        const Key& key = keys[index];
        converted.push_back(
            {.seconds = static_cast<float>(key.mTime / ticksPerSecond),
             .value = ToGlm(key.mValue),
             .hold = key.mInterpolation == aiAnimInterpolation_Step});
    }
    std::ranges::stable_sort(converted, {}, &Keyframe<T>::seconds);
    return converted;
}

AnimationClip ConvertClip(const aiAnimation& animation,
                          const NodeIndices& indexByName,
                          const std::string& modelPath) {
    // assimp leaves the rate at 0 when the file does not state one.
    constexpr double kDefaultTicksPerSecond = 25.0;
    const double ticksPerSecond = animation.mTicksPerSecond > 0.0
                                      ? animation.mTicksPerSecond
                                      : kDefaultTicksPerSecond;
    AnimationClip clip{.name = animation.mName.C_Str(),
                       .durationSeconds = static_cast<float>(
                           animation.mDuration / ticksPerSecond)};
    for (unsigned int index = 0; index < animation.mNumChannels; ++index) {
        const aiNodeAnim& channel = *animation.mChannels[index];
        const auto node = indexByName.find(channel.mNodeName.C_Str());
        if (node == indexByName.end()) {
            continue;
        }
        clip.tracks.push_back({.node = node->second,
                               .translations = ConvertKeys<glm::vec3>(
                                   channel.mPositionKeys,
                                   channel.mNumPositionKeys, ticksPerSecond),
                               .rotations = ConvertKeys<glm::quat>(
                                   channel.mRotationKeys,
                                   channel.mNumRotationKeys, ticksPerSecond),
                               .scales = ConvertKeys<glm::vec3>(
                                   channel.mScalingKeys,
                                   channel.mNumScalingKeys, ticksPerSecond)});
    }
    if (clip.tracks.size() < animation.mNumChannels) {
        spdlog::warn(
            "Model '{}': clip '{}' moves {} nodes the skeleton does not have",
            modelPath, clip.name, animation.mNumChannels - clip.tracks.size());
    }
    return clip;
}

std::vector<AnimationClip> ConvertClips(const aiScene& scene,
                                        const NodeIndices& indexByName,
                                        const std::string& modelPath) {
    std::vector<AnimationClip> clips;
    clips.reserve(scene.mNumAnimations);
    for (unsigned int index = 0; index < scene.mNumAnimations; ++index) {
        clips.push_back(
            ConvertClip(*scene.mAnimations[index], indexByName, modelPath));
    }
    return clips;
}
}  // namespace

bool LoadModel(const std::string& path, ModelData& model) {
    const std::string modelPath = DisplayPath(path);
    Assimp::Importer importer;
    const aiScene* scene = ImportScene(
        importer, path, kMeshSteps | aiProcess_PreTransformVertices, modelPath);
    if (scene == nullptr) {
        return false;
    }
    ModelData imported;
    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes;
         ++meshIndex) {
        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (!AppendMesh(mesh, modelPath, imported)) {
            return false;
        }
        AppendPart(*scene, *mesh, path, imported);
    }
    if (!HasGeometry(imported, modelPath)) {
        return false;
    }
    model = std::move(imported);
    return true;
}

bool LoadSkinnedModel(const std::string& path, SkinnedModelData& model) {
    const std::string modelPath = DisplayPath(path);
    Assimp::Importer importer;
    KeepNodesWhole(importer);
    const aiScene* scene = ImportScene(
        importer, path, kMeshSteps | aiProcess_LimitBoneWeights, modelPath);
    if (scene == nullptr) {
        return false;
    }
    NodeHierarchy hierarchy;
    AppendNode(*scene->mRootNode, std::nullopt, hierarchy);

    SkinnedModelData imported;
    Skeleton& skeleton = imported.animations.skeleton;
    std::vector<bool> boneMeshAdded(scene->mNumMeshes, false);
    for (std::size_t node = 0; node < hierarchy.sources.size(); ++node) {
        const aiNode& source = *hierarchy.sources[node];
        for (unsigned int index = 0; index < source.mNumMeshes; ++index) {
            const unsigned int meshIndex = source.mMeshes[index];
            const aiMesh& mesh = *scene->mMeshes[meshIndex];
            // Bones alone place a mesh that has them, so a second node
            // showing it would draw it twice in the same place.
            if (mesh.HasBones() && boneMeshAdded[meshIndex]) {
                continue;
            }
            boneMeshAdded[meshIndex] = true;
            if (!AppendMesh(&mesh, modelPath, imported.mesh) ||
                !AppendSkin(mesh, node, hierarchy, modelPath, skeleton.joints,
                            imported.mesh.skin)) {
                return false;
            }
            AppendPart(*scene, mesh, path, imported.mesh);
        }
    }
    if (!HasGeometry(imported.mesh, modelPath)) {
        return false;
    }
    imported.animations.clips =
        ConvertClips(*scene, hierarchy.indexByName, modelPath);
    skeleton.nodes = std::move(hierarchy.nodes);
    model = std::move(imported);
    return true;
}

bool LoadAnimationClips(const std::string& path, const Skeleton& skeleton,
                        std::vector<AnimationClip>& clips) {
    const std::string modelPath = DisplayPath(path);
    Assimp::Importer importer;
    KeepNodesWhole(importer);
    const aiScene* scene = ImportScene(importer, path, 0, modelPath);
    if (scene == nullptr) {
        return false;
    }
    NodeIndices indexByName;
    for (std::size_t node = 0; node < skeleton.nodes.size(); ++node) {
        indexByName.emplace(skeleton.nodes[node].name, node);
    }
    std::vector<AnimationClip> imported =
        ConvertClips(*scene, indexByName, modelPath);
    if (std::ranges::all_of(imported, [](const AnimationClip& clip) {
            return clip.tracks.empty();
        })) {
        spdlog::error("'{}' contains no animation for the skeleton", modelPath);
        return false;
    }
    clips = std::move(imported);
    return true;
}
