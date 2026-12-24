#include "Mesh.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "Camera.hpp"
#include "Material.hpp"
#include "ModelLoader.hpp"
#include "SkinPalette.hpp"
#include "Transform.hpp"
#include "spdlog/spdlog.h"

namespace {
constexpr std::size_t kTriangleIndexCount = 3;

// The failure names the model when the caller knows it (the path
// constructor); data built straight from ModelData has no name to give.
[[nodiscard]] std::string SourceSuffix(const std::string& source) {
    return source.empty() ? std::string{} : ": " + source;
}

template <typename Data>
Data LoadOrThrow(const std::string& path, const auto& load) {
    if (path.empty()) {
        spdlog::error("Cannot construct mesh without a model");
        throw std::invalid_argument("Mesh model path must not be empty");
    }
    Data data;
    try {
        if (!load(path, data)) {
            throw std::runtime_error("Unable to load mesh model: " + path);
        }
    } catch (const std::bad_alloc&) {
        spdlog::error("Unable to allocate data for mesh model '{}'", path);
        throw;
    }
    return data;
}

bool AreValid(const std::vector<ModelPart>& parts, std::size_t indexCount) {
    return std::ranges::all_of(parts, [indexCount](const ModelPart& part) {
        return part.firstIndex <= indexCount &&
               part.indexCount <= indexCount - part.firstIndex &&
               part.indexCount % kTriangleIndexCount == 0;
    });
}

bool AreValid(const std::vector<IndexRange>& ranges, std::size_t indexCount) {
    return std::ranges::all_of(ranges, [indexCount](const IndexRange& range) {
        return range.firstIndex <= indexCount &&
               range.indexCount <= indexCount - range.firstIndex &&
               range.indexCount % kTriangleIndexCount == 0;
    });
}

float SurfaceArea(const ModelData& model, const ModelPart& part) {
    const auto position = [&model](std::size_t index) {
        const auto& p = model.vertices[model.indices[index]].position;
        return glm::vec3(p[0], p[1], p[2]);
    };
    float area = 0.0F;
    const std::size_t end = part.firstIndex + part.indexCount;
    for (std::size_t index = part.firstIndex; index < end;
         index += kTriangleIndexCount) {
        const glm::vec3 corner = position(index);
        area += 0.5F * glm::length(glm::cross(position(index + 1) - corner,
                                              position(index + 2) - corner));
    }
    return area;
}

// For each joint, the box around the vertices it moves.
std::vector<Bounds> JointBounds(const ModelData& model) {
    std::vector<Bounds> bounds;
    for (std::size_t index = 0; index < model.skin.size(); ++index) {
        const auto& position = model.vertices[index].position;
        const VertexSkin& skin = model.skin[index];
        for (std::size_t slot = 0; slot < skin.joints.size(); ++slot) {
            // Listed joints count even at weight 0: the shader reads them.
            const std::size_t joint = skin.joints[slot];
            if (joint >= bounds.size()) {
                bounds.resize(joint + 1);
            }
            if (skin.weights[slot] > 0.0F) {
                bounds[joint].Grow(
                    glm::vec3(position[0], position[1], position[2]));
            }
        }
    }
    return bounds;
}
}  // namespace

Mesh::~Mesh() = default;

MeshShaderBindings MeshShaderBindings::FromShader(const Shader& shader) {
    return {.position = shader.GetAttribLocation("s_vPosition"),
            .normal = shader.GetAttribLocation("s_vNormal"),
            .uv = shader.GetAttribLocation("s_vUV"),
            .tangent = shader.GetAttribLocation("s_vTangent"),
            .joints = shader.GetAttribLocation("s_vJoints"),
            .weights = shader.GetAttribLocation("s_vWeights"),
            .world = shader.GetUniformLocation("gWorld"),
            .rotation = shader.GetUniformLocation("mRotate"),
            .instanceWorld = shader.GetAttribLocation("instanceWorld"),
            .instanceRotation = shader.GetAttribLocation("instanceRotation"),
            .instanced = shader.GetUniformLocation("instanced"),
            .skinned = shader.GetUniformLocation("skinned"),
            .grouped = shader.GetUniformLocation("grouped"),
            .groupPosed = shader.GetUniformLocation("groupPosed")};
}

