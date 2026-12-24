#ifndef ANIMATION_HPP_INCLUDED
#define ANIMATION_HPP_INCLUDED

#include <cstddef>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/quaternion_float.hpp>
#include <glm/ext/vector_float3.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Skeletal animation on the CPU: no GL, so it can run on the simulation
// thread. SkinPalette carries the resulting joint matrices to the GPU.

// A node's transform relative to its parent.
struct NodeTransform {
    glm::vec3 translation{0.0F};
    glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
    glm::vec3 scale{1.0F};

    [[nodiscard]] glm::mat4 Matrix() const;
};

// One transform per skeleton node, in the skeleton's node order.
using Pose = std::vector<NodeTransform>;

struct SkeletonNode {
    std::string name;
    // Index of the parent, always smaller than the node's own; none for a
    // root.
    std::optional<std::size_t> parent;
    NodeTransform rest;
};

// What vertices are bound to: a node, and the matrix from the mesh's space to
// the node's at the time of binding.
struct SkinJoint {
    std::size_t node{};
    glm::mat4 inverseBind{1.0F};
};

struct Skeleton {
    std::vector<SkeletonNode> nodes;
    // Indexed by VertexSkin::joints.
    std::vector<SkinJoint> joints;
};

template <typename T>
struct Keyframe {
    float seconds{};
    T value{};
    // Keep this value until the next key instead of interpolating to it.
    bool hold{false};
};

// The keys that move one node, each list in time order. An empty list leaves
// that part of the node's transform at rest.
struct NodeTrack {
    std::size_t node{};
    std::vector<Keyframe<glm::vec3>> translations;
    std::vector<Keyframe<glm::quat>> rotations;
    std::vector<Keyframe<glm::vec3>> scales;
};

struct AnimationClip {
    std::string name;
    float durationSeconds{};
    std::vector<NodeTrack> tracks;
};

// A skeleton and the clips made for it; immutable once loaded, so any number
// of Animators can share one.
struct AnimationSet {
    Skeleton skeleton;
    std::vector<AnimationClip> clips;

    [[nodiscard]] std::optional<std::size_t> FindClip(
        std::string_view name) const;
};

[[nodiscard]] Pose RestPose(const Skeleton& skeleton);

// The clip's pose at a time, clamped to its first and last keys.
[[nodiscard]] Pose SampleClip(const Skeleton& skeleton,
                              const AnimationClip& clip, float seconds);

// `from` at weight 0, `to` at weight 1. Both must be poses of one skeleton.
[[nodiscard]] Pose BlendPoses(const Pose& from, const Pose& to, float weight);

// For each joint, the matrix that moves vertices from the mesh's space to
// where `pose` puts them in model space.
[[nodiscard]] std::vector<glm::mat4> ComputeJointMatrices(
    const Skeleton& skeleton, const Pose& pose);

// Plays one character's clips, cross-fading when the clip changes.
class Animator {
public:
    explicit Animator(std::shared_ptr<const AnimationSet> animations);

    // Starts `clip` from its beginning, fading over from whatever is playing.
    // A clip that does not loop stops at its last frame. Throws
    // std::out_of_range when the set has no such clip.
    void Play(std::size_t clip, float fadeSeconds = 0.0F, bool loop = true);
    void Advance(float seconds);
    // The rest pose until the first Play.
    [[nodiscard]] Pose GetPose() const;

private:
    struct Layer {
        std::size_t clip{};
        bool loop{true};
        float seconds{};
        float fadeSeconds{};
        float fadeElapsed{};

        [[nodiscard]] float Weight() const;
    };

    std::shared_ptr<const AnimationSet> animations_;
    // Oldest first; each fades in over the ones before it, so a clip started
    // in the middle of a fade does not make the pose jump.
    std::vector<Layer> layers_;
};

#endif  // ANIMATION_HPP_INCLUDED
