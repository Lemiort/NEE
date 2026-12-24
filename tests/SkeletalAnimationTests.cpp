#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_float4.hpp>
#include <glm/geometric.hpp>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "Animation.hpp"
#include "ModelLoader.hpp"

namespace {
constexpr float kTolerance = 1e-5F;

void ExpectNear(const glm::vec3& actual, const glm::vec3& expected,
                float tolerance = kTolerance) {
    EXPECT_NEAR(actual.x, expected.x, tolerance);
    EXPECT_NEAR(actual.y, expected.y, tolerance);
    EXPECT_NEAR(actual.z, expected.z, tolerance);
}

// A two-metre bar standing on the origin, bound to the joints "lower" (its
// bottom) and "upper" (its top, one metre up) with the middle shared, and a
// "flag" without bones on top. Its clips take one second each: "Bend" turns
// "upper" by 90 degrees about Z, "Hop" lifts the root by a metre at half time
// with stepped keys, and "Sway" moves "lower" by 2 m along X with a cubic
// spline. An empty node "tip" marks the top of "upper".
SkinnedModelData LoadBar() {
    SkinnedModelData model;
    EXPECT_TRUE(LoadSkinnedModel("tests/assets/bending_bar.gltf", model));
    return model;
}

// The flag's three vertices, then the bar's six in rows of two from the
// bottom: nodes come depth first.
std::vector<glm::vec3> PosedPositions(const SkinnedModelData& model,
                                      const Pose& pose) {
    const std::vector<glm::mat4> joints =
        ComputeJointMatrices(model.animations.skeleton, pose);
    std::vector<glm::vec3> positions;
    for (std::size_t index = 0; index < model.mesh.vertices.size(); ++index) {
        const auto& stored = model.mesh.vertices[index].position;
        const VertexSkin& skin = model.mesh.skin.at(index);
        glm::vec4 posed{0.0F};
        for (std::size_t slot = 0; slot < skin.joints.size(); ++slot) {
            posed += skin.weights[slot] * joints.at(skin.joints[slot]) *
                     glm::vec4(stored[0], stored[1], stored[2], 1.0F);
        }
        positions.emplace_back(posed);
    }
    return positions;
}

Pose SampleNamedClip(const SkinnedModelData& model, const char* name,
                     float seconds) {
    const AnimationSet& animations = model.animations;
    return SampleClip(animations.skeleton,
                      animations.clips.at(animations.FindClip(name).value()),
                      seconds);
}

// One node sliding along X: clip 0 by 1 m in its one second, clip 1 standing
// at 10 m, clip 2 at 20 m.
std::shared_ptr<const AnimationSet> SlidingNode() {
    AnimationSet animations;
    animations.skeleton.nodes = {{.name = "node"}};
    const auto clip = [](const char* name, float from, float to) {
        return AnimationClip{
            .name = name,
            .durationSeconds = 1.0F,
            .tracks = {{.node = 0,
                        .translations = {{0.0F, {from, 0.0F, 0.0F}},
                                         {1.0F, {to, 0.0F, 0.0F}}}}}};
    };
    animations.clips = {clip("Slide", 0.0F, 1.0F), clip("Ten", 10.0F, 10.0F),
                        clip("Twenty", 20.0F, 20.0F)};
    return std::make_shared<const AnimationSet>(std::move(animations));
}

float SlidX(const Animator& animator) {
    return animator.GetPose().at(0).translation.x;
}
}  // namespace

TEST(SkinnedModel, KeepsTheHierarchyParentsFirst) {
    const SkinnedModelData model = LoadBar();
    const auto& nodes = model.animations.skeleton.nodes;
    ASSERT_EQ(nodes.size(), 6U);
    EXPECT_FALSE(nodes[0].parent.has_value());
    for (std::size_t node = 1; node < nodes.size(); ++node) {
        ASSERT_TRUE(nodes[node].parent.has_value());
        EXPECT_LT(*nodes[node].parent, node);
    }
}

TEST(SkinnedModel, KeepsEmptyNodesUnderTheirBones) {
    const SkinnedModelData model = LoadBar();
    const auto& nodes = model.animations.skeleton.nodes;
    const auto tip = std::ranges::find(nodes, "tip", &SkeletonNode::name);
    ASSERT_NE(tip, nodes.end());
    EXPECT_EQ(nodes.at(tip->parent.value()).name, "upper");
    ExpectNear(tip->rest.translation, {0.0F, 1.0F, 0.0F});
}

TEST(SkinnedModel, WeightsCoverEveryVertexAndAddUpToOne) {
    const SkinnedModelData model = LoadBar();
    ASSERT_EQ(model.mesh.skin.size(), model.mesh.vertices.size());
    for (const VertexSkin& skin : model.mesh.skin) {
        float total = 0.0F;
        for (std::size_t slot = 0; slot < skin.joints.size(); ++slot) {
            total += skin.weights[slot];
            EXPECT_LT(skin.joints[slot],
                      model.animations.skeleton.joints.size());
        }
        EXPECT_NEAR(total, 1.0F, kTolerance);
    }
}