void Mesh::SetMaterial(std::shared_ptr<Material> material) {
    mat = std::move(material);
    this->SetShader(mat->GetShader());
}

ModelData LoadModelData(const std::string& path) {
    return LoadOrThrow<ModelData>(path, LoadModel);
}

SkinnedModelData LoadSkinnedModelData(const std::string& path) {
    return LoadOrThrow<SkinnedModelData>(path, LoadSkinnedModel);
}

std::vector<AnimationClip> LoadAnimationClipData(const std::string& path,
                                                 const Skeleton& skeleton) {
    return LoadOrThrow<std::vector<AnimationClip>>(
        path, [&skeleton](const std::string& file,
                          std::vector<AnimationClip>& clips) {
            return LoadAnimationClips(file, skeleton, clips);
        });
}

Mesh::Mesh(gsl_lite::not_null<std::shared_ptr<Material>> material,
           const std::string& model) {
    mat = std::move(material);
    shaderProgram = mat->GetShader();
    InitFromModelData(LoadModelData(model), model);
}

Mesh::Mesh(gsl_lite::not_null<std::shared_ptr<Material>> material,
           ModelData model) {
    mat = std::move(material);
    shaderProgram = mat->GetShader();
    InitFromModelData(std::move(model), std::string{});
}

void Mesh::InitFromModelData(ModelData&& modelData,
                             const std::string& source) {
    const std::size_t vertexCount = modelData.vertices.size();
    const std::size_t indexCount = modelData.indices.size();
    const auto maxBufferSize =
        static_cast<std::size_t>(std::numeric_limits<GLsizeiptr>::max());
    if (vertexCount >
            static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        indexCount >
            static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()) ||
        vertexCount >
            maxBufferSize / (sizeof(ModelVertex) + sizeof(VertexSkin)) ||
        indexCount > maxBufferSize / sizeof(std::uint32_t) ||
        indexCount % kTriangleIndexCount != 0) {
        spdlog::error("Model '{}' exceeds supported mesh limits", source);
        throw std::length_error("Mesh model exceeds supported limits" +
                                SourceSuffix(source));
    }

    if (!modelData.skin.empty() && modelData.skin.size() != vertexCount) {
        throw std::invalid_argument("Mesh skin must cover every vertex" +
                                    SourceSuffix(source));
    }
    if (!AreValid(modelData.parts, indexCount)) {
        throw std::invalid_argument("Mesh parts must lie within its indices" +
                                    SourceSuffix(source));
    }
    for (const ModelLod& lod : modelData.lods) {
        if (!AreValid(lod.parts, indexCount)) {
            throw std::invalid_argument(
                "Mesh levels must lie within its indices" +
                SourceSuffix(source));
        }
    }

    vertexCount_ = static_cast<int>(vertexCount);
    for (const ModelVertex& vertex : modelData.vertices) {
        bounds_.Grow(glm::vec3(vertex.position[0], vertex.position[1],
                               vertex.position[2]));
    }
    jointBounds_ = JointBounds(modelData);
    // Level 0, the original, ends where the first appended level begins.
    std::size_t originalIndexCount = indexCount;
    for (const ModelLod& lod : modelData.lods) {
        for (const IndexRange& range : lod.parts) {
            originalIndexCount = std::min(
                originalIndexCount, static_cast<std::size_t>(range.firstIndex));
        }
    }
    faceCount_ = static_cast<int>(originalIndexCount / kTriangleIndexCount);
    parts_ = std::move(modelData.parts);
    if (parts_.empty()) {
        parts_.push_back(
            {.indexCount = static_cast<std::uint32_t>(originalIndexCount)});
    }
    for (const ModelPart& part : parts_) {
        partAreas_.push_back(SurfaceArea(modelData, part));
    }
    lods_ = std::move(modelData.lods);

    static_assert(std::is_standard_layout_v<ModelVertex>);
    // Upload the loader's interleaved vertices directly into immutable storage.
    glCreateBuffers(1, &VBO);
    glCreateBuffers(1, &IBO);
    if (VBO == 0 || IBO == 0) {
        throw std::runtime_error("Unable to create mesh GPU buffers" +
                                 SourceSuffix(source));
    }
    const auto vertexBytes =
        static_cast<GLsizeiptr>(vertexCount * sizeof(ModelVertex));
    if (modelData.skin.empty()) {
        glNamedBufferStorage(VBO, vertexBytes, modelData.vertices.data(), 0);
    } else {
        // The skin follows the vertices in the same buffer.
        const auto skinBytes =
            static_cast<GLsizeiptr>(vertexCount * sizeof(VertexSkin));
        glNamedBufferStorage(VBO, vertexBytes + skinBytes, nullptr,
                             GL_DYNAMIC_STORAGE_BIT);
        glNamedBufferSubData(VBO, 0, vertexBytes, modelData.vertices.data());
        glNamedBufferSubData(VBO, vertexBytes, skinBytes,
                             modelData.skin.data());
    }
    glNamedBufferStorage(
        IBO, static_cast<GLsizeiptr>(indexCount * sizeof(std::uint32_t)),
        modelData.indices.data(), 0);

    transform_ = Transform{};
}

