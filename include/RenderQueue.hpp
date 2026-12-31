#ifndef RENDER_QUEUE_HPP_INCLUDED
#define RENDER_QUEUE_HPP_INCLUDED

#include <cstddef>
#include <functional>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float3.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "BakedClips.hpp"
#include "Bounds.hpp"
#include "SkinPalette.hpp"
#include "Text2D.hpp"
#include "Transform.hpp"

class Billboard;
class InstanceGroup;
class Material;
class Mesh;
class MeshBatch;
class ParticleSystem;

enum class RenderLayer { Opaque, Transparent, Overlay };

// Which baked clip a character plays, and the time into it.
struct BakedPose {
    std::reference_wrapper<const BakedClips> clips;
    std::size_t clip;
    float seconds;
};

// One submitted instance group and the frame's animation time, which every
// instance's start seconds gains. The queue borrows the group.
struct InstanceGroupCommand {
    std::reference_wrapper<const InstanceGroup> group;
    float seconds;
};

// Commands reference low-level render objects, never game-domain objects.
// The queue does not own referenced meshes, skins or billboards; their owners
// must keep them alive until the frame has been executed. Update a skin
// before submitting it with a mesh: its bounds are read then.
struct MeshRenderCommand {
    std::reference_wrapper<const Mesh> mesh;
    Transform transform;
    std::shared_ptr<const Material> material;
    RenderLayer layer{RenderLayer::Opaque};
    float opacity{1.0F};
    SkinRef skin{};
    // The pose from baked clips, when the character plays baked animations
    // instead of a SkinPalette.
    std::optional<BakedPose> baked{};
    // Index into Mesh::GetParts; none draws the whole mesh.
    std::optional<std::size_t> part{};
    // Work matrices and the bounds in world space, worked out at submission.
    glm::mat4 world;
    glm::mat4 normal;
    Bounds worldBounds;
};

struct BillboardRenderCommand {
    std::reference_wrapper<const Billboard> billboard;
    glm::vec3 position{0.0F};
    RenderLayer layer{RenderLayer::Transparent};
};

// Particles are drawn with the transparent layer, after its meshes.
struct ParticleRenderCommand {
    std::reference_wrapper<const ParticleSystem> particles;
};

struct TextRenderCommand {
    FontLine2d text;
    RenderLayer layer{RenderLayer::Overlay};
};

struct DebugLineRenderCommand {
    glm::vec3 start{0.0F};
    glm::vec3 end{0.0F};
    glm::vec3 color{1.0F};
    RenderLayer layer{RenderLayer::Overlay};
};

class RenderQueue {
public:
    void SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                          std::shared_ptr<const Material> material,
                          SkinRef skin = std::nullopt);
    // The same, with the pose from baked clips instead of a skin.
    void SubmitOpaqueMesh(const Mesh& mesh, const Transform& transform,
                          std::shared_ptr<const Material> material,
                          BakedPose pose);
    // Each part of the mesh in its own material, in the order of
    // Mesh::GetParts; a null material leaves its part out. Every part is a
    // mesh of its own in RenderStatistics. Throws std::invalid_argument
    // unless there is one material per part.
    void SubmitOpaqueMesh(
        const Mesh& mesh, const Transform& transform,
        std::span<const std::shared_ptr<const Material>> materials,
        SkinRef skin = std::nullopt);
    // The same, with the pose from baked clips instead of a skin.
    void SubmitOpaqueMesh(
        const Mesh& mesh, const Transform& transform,
        std::span<const std::shared_ptr<const Material>> materials,
        BakedPose pose);
    void SubmitTransparentMesh(const Mesh& mesh, const Transform& transform,
                               std::shared_ptr<const Material> material,
                               float opacity, SkinRef skin = std::nullopt);
    void SubmitBillboard(const Billboard& billboard, const glm::vec3& position);
    // A batch of static instances, drawn opaque. The queue borrows it.
    void SubmitOpaqueBatch(const MeshBatch& batch);
    // Many copies of one mesh, drawn opaque; `seconds` is the frame's
    // animation time. The queue borrows the group.
    void SubmitInstances(const InstanceGroup& group, float seconds);
    void SubmitParticles(const ParticleSystem& particles);
    void SubmitText(FontLine2d text);
    void SubmitDebugLine(const DebugLineRenderCommand& line);

    void Clear() noexcept;
    void ClearText() noexcept;
    void ClearDebugLines() noexcept;

    [[nodiscard]] std::span<const MeshRenderCommand> GetOpaqueMeshes()
        const noexcept;
    [[nodiscard]] std::span<const MeshRenderCommand> GetTransparentMeshes()
        const noexcept;
    // The meshes the shadow passes draw; their commands carry no material,
    // which the depth shader ignores anyway.
    [[nodiscard]] std::span<const MeshRenderCommand> GetDepthMeshes()
        const noexcept;
    [[nodiscard]] std::span<const BillboardRenderCommand> GetBillboards()
        const noexcept;
    [[nodiscard]] std::span<const std::reference_wrapper<const MeshBatch>>
    GetOpaqueBatches() const noexcept;
    [[nodiscard]] std::span<const InstanceGroupCommand> GetInstances()
        const noexcept;
    [[nodiscard]] std::span<const ParticleRenderCommand> GetParticles()
        const noexcept;
    [[nodiscard]] std::span<const TextRenderCommand> GetText() const noexcept;
    [[nodiscard]] std::span<const DebugLineRenderCommand> GetDebugLines()
        const noexcept;

private:
    // Work out the command's matrices and bounds and queue it for the opaque
    // and the shadow passes, whole or once per part.
    void SubmitWhole(MeshRenderCommand command);
    void SubmitParts(
        MeshRenderCommand command,
        std::span<const std::shared_ptr<const Material>> materials);

    std::vector<MeshRenderCommand> opaqueMeshes_;
    std::vector<MeshRenderCommand> transparentMeshes_;
    std::vector<MeshRenderCommand> depthMeshes_;
    std::vector<BillboardRenderCommand> billboards_;
    std::vector<ParticleRenderCommand> particles_;
    std::vector<std::reference_wrapper<const MeshBatch>> opaqueBatches_;
    std::vector<InstanceGroupCommand> instances_;
    std::vector<TextRenderCommand> text_;
    std::vector<DebugLineRenderCommand> debugLines_;
};

#endif  // RENDER_QUEUE_HPP_INCLUDED
