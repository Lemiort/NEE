#ifndef MESH_H_INCLUDED
#define MESH_H_INCLUDED
#include <glad/gl.h>

#include <array>
#include <cstddef>
#include <glm/ext/vector_float3.hpp>
#include <gsl-lite/gsl-lite.hpp>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Bounds.hpp"
#include "Camera.hpp"
#include "Material.hpp"
#include "MaterialObject.hpp"
#include "ModelLoader.hpp"
#include "SkinPalette.hpp"
#include "Transformable.hpp"
#include "VertexArray.hpp"

struct Vertex {
    glm::vec3 Pos;
    glm::vec3 UV;
    glm::vec3 Normal;
    glm::vec3 Tangent;
    Vertex() = default;
    Vertex(glm::vec3& pos, glm::vec3& uv, glm::vec3& normal, glm::vec3& tangent)
        : Pos(pos), UV(uv), Normal(normal), Tangent(tangent) {}
};

struct MeshShaderBindings {
    GLint position{};
    GLint normal{};
    GLint uv{};
    GLint tangent{};
    GLint joints{-1};
    GLint weights{-1};
    GLint world{};
    GLint rotation{};
    GLint instanceWorld{-1};
    GLint instanceRotation{-1};
    GLint instanced{-1};
    GLint skinned{-1};
    GLint grouped{-1};
    GLint groupPosed{-1};

    [[nodiscard]] static MeshShaderBindings FromShader(const Shader& shader);
};

// An indirect draw of geometry the GPU's culling pass prepared: the
// glDrawElementsIndirect commands the caller has bound, `drawCount` of
// them from byte offset `offset`, `stride` bytes apart. Each command names
// the level, part and share of the visible list it draws.
struct IndirectDraw {
    GLintptr offset{};
    GLsizei drawCount{};
    GLintptr stride{};
};

// Imports the model at `path` on the calling thread: pure CPU, no GL, so an
// async load can run it on a worker thread. Throws the exceptions the mesh
// path constructor has always thrown: an empty path is invalid, a failed
// import is a runtime error, and allocation failures are logged and
// rethrown.
ModelData LoadModelData(const std::string& path);

// LoadModelData for LoadSkinnedModel: the same contract and exceptions.
SkinnedModelData LoadSkinnedModelData(const std::string& path);

// The same for LoadAnimationClips.
std::vector<AnimationClip> LoadAnimationClipData(const std::string& path,
                                                 const Skeleton& skeleton);

class Mesh : public MaterialObject, public Transformable {
public:
    Mesh(gsl_lite::not_null<std::shared_ptr<Material>> material,
         const std::string& model);
    // Builds from already-imported data: the path constructor with its
    // LoadModelData step lifted out, so an async load imports on a worker
    // thread and constructs here on the render thread.
    Mesh(gsl_lite::not_null<std::shared_ptr<Material>> material,
         ModelData model);
    ~Mesh() override;
    Mesh(Mesh&&) noexcept = default;
    Mesh& operator=(Mesh&&) noexcept = default;
    // The triangles of the mesh at `lod` — the whole mesh, or one of its
    // parts when `part` is given; level 0 is the original.
    [[nodiscard]] std::size_t GetNumFaces(
        std::size_t lod = 0,
        std::optional<std::size_t> part = std::nullopt) const;
    [[nodiscard]] int GetNumVerts() const;
    [[nodiscard]] std::size_t GetNumLods() const noexcept {
        return lods_.size();
    }
    // The box around the model's vertices, in model space.
    [[nodiscard]] const Bounds& GetBounds() const noexcept { return bounds_; }
    // The same box after `jointMatrices` pose the mesh; GetBounds for a mesh
    // without a skeleton. Throws std::invalid_argument when the mesh uses more
    // joints than given.
    [[nodiscard]] Bounds GetPosedBounds(
        std::span<const glm::mat4> jointMatrices) const;
    // Its parts, each of which can be drawn with a material of its own; at
    // least one.
    [[nodiscard]] std::span<const ModelPart> GetParts() const noexcept {
        return parts_;
    }
    // The surface area of `part` in the original, before posing. Throws
    // std::out_of_range past the last part.
    [[nodiscard]] float GetPartArea(std::size_t part) const {
        return partAreas_.at(part);
    }
    void SetMaterial(std::shared_ptr<Material> material) override;
    void Render(const Camera& cam) override;
    // Without `skin` a mesh with a skeleton draws as stored in its file;
    // without `part` all parts draw in the one material.
    void Draw(const Transform& transform, const Material& material,
              const MeshShaderBindings& bindings, float opacity = 1.0F,
              GLuint instanceBuffer = 0, GLsizei instanceCount = 1,
              Shader* passShader = nullptr, SkinRef skin = std::nullopt,
              std::optional<std::size_t> part = std::nullopt,
              std::size_t lod = 0) const;
    // The geometry of the mesh, or of one of its parts, drawn with the
    // shader already in use and the matrices the caller has worked out. With
    // `baked`, the pose comes from the baked joint matrices and instance
    // poses the caller has bound. With `indirect`, the geometry the
    // commands describe draws instead, grouped: the shader reads the
    // instance's matrices and pose from the group's buffers.
    void DrawGeometry(
        const glm::mat4& world, const glm::mat4& normal,
        const MeshShaderBindings& bindings, GLuint instanceBuffer,
        GLsizei instanceCount, SkinRef skin, std::optional<std::size_t> part,
        std::size_t lod = 0, bool baked = false,
        std::optional<IndirectDraw> indirect = std::nullopt) const;
    // The last level whose error is not larger than `allowedError`, in the
    // model's units; level 0 is the original.
    [[nodiscard]] std::size_t SelectLod(float allowedError) const;
    // Where the triangles of `part` at `lod` begin in the index buffer,
    // with the same indexing as GetNumFaces.
    [[nodiscard]] std::size_t GetPartFirstIndex(std::size_t lod,
                                                std::size_t part) const;
    // How far level `lod` strays from the original, in the model's units;
    // level 0 does not stray. Throws std::out_of_range past the last level.
    [[nodiscard]] float GetLodError(std::size_t lod) const;

private:
    // Validation, bounds and GPU upload shared by both constructors;
    // `source` names the model in the limit and buffer failures when the
    // caller knows it.
    void InitFromModelData(ModelData&& modelData, const std::string& source);
    // Attribute locations can differ for custom pass shaders. Cache each layout
    // once, including separate layouts for individual and instanced draws.
    mutable std::map<std::array<GLint, 8>, VertexArray> vertexArrays_;
    Bounds bounds_;
    // For each joint, the box around the vertices it moves, before posing.
    std::vector<Bounds> jointBounds_;
    std::vector<ModelPart> parts_;
    std::vector<float> partAreas_;
    // Simpler levels, as BuildLods appended them to the indices; level 0,
    // the original, is not among them.
    std::vector<ModelLod> lods_;
    // The triangles of level 0, the whole mesh's original detail.
    int faceCount_{};
    int vertexCount_{};
};
#endif  // MESH_H_INCLUDED
