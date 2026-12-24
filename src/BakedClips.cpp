#include "BakedClips.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "Mesh.hpp"

namespace {
constexpr float kFramesPerSecond = 30.0F;
}  // namespace

std::vector<glm::mat4> BakeAnimationSet(const AnimationSet& animations,
                                        std::vector<BakedClip>& clips) {
    std::vector<glm::mat4> matrices;
    std::size_t firstFrame = 0;
    for (const AnimationClip& clip : animations.clips) {
        const std::size_t frameCount = std::max<std::size_t>(
            1, static_cast<std::size_t>(
                   std::ceil(clip.durationSeconds * kFramesPerSecond)));
        clips.push_back({.firstFrame = firstFrame,
                         .frameCount = frameCount,
                         .durationSeconds = clip.durationSeconds});
        firstFrame += frameCount;
        const std::size_t jointCount = animations.skeleton.joints.size();
        matrices.reserve(matrices.size() + frameCount * jointCount);
        for (std::size_t frame = 0; frame < frameCount; ++frame) {
            const float seconds = static_cast<float>(frame) *
                                  clip.durationSeconds /
                                  static_cast<float>(frameCount);
            const std::vector<glm::mat4> joints = ComputeJointMatrices(
                animations.skeleton,
                SampleClip(animations.skeleton, clip, seconds));
            matrices.insert(matrices.end(), joints.begin(), joints.end());
        }
    }
    return matrices;
}

BakedClips::BakedClips(const AnimationSet& animations, const Mesh& mesh) {
    std::vector<BakedClip> clips;
    const std::vector<glm::mat4> matrices = BakeAnimationSet(animations, clips);
    jointCount_ = animations.skeleton.joints.size();
    for (BakedClip& clip : clips) {
        for (std::size_t frame = 0; frame < clip.frameCount; ++frame) {
            const std::size_t first = (clip.firstFrame + frame) * jointCount_;
            clip.bounds.Grow(
                mesh.GetPosedBounds({matrices.data() + first, jointCount_}));
        }
    }
    clips_ = std::move(clips);

    GLint maxStorage = 0;
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxStorage);
    if (matrices.size() >
        static_cast<std::size_t>(maxStorage) / sizeof(glm::mat4)) {
        throw std::length_error("Baked clips exceed the shader storage limit");
    }
    glCreateBuffers(1, &buffer_);
    if (buffer_ == 0) {
        throw std::runtime_error("Cannot create baked clips buffer");
    }
    glNamedBufferData(
        buffer_, static_cast<GLsizeiptr>(matrices.size() * sizeof(glm::mat4)),
        matrices.data(), GL_STATIC_DRAW);
}

BakedClips::~BakedClips() {
    if (buffer_ != 0) {
        glDeleteBuffers(1, &buffer_);
    }
}

BakedClips::BakedClips(BakedClips&& other) noexcept
    : buffer_(std::exchange(other.buffer_, 0)),
      jointCount_(std::exchange(other.jointCount_, 0)),
      clips_(std::move(other.clips_)) {}

BakedClips& BakedClips::operator=(BakedClips&& other) noexcept {
    if (this != &other) {
        if (buffer_ != 0) {
            glDeleteBuffers(1, &buffer_);
        }
        buffer_ = std::exchange(other.buffer_, 0);
        jointCount_ = std::exchange(other.jointCount_, 0);
        clips_ = std::move(other.clips_);
    }
    return *this;
}

void BakedClips::Bind() const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kBinding, buffer_);
}

const Bounds& BakedClips::GetClipBounds(std::size_t clip) const {
    return clips_.at(clip).bounds;
}

InstancePose BakedClips::SamplePose(std::size_t clip, float seconds) const {
    const BakedClip& info = clips_.at(clip);
    InstancePose pose;
    std::size_t frame = 0;
    if (info.durationSeconds > 0.0F) {
        // Where the time falls between the clip's frames, wrapped around.
        const float frames = static_cast<float>(info.frameCount);
        float across = seconds * frames / info.durationSeconds;
        across = std::fmod(across, frames);
        if (across < 0.0F) {
            across += frames;
        }
        // Rounding can land the sum above on the frame past the last.
        frame = std::min(static_cast<std::size_t>(across), info.frameCount - 1);
        pose.blend = across - static_cast<float>(frame);
    }
    pose.firstJoint =
        static_cast<std::uint32_t>((info.firstFrame + frame) * jointCount_);
    pose.secondJoint = static_cast<std::uint32_t>(
        (info.firstFrame + (frame + 1) % info.frameCount) * jointCount_);
    return pose;
}
