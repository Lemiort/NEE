#include "Animation.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <glm/common.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace {
glm::vec3 Interpolate(const glm::vec3& from, const glm::vec3& to, float alpha) {
    return glm::mix(from, to, alpha);
}

glm::quat Interpolate(const glm::quat& from, const glm::quat& to, float alpha) {
    return glm::slerp(from, to, alpha);
}

template <typename T>
T SampleKeys(const std::vector<Keyframe<T>>& keys, float seconds,
             const T& rest) {
    if (keys.empty()) {
        return rest;
    }
    const auto next =
        std::ranges::upper_bound(keys, seconds, {}, &Keyframe<T>::seconds);
    if (next == keys.begin()) {
        return next->value;
    }
    const Keyframe<T>& previous = *std::prev(next);
    if (next == keys.end() || previous.hold) {
        return previous.value;
    }
    return Interpolate(
        previous.value, next->value,
        (seconds - previous.seconds) / (next->seconds - previous.seconds));
}
}  // namespace

glm::mat4 NodeTransform::Matrix() const {
    return glm::translate(glm::mat4(1.0F), translation) *
           glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0F), scale);
}

std::optional<std::size_t> AnimationSet::FindClip(std::string_view name) const {
    const auto found = std::ranges::find(clips, name, &AnimationClip::name);
    if (found == clips.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(clips.begin(), found));
}

Pose RestPose(const Skeleton& skeleton) {
    Pose pose;
    pose.reserve(skeleton.nodes.size());
    for (const SkeletonNode& node : skeleton.nodes) {
        pose.push_back(node.rest);
    }
    return pose;
}

Pose SampleClip(const Skeleton& skeleton, const AnimationClip& clip,
                float seconds) {
    Pose pose = RestPose(skeleton);
    for (const NodeTrack& track : clip.tracks) {
        NodeTransform& node = pose.at(track.node);
        node.translation =
            SampleKeys(track.translations, seconds, node.translation);
        node.rotation = SampleKeys(track.rotations, seconds, node.rotation);
        node.scale = SampleKeys(track.scales, seconds, node.scale);
    }
    return pose;
}

Pose BlendPoses(const Pose& from, const Pose& to, float weight) {
    if (from.size() != to.size()) {
        throw std::invalid_argument("Blended poses must share a skeleton");
    }
    Pose pose;
    pose.reserve(from.size());
    for (std::size_t node = 0; node < from.size(); ++node) {
        pose.push_back(
            {.translation = Interpolate(from[node].translation,
                                        to[node].translation, weight),
             .rotation =
                 Interpolate(from[node].rotation, to[node].rotation, weight),
             .scale = Interpolate(from[node].scale, to[node].scale, weight)});
    }
    return pose;
}

std::vector<glm::mat4> ComputeJointMatrices(const Skeleton& skeleton,
                                            const Pose& pose) {
    if (pose.size() != skeleton.nodes.size()) {
        throw std::invalid_argument("The pose belongs to another skeleton");
    }
    std::vector<glm::mat4> nodes;
    nodes.reserve(pose.size());
    for (std::size_t node = 0; node < pose.size(); ++node) {
        const auto parent = skeleton.nodes[node].parent;
        const glm::mat4 local = pose[node].Matrix();
        nodes.push_back(parent ? nodes.at(*parent) * local : local);
    }
    std::vector<glm::mat4> joints;
    joints.reserve(skeleton.joints.size());
    for (const SkinJoint& joint : skeleton.joints) {
        joints.push_back(nodes.at(joint.node) * joint.inverseBind);
    }
    return joints;
}

Animator::Animator(std::shared_ptr<const AnimationSet> animations)
    : animations_(std::move(animations)) {
    if (animations_ == nullptr) {
        throw std::invalid_argument("An animator requires an animation set");
    }
}

float Animator::Layer::Weight() const {
    return fadeElapsed >= fadeSeconds ? 1.0F : fadeElapsed / fadeSeconds;
}

void Animator::Play(std::size_t clip, float fadeSeconds, bool loop) {
    if (clip >= animations_->clips.size()) {
        throw std::out_of_range("The animation set has no such clip");
    }
    if (fadeSeconds <= 0.0F) {
        layers_.clear();
    }
    layers_.push_back({.clip = clip,
                       .loop = loop,
                       .fadeSeconds = std::max(fadeSeconds, 0.0F)});
}

void Animator::Advance(float seconds) {
    for (Layer& layer : layers_) {
        const float duration = animations_->clips[layer.clip].durationSeconds;
        layer.seconds += seconds;
        layer.fadeElapsed += seconds;
        if (duration <= 0.0F) {
            layer.seconds = 0.0F;
        } else if (layer.loop) {
            layer.seconds -= duration * std::floor(layer.seconds / duration);
        } else {
            layer.seconds = std::clamp(layer.seconds, 0.0F, duration);
        }
    }
    // Whatever lies under a fully faded-in layer no longer shows.
    const auto covering = std::ranges::find(layers_.rbegin(), layers_.rend(),
                                            1.0F, &Layer::Weight);
    if (covering != layers_.rend()) {
        layers_.erase(layers_.begin(), std::prev(covering.base()));
    }
}

Pose Animator::GetPose() const {
    Pose pose = RestPose(animations_->skeleton);
    for (const Layer& layer : layers_) {
        Pose sampled =
            SampleClip(animations_->skeleton, animations_->clips[layer.clip],
                       layer.seconds);
        const float weight = layer.Weight();
        pose = weight >= 1.0F ? std::move(sampled)
                              : BlendPoses(pose, sampled, weight);
    }
    return pose;
}