Bounds Mesh::GetPosedBounds(std::span<const glm::mat4> jointMatrices) const {
    if (jointBounds_.empty()) {
        return bounds_;
    }
    if (jointMatrices.size() < jointBounds_.size()) {
        throw std::invalid_argument("The mesh uses more joints than given");
    }
    // A skinned vertex is a weighted average of where its joints would put
    // it, so it stays inside the box around their boxes.
    Bounds posed;
    for (std::size_t joint = 0; joint < jointBounds_.size(); ++joint) {
        posed.Grow(jointBounds_[joint].Transformed(jointMatrices[joint]));
    }
    return posed;
}

void Mesh::Render(const Camera& /*cam*/) {
    Draw(transform_, *mat, MeshShaderBindings::FromShader(*mat->GetShader()));
}

void Mesh::Draw(const Transform& transform, const Material& material,
                const MeshShaderBindings& bindings, float opacity,
                GLuint instanceBuffer, GLsizei instanceCount,
                Shader* passShader, SkinRef skin,
                std::optional<std::size_t> part, std::size_t lod) const {
    if (passShader != nullptr)
        material.UseWithShader(*passShader, opacity);
    else
        material.Use(opacity);
    DrawGeometry(transform.ModelMatrix(), transform.NormalMatrix(), bindings,
                 instanceBuffer, instanceCount, skin, part, lod);
}

