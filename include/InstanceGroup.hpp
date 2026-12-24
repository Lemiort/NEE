#ifndef INSTANCE_GROUP_HPP_INCLUDED
#define INSTANCE_GROUP_HPP_INCLUDED

#include <glad/gl.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/ext/vector_float3.hpp>
#include <memory>
#include <span>
#include <vector>

class BakedClips;
class Material;
class Mesh;

// One copy of the group's mesh, as the shaders read it: eight 32-bit words,
// the quaternion's four int16 components two to a word, little-endian.
struct GroupInstance {
    glm::vec3 position;
    float scale;
    std::array<std::int16_t, 4> rotation;  // quaternion, xyzw, 32767 is 1
    std::uint32_t clip;
    float startSeconds;
};
static_assert(sizeof(GroupInstance) == 32);

// The shader storage bindings the group's buffers ride: the instances, the
// visible lists and counts, and the indirect draw commands.
inline constexpr GLuint kInstanceBinding = 3;
inline constexpr GLuint kVisibleBinding = 4;
inline constexpr GLuint kIndirectBinding = 5;

// The culling shader carries the levels' errors and the clips' data as
// uniforms; a group may not go past these.
inline constexpr std::size_t kMaxGroupLods = 8;
inline constexpr std::size_t kMaxGroupClips = 16;

// Many copies of one mesh in one material per part, submitted as a single
// item with RenderQueue::SubmitInstances: a compute shader culls the
// instances for each view and picks their level, and the draws read the
// result. The mesh is borrowed and must outlive the group; the group keeps
// the materials alive. Create, update and destroy it while the OpenGL
// context is current.
class InstanceGroup {
public:
    // One material per part, in the order of Mesh::GetParts; every part must
    // have one. Throws std::invalid_argument unless the materials fit and
    // the mesh's levels stay within the group's limits.
    InstanceGroup(const Mesh& mesh,
                  std::span<const std::shared_ptr<const Material>> materials);
    // The same, with `clips` posing the instances: each plays the clip its
    // instance names. Throws std::invalid_argument also when the clips go
    // past the group's limits.
    InstanceGroup(const Mesh& mesh,
                  std::span<const std::shared_ptr<const Material>> materials,
                  std::reference_wrapper<const BakedClips> clips);
    ~InstanceGroup();
    InstanceGroup(const InstanceGroup&) = delete;
    InstanceGroup& operator=(const InstanceGroup&) = delete;
    InstanceGroup(InstanceGroup&& other) noexcept;
    InstanceGroup& operator=(InstanceGroup&& other) noexcept;

    // Replaces all instances. Throws std::length_error when a buffer would
    // exceed GL_MAX_SHADER_STORAGE_BLOCK_SIZE and std::out_of_range when an
    // instance plays a clip the group does not have.
    void Update(std::span<const GroupInstance> instances);

    [[nodiscard]] const Mesh& GetMesh() const noexcept { return mesh_.get(); }
    [[nodiscard]] std::size_t GetPartCount() const noexcept {
        return partCount_;
    }
    // The material of `part`. Throws std::out_of_range past the last part.
    [[nodiscard]] const Material& GetPartMaterial(std::size_t part) const;
    [[nodiscard]] const BakedClips* GetClips() const noexcept { return clips_; }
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
    // The colour the group's dots draw with: each part's base colour times
    // the smallest mip level of its texture, weighted by the part's area.
    [[nodiscard]] glm::vec3 GetAverageColor() const noexcept {
        return averageColor_;
    }

    // Binds the group's buffers to their bindings; the indirect commands
    // buffer also serves as the draw's command buffer.
    void Bind() const;
    // Zeroes the per-level counts, ready for the next culling.
    void ResetCounts() const;
    // The buffer the culling writes the counts and the visible lists to, so
    // tests can read them back: the count of every level and of the dots,
    // then one list per level and the dots' list, each with room for every
    // instance.
    [[nodiscard]] GLuint GetVisibleBuffer() const noexcept {
        return visibleBuffer_;
    }

private:
    void Init(std::span<const std::shared_ptr<const Material>> materials,
              const BakedClips* clips);
    // (Re)fills the indirect commands with everything but the counts, which
    // the GPU copies in after each culling.
    void FillIndirectCommands() const;

    std::reference_wrapper<const Mesh> mesh_;
    std::vector<std::shared_ptr<const Material>> materials_;
    const BakedClips* clips_{};
    std::size_t partCount_{};
    std::size_t levelCount_{};
    std::size_t instanceCount_{};
    glm::vec3 sphereCenter_{};
    float sphereRadius_{};
    float boundsHeight_{};
    glm::vec3 averageColor_{};
    std::vector<float> lodErrors_;
    std::vector<std::uint32_t> zeroCounts_;
    GLuint instanceBuffer_{};
    GLuint visibleBuffer_{};
    GLuint indirectBuffer_{};
    std::size_t visibleCapacity_{};
};

#endif  // INSTANCE_GROUP_HPP_INCLUDED