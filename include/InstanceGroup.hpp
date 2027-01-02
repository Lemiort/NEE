#ifndef INSTANCE_GROUP_HPP_INCLUDED
#define INSTANCE_GROUP_HPP_INCLUDED

#include <glad/gl.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/ext/vector_float3.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class BakedClips;
class Material;
class Mesh;

using BakedClipsRef = std::optional<std::reference_wrapper<const BakedClips>>;

// One copy of the group's mesh, as the shaders read it: eight 32-bit words,
// the quaternion's four int16 components two to a word, little-endian.
struct GroupInstance {
    glm::vec3 position;
    float scale;
    // A quaternion, xyzw, where 32767 is 1; the default does not turn.
    std::array<std::int16_t, 4> rotation{0, 0, 0, 32767};
    std::uint32_t clip;
    float startSeconds;
};
static_assert(sizeof(GroupInstance) == 32);

// The shader storage bindings the group's buffers ride: the instances, the
// visible lists and counts, the indirect draw commands, and the materials of
// the dots.
inline constexpr GLuint kInstanceBinding = 3;
inline constexpr GLuint kVisibleBinding = 4;
inline constexpr GLuint kIndirectBinding = 5;
inline constexpr GLuint kDotMaterialBinding = 6;

// The culling shader carries the levels' errors and the clips' data as
// uniforms; a group may not go past these.
inline constexpr std::size_t kMaxGroupLods = 8;
inline constexpr std::size_t kMaxGroupClips = 32;

// The culling shader's local_size_x.
inline constexpr std::size_t kCullWorkGroupSize = 256;

// Many copies of one mesh in one material per part, submitted as a single
// item with RenderQueue::SubmitInstances: a compute shader culls the
// instances for each view and picks their level, and the draws read the
// result. The mesh is borrowed and must outlive the group; the group keeps
// the materials alive. Create, update and destroy it while the OpenGL
// context is current.
class InstanceGroup {
public:
    // One material per part, in the order of Mesh::GetParts; every part must
    // have one. With `clips`, each instance plays the clip it names. Throws
    // std::invalid_argument unless the materials fit and the mesh's levels
    // and the clips stay within the group's limits.
    InstanceGroup(const Mesh& mesh,
                  std::span<const std::shared_ptr<const Material>> materials,
                  BakedClipsRef clips = std::nullopt);
    ~InstanceGroup();
    InstanceGroup(const InstanceGroup&) = delete;
    InstanceGroup& operator=(const InstanceGroup&) = delete;
    InstanceGroup(InstanceGroup&& other) noexcept;
    InstanceGroup& operator=(InstanceGroup&& other) noexcept;

    // Replaces all instances. Throws std::length_error when there are more
    // than a buffer (GL_MAX_SHADER_STORAGE_BLOCK_SIZE) or the culling
    // (GL_MAX_COMPUTE_WORK_GROUP_COUNT) can take and std::out_of_range when an
    // instance plays a clip the group does not have.
    void Update(std::span<const GroupInstance> instances);

    [[nodiscard]] const Mesh& GetMesh() const noexcept { return mesh_.get(); }
    [[nodiscard]] std::size_t GetPartCount() const noexcept {
        return partCount_;
    }
    // The material of `part`. Throws std::out_of_range past the last part.
    [[nodiscard]] const Material& GetPartMaterial(std::size_t part) const;
    [[nodiscard]] BakedClipsRef GetClips() const noexcept { return clips_; }
    [[nodiscard]] std::size_t GetInstanceCount() const noexcept {
        return instanceCount_;
    }
    // The indirect commands cover one per level and part.
    [[nodiscard]] std::size_t GetLevelCount() const noexcept {
        return levelCount_;
    }
    // The bounding sphere of the group's bounds, in model space: culling
    // moves its centre and scales its radius by each instance.
    [[nodiscard]] const glm::vec3& GetSphereCenter() const noexcept {
        return sphereCenter_;
    }
    [[nodiscard]] float GetSphereRadius() const noexcept {
        return sphereRadius_;
    }
    // The vertical extent of the group's bounds, in model units: an
    // instance's dots are sized by it times the instance's scale.
    [[nodiscard]] float GetBoundsHeight() const noexcept {
        return boundsHeight_;
    }
    // How far each simpler level strays from the original, in the model's
    // units; one entry per level past the first.
    [[nodiscard]] std::span<const float> GetLodErrors() const noexcept {
        return lodErrors_;
    }

    // Binds the group's buffers to their bindings; the indirect commands
    // buffer also serves as the draw's command buffer.
    void Bind() const;
    // Zeroes the per-level counts, ready for the next culling.
    void ResetCounts() const;
    // The buffer the culling writes the counts and the visible lists to. Every
    // group has its own, which tells one group from another, and tests can
    // read the results back: the count of every level and of the dots,
    // then one list per level and the dots' list, each with room for every
    // instance.
    [[nodiscard]] GLuint GetVisibleBuffer() const noexcept {
        return visibleBuffer_;
    }

private:
    // (Re)fills the indirect commands with everything but the counts, which
    // the GPU copies in after each culling.
    void FillIndirectCommands() const;
    // Fills the dots' materials: each part's, its textures averaged. A dot
    // takes one of them, as often as the part's share of the surface, so
    // metal and glowing parts are not averaged away.
    void FillDotMaterials() const;

    std::reference_wrapper<const Mesh> mesh_;
    std::vector<std::shared_ptr<const Material>> materials_;
    BakedClipsRef clips_;
    std::size_t partCount_{};
    std::size_t levelCount_{};
    std::size_t instanceCount_{};
    glm::vec3 sphereCenter_{};
    float sphereRadius_{};
    float boundsHeight_{};
    std::vector<float> lodErrors_;
    std::vector<std::uint32_t> zeroCounts_;
    GLuint instanceBuffer_{};
    GLuint visibleBuffer_{};
    GLuint indirectBuffer_{};
    GLuint dotMaterialBuffer_{};
    std::size_t visibleCapacity_{};
};

#endif  // INSTANCE_GROUP_HPP_INCLUDED