void Mesh::DrawGeometry(const glm::mat4& world, const glm::mat4& normal,
                        const MeshShaderBindings& bindings,
                        GLuint instanceBuffer, GLsizei instanceCount,
                        SkinRef skin, std::optional<std::size_t> part,
                        std::size_t lod, bool baked,
                        std::optional<IndirectDraw> indirect) const {
    glUniform1i(bindings.instanced, instanceBuffer != 0);
    glUniform1i(bindings.grouped, indirect.has_value());
    glUniform1i(bindings.groupPosed, indirect.has_value());
    const bool skinned = (skin || baked) && !jointBounds_.empty();
    glUniform1i(bindings.skinned, skinned);
    if (skin && skinned) {
        skin->get().Bind();
    }

    const std::array<GLint, 8> layout{
        bindings.position,
        bindings.normal,
        bindings.uv,
        bindings.tangent,
        bindings.joints,
        bindings.weights,
        instanceBuffer != 0 ? bindings.instanceWorld : -1,
        instanceBuffer != 0 ? bindings.instanceRotation : -1};
    auto [entry, created] = vertexArrays_.try_emplace(layout);
    auto& vao = entry->second;
    if (created) {
        vao.SetBuffer(0, VBO, sizeof(ModelVertex));
        vao.SetIndices(IBO);
        vao.SetAttribute(bindings.position, 0, 3,
                         offsetof(ModelVertex, position));
        vao.SetAttribute(bindings.normal, 0, 3, offsetof(ModelVertex, normal));
        vao.SetAttribute(bindings.uv, 0, 2, offsetof(ModelVertex, uv));
        vao.SetAttribute(bindings.tangent, 0, 4,
                         offsetof(ModelVertex, tangent));
        if (!jointBounds_.empty()) {
            vao.SetBuffer(2, VBO, sizeof(VertexSkin),
                          static_cast<GLintptr>(
                              static_cast<std::size_t>(vertexCount_) *
                              sizeof(ModelVertex)));
            vao.SetIntegerAttribute(bindings.joints, 2, 4, GL_UNSIGNED_SHORT,
                                    offsetof(VertexSkin, joints));
            vao.SetAttribute(bindings.weights, 2, 4,
                             offsetof(VertexSkin, weights));
        }
        if (instanceBuffer != 0) {
            for (GLint column = 0; column < 4; ++column) {
                vao.SetAttribute(bindings.instanceWorld + column, 1, 4,
                                 column * sizeof(glm::vec4));
                vao.SetAttribute(
                    bindings.instanceRotation + column, 1, 4,
                    sizeof(glm::mat4) + column * sizeof(glm::vec4));
            }
            vao.SetDivisor(1, 1);
        }
    }
    if (instanceBuffer != 0)
        vao.SetBuffer(1, instanceBuffer, 2 * sizeof(glm::mat4));
    vao.Bind();

    glUniformMatrix4fv(bindings.world, 1, GL_FALSE, glm::value_ptr(world));
    glUniformMatrix4fv(bindings.rotation, 1, GL_FALSE, glm::value_ptr(normal));

    if (indirect) {
        // The commands name the index ranges and the share of the visible
        // list each draw reads; the group binds its command buffer.
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        glMultiDrawElementsIndirect(
            GL_TRIANGLES, GL_UNSIGNED_INT,
            reinterpret_cast<const void*>(indirect->offset),
            indirect->drawCount, indirect->stride);
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        return;
    }

    std::size_t firstIndex = 0;
    std::size_t indexCount =
        static_cast<std::size_t>(faceCount_) * kTriangleIndexCount;
    if (part) {
        if (lod == 0) {
            firstIndex = parts_.at(*part).firstIndex;
            indexCount = parts_.at(*part).indexCount;
        } else {
            const IndexRange& range = lods_.at(lod - 1).parts.at(*part);
            firstIndex = range.firstIndex;
            indexCount = range.indexCount;
        }
    } else if (lod > 0) {
        // The level's parts lie next to each other, so a whole level is one
        // range.
        const ModelLod& level = lods_.at(lod - 1);
        indexCount = 0;
        if (!level.parts.empty()) {
            firstIndex = level.parts.front().firstIndex;
            for (const IndexRange& range : level.parts) {
                indexCount += range.indexCount;
            }
        }
    }
    // OpenGL takes the offset into the index buffer as a pointer.
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
    glDrawElementsInstanced(
        GL_TRIANGLES, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT,
        reinterpret_cast<const void*>(firstIndex * sizeof(std::uint32_t)),
        instanceCount);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
}

std::size_t Mesh::SelectLod(float allowedError) const {
    std::size_t lod = 0;
    for (std::size_t index = 0; index < lods_.size(); ++index) {
        if (lods_[index].error <= allowedError) {
            lod = index + 1;
        }
    }
    return lod;
}

std::size_t Mesh::GetPartFirstIndex(std::size_t lod, std::size_t part) const {
    if (lod == 0) {
        return parts_.at(part).firstIndex;
    }
    return lods_.at(lod - 1).parts.at(part).firstIndex;
}

float Mesh::GetLodError(std::size_t lod) const {
    if (lod == 0) {
        return 0.0F;
    }
    return lods_.at(lod - 1).error;
}

std::size_t Mesh::GetNumFaces(std::size_t lod,
                              std::optional<std::size_t> part) const {
    if (part) {
        if (lod == 0) {
            return parts_.at(*part).indexCount / kTriangleIndexCount;
        }
        return lods_.at(lod - 1).parts.at(*part).indexCount /
               kTriangleIndexCount;
    }
    if (lod == 0) {
        return static_cast<std::size_t>(faceCount_);
    }
    const ModelLod& level = lods_.at(lod - 1);
    std::size_t indexCount = 0;
    for (const IndexRange& range : level.parts) {
        indexCount += range.indexCount;
    }
    return indexCount / kTriangleIndexCount;
}

int Mesh::GetNumVerts() const { return vertexCount_; }