TEST(SkinnedModel, RestPosePlacesBonesAndRigidMeshes) {
    const SkinnedModelData model = LoadBar();
    const auto positions =
        PosedPositions(model, RestPose(model.animations.skeleton));
    ASSERT_EQ(positions.size(), 9U);
    // The bar's node stands at x = 100, which its bones override.
    ExpectNear(positions[3], {-0.125F, 0.0F, 0.0F});
    ExpectNear(positions[8], {0.125F, 2.0F, 0.0F});
    // The flag hangs from "upper", a metre above it.
    ExpectNear(positions[0], {0.0F, 2.0F, 0.0F});
    ExpectNear(positions[1], {0.5F, 2.0F, 0.0F});
}

TEST(SkinnedModel, RotationBendsTheBar) {
    const SkinnedModelData model = LoadBar();
    const float h = std::sqrt(0.5F);
    const auto positions =
        PosedPositions(model, SampleNamedClip(model, "Bend", 0.5F));
    // 45 degrees about (0, 1): the bottom stays, the top swings to -X.
    ExpectNear(positions[4], {0.125F, 0.0F, 0.0F});
    ExpectNear(positions[8], {0.125F * h - h, 1.0F + 0.125F * h + h, 0.0F});
    // Halfway between where "lower" and "upper" would put it.
    ExpectNear(positions[6],
               {(0.125F + 0.125F * h) / 2.0F, 1.0F + 0.125F * h / 2.0F, 0.0F});
    // The flag's pole end turns with the top.
    ExpectNear(positions[0], {-h, 1.0F + h, 0.0F});
}

TEST(SkinnedModel, SteppedKeysHoldTheirValue) {
    const SkinnedModelData model = LoadBar();
    const auto height = [&model](float seconds) {
        return SampleNamedClip(model, "Hop", seconds).at(0).translation.y;
    };
    EXPECT_FLOAT_EQ(height(0.49F), 0.0F);
    EXPECT_FLOAT_EQ(height(0.5F), 1.0F);
    EXPECT_FLOAT_EQ(height(0.99F), 1.0F);
    EXPECT_FLOAT_EQ(height(1.0F), 0.0F);
}

TEST(SkinnedModel, CubicSplineTangentsAreNotKeys) {
    const SkinnedModelData model = LoadBar();
    const auto positionAt = [&model](float seconds) {
        return PosedPositions(model, SampleNamedClip(model, "Sway", seconds))
            .at(4);
    };
    ExpectNear(positionAt(0.0F), {0.125F, 0.0F, 0.0F});
    ExpectNear(positionAt(0.5F), {1.125F, 0.0F, 0.0F});
    ExpectNear(positionAt(1.0F), {2.125F, 0.0F, 0.0F});
}

TEST(SkinnedModel, TheDemoMannequinsDanceLoopsWithoutAJump) {
    SkinnedModelData mannequin;
    ASSERT_TRUE(LoadSkinnedModel("models/Mannequin.glb", mannequin));
    AnimationSet& animations = mannequin.animations;
    EXPECT_EQ(animations.skeleton.joints.size(), 53U);
    ASSERT_TRUE(LoadAnimationClips("models/MannequinClips.glb",
                                   animations.skeleton, animations.clips));
    EXPECT_EQ(animations.clips.size(), 4U);
    const auto positionsAt = [&mannequin](float seconds) {
        return PosedPositions(
            mannequin, SampleNamedClip(mannequin, "Dance_Loop", seconds));
    };
    const auto largestMove = [](const std::vector<glm::vec3>& from,
                                const std::vector<glm::vec3>& to) {
        float largest = 0.0F;
        for (std::size_t index = 0; index < from.size(); ++index) {
            largest = std::max(largest, glm::distance(from[index], to[index]));
        }
        return largest;
    };
    const auto start = positionsAt(0.0F);
    EXPECT_LT(largestMove(start, positionsAt(1.0F)), 0.01F);
    EXPECT_GT(largestMove(start, positionsAt(0.25F)), 0.05F);
}

TEST(SkinnedModel, HasThePartsOfAStaticOne) {
    SkinnedModelData skinned;
    ASSERT_TRUE(LoadSkinnedModel("models/Mannequin.glb", skinned));
    ModelData still;
    ASSERT_TRUE(LoadModel("models/Mannequin.glb", still));
    ASSERT_EQ(skinned.mesh.parts.size(), still.parts.size());
    for (std::size_t part = 0; part < still.parts.size(); ++part) {
        EXPECT_EQ(skinned.mesh.parts[part].material.name,
                  still.parts[part].material.name);
        EXPECT_EQ(skinned.mesh.parts[part].indexCount,
                  still.parts[part].indexCount);
    }
}

TEST(SkinnedModel, StaticLoadHasNoSkin) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/Mannequin.glb", model));
    EXPECT_TRUE(model.skin.empty());
}

TEST(SkinnedModel, MissingFileFails) {
    SkinnedModelData model;
    EXPECT_FALSE(LoadSkinnedModel("models/no-such-model.glb", model));
}

