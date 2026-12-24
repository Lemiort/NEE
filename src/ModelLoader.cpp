#include "ModelLoader.hpp"

#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <spdlog/spdlog.h>

#include <assimp/Importer.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <system_error>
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
}  // namespace

bool LoadModel(const std::string& path, ModelData& model) {
    std::error_code pathError;
    const auto resolvedPath = std::filesystem::absolute(path, pathError);
    const std::string modelPath =
        pathError ? path : resolvedPath.string();

    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFile(
        path, aiProcess_Triangulate | aiProcess_GenSmoothNormals |
                  aiProcess_CalcTangentSpace | aiProcess_PreTransformVertices);
    if (scene == nullptr || scene->mRootNode == nullptr ||
        scene->mNumMeshes == 0) {
        spdlog::error("Unable to import model '{}': {}", modelPath,
                      importer.GetErrorString());
        return false;
    }

    ModelData imported;
    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes;
         ++meshIndex) {
        const aiMesh* mesh = scene->mMeshes[meshIndex];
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
        AppendPart(*scene, *mesh, path, imported);
    }

    if (imported.vertices.empty() || imported.indices.empty()) {
        spdlog::error("Model '{}' contains no renderable geometry",
                      modelPath);
        return false;
    }
    model = std::move(imported);
    return true;
}
