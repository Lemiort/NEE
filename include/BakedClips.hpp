#ifndef BAKED_CLIPS_HPP_INCLUDED
#define BAKED_CLIPS_HPP_INCLUDED

#include <glad/gl.h>

#include <cstddef>
#include <cstdint>
#include <glm/ext/matrix_float4x4.hpp>
#include <span>
#include <vector>

#include "Animation.hpp"
#include "Bounds.hpp"

class Mesh;

// One baked clip: where its frames start in the baked matrices, how many
// there are, how long the clip is, and the box around the mesh in all of
// its frames.
struct BakedClip {
    std::size_t firstFrame{};
    std::size_t frameCount{};
    float durationSeconds{};
    // In model space.
    Bounds bounds;
};

// Samples every clip of `animations` 30 times a second into joint matrices,
// clip after clip, and fills `clips` with one entry per clip. Frame `f` of a
// clip is sampled at `f * duration / frameCount`, so the last frame blends
// into the first. Pure CPU, so it can run where models load.
[[nodiscard]] std::vector<glm::mat4> BakeAnimationSet(
    const AnimationSet& animations, std::vector<BakedClip>& clips);

// One instance's pose, as shaders/skinning.glsl reads it.
struct InstancePose {
    std::uint32_t
        firstJoint{};  // where the current frame starts in jointMatrices
    std::uint32_t secondJoint{};  // where the next frame starts
    float blend{};                // 0 shows only the current frame
    float padding{};  // keeps the struct at 16 bytes, as std430 lays it out
};
static_assert(sizeof(InstancePose) == 16);

// The shader storage binding shaders/skinning.glsl reads instance poses
// from. Baked draws bind one pose per instance; SkinPalette draws bind one
// pose of zeros, so the shader has a single path.
inline constexpr GLuint kPoseBinding = 2;

// The baked joint matrices of an AnimationSet on the GPU, in one buffer that
// every character playing the clips shares. Immutable once built; create and
// destroy it while the OpenGL context is current.
class BakedClips {
public:
    // Bakes every clip and uploads it. `mesh` gives the box around the posed
    // mesh of each of the clip's frames. Throws std::length_error when the
    // matrices would exceed GL_MAX_SHADER_STORAGE_BLOCK_SIZE.
    BakedClips(const AnimationSet& animations, const Mesh& mesh);
    ~BakedClips();
    BakedClips(const BakedClips&) = delete;
    BakedClips& operator=(const BakedClips&) = delete;
    BakedClips(BakedClips&& other) noexcept;
    BakedClips& operator=(BakedClips&& other) noexcept;

    // The shader storage binding shaders/skinning.glsl reads joint matrices
    // from.
    static constexpr GLuint kBinding = 1;

    void Bind() const;
    // The buffer of joint matrices, which tells one set of clips from another.
    [[nodiscard]] GLuint GetBuffer() const noexcept { return buffer_; }
    [[nodiscard]] std::size_t GetClipCount() const noexcept {
        return clips_.size();
    }
    // The box around the mesh in all frames of clip `clip`, for culling.
    // Throws std::out_of_range when there is no such clip.
    [[nodiscard]] const Bounds& GetClipBounds(std::size_t clip) const;
    // The clips' baked shape: where each clip's frames start in the joint
    // matrices, how many frames and joints there are, for shaders that work
    // a group's poses out from clip and time.
    [[nodiscard]] std::span<const BakedClip> GetClips() const noexcept {
        return clips_;
    }
    [[nodiscard]] std::size_t GetJointCount() const noexcept {
        return jointCount_;
    }
    // The pose of `seconds` into clip `clip`: the two frames the time falls
    // between and how far into the first. Time wraps around at the end of
    // the clip. Throws std::out_of_range when there is no such clip.
    [[nodiscard]] InstancePose SamplePose(std::size_t clip,
                                          float seconds) const;

private:
    GLuint buffer_{};
    std::size_t jointCount_{};
    std::vector<BakedClip> clips_;
};

#endif  // BAKED_CLIPS_HPP_INCLUDED