TEST(SkinnedModel, NeedsNoClips) {
    SkinnedModelData mannequin;
    ASSERT_TRUE(LoadSkinnedModel("models/Mannequin.glb", mannequin));
    EXPECT_TRUE(mannequin.animations.clips.empty());
    const std::size_t nodeCount = mannequin.animations.skeleton.nodes.size();
    Animator animator(
        std::make_shared<const AnimationSet>(std::move(mannequin.animations)));
    animator.Advance(1.0F);
    EXPECT_EQ(animator.GetPose().size(), nodeCount);
    EXPECT_THROW(animator.Play(0), std::out_of_range);
}

// bar_clips.gltf has the bar's nodes in another order, one the bar lacks and
// no mesh. Its clip "Wave" turns "upper" as "Bend" does.
TEST(AnimationClips, FromAnotherFileMatchNodesByName) {
    SkinnedModelData model = LoadBar();
    const auto bent =
        PosedPositions(model, SampleNamedClip(model, "Bend", 0.5F));
    ASSERT_TRUE(LoadAnimationClips("tests/assets/bar_clips.gltf",
                                   model.animations.skeleton,
                                   model.animations.clips));
    ASSERT_EQ(model.animations.clips.size(), 1U);
    EXPECT_EQ(model.animations.clips[0].tracks.size(), 1U);
    const auto waved =
        PosedPositions(model, SampleNamedClip(model, "Wave", 0.5F));
    for (std::size_t index = 0; index < bent.size(); ++index) {
        ExpectNear(waved[index], bent[index]);
    }
}

TEST(AnimationClips, LoadFromAModelsOwnFile) {
    const SkinnedModelData model = LoadBar();
    std::vector<AnimationClip> clips;
    ASSERT_TRUE(LoadAnimationClips("tests/assets/bending_bar.gltf",
                                   model.animations.skeleton, clips));
    EXPECT_EQ(clips.size(), model.animations.clips.size());
}

TEST(AnimationClips, ThatDoNotFitTheSkeletonAreRejected) {
    const auto other = SlidingNode();
    const Skeleton& skeleton = other->skeleton;
    std::vector<AnimationClip> clips(1);
    EXPECT_FALSE(
        LoadAnimationClips("tests/assets/bar_clips.gltf", skeleton, clips));
    EXPECT_FALSE(LoadAnimationClips("models/Mannequin.glb", skeleton, clips));
    EXPECT_FALSE(LoadAnimationClips("models/no-such.glb", skeleton, clips));
    EXPECT_EQ(clips.size(), 1U);
}

TEST(Poses, FromAnotherSkeletonAreRejected) {
    const auto animations = SlidingNode();
    const Pose pose = RestPose(animations->skeleton);
    EXPECT_THROW(static_cast<void>(BlendPoses(pose, {}, 0.5F)),
                 std::invalid_argument);
    EXPECT_THROW(
        static_cast<void>(ComputeJointMatrices(animations->skeleton, {})),
        std::invalid_argument);
}

TEST(Animator, RestsUntilAClipPlays) {
    Animator animator(SlidingNode());
    animator.Advance(0.5F);
    EXPECT_FLOAT_EQ(SlidX(animator), 0.0F);
}

TEST(Animator, LoopsOrStopsAtTheEnd) {
    Animator looping(SlidingNode());
    looping.Play(0);
    looping.Advance(2.25F);
    EXPECT_NEAR(SlidX(looping), 0.25F, kTolerance);

    Animator once(SlidingNode());
    once.Play(0, 0.0F, false);
    once.Advance(2.25F);
    EXPECT_NEAR(SlidX(once), 1.0F, kTolerance);
}

TEST(Animator, FadesBetweenClips) {
    Animator animator(SlidingNode());
    animator.Play(1);
    animator.Play(2, 1.0F);
    EXPECT_NEAR(SlidX(animator), 10.0F, kTolerance);
    animator.Advance(0.5F);
    EXPECT_NEAR(SlidX(animator), 15.0F, kTolerance);
    animator.Advance(0.5F);
    EXPECT_NEAR(SlidX(animator), 20.0F, kTolerance);
}

TEST(Animator, StartingAClipMidFadeDoesNotJump) {
    Animator animator(SlidingNode());
    animator.Play(1);
    animator.Play(2, 1.0F);
    animator.Advance(0.5F);
    animator.Play(1, 1.0F);
    EXPECT_NEAR(SlidX(animator), 15.0F, kTolerance);
    animator.Advance(1.0F);
    EXPECT_NEAR(SlidX(animator), 10.0F, kTolerance);
}

TEST(Animator, RejectsWhatItCannotPlay) {
    EXPECT_THROW(Animator(nullptr), std::invalid_argument);
    const auto animations = SlidingNode();
    EXPECT_FALSE(animations->FindClip("Fly").has_value());
    Animator animator(animations);
    EXPECT_THROW(animator.Play(3), std::out_of_range);
}
