#include <GLFW/glfw3.h>
#include <gtest/gtest.h>

#include <cmath>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Camera.hpp"
#include "FontMetrics.hpp"
#include "RenderMode.hpp"
#include "RenderQueue.hpp"
#include "SpotLightCone.hpp"
#include "Text2D.hpp"
#include "TextLayout.hpp"
#include "Transform.hpp"
#include "Transformable.hpp"

namespace {
constexpr float kTolerance = 1e-4F;

glm::vec3 rotate(float x, float y, float z, const glm::vec3& direction) {
    Transform transform;
    transform.rotationDegrees = glm::vec3(x, y, z);
    return {transform.ModelMatrix() * glm::vec4(direction, 0.0F)};
}
}  // namespace

TEST(RenderMode, HasDescriptionForEveryModeAndCyclesInDisplayOrder) {
    RenderMode mode = RenderMode::DeferredShading;

    for (const auto& descriptor : kRenderModes) {
        EXPECT_EQ(mode, descriptor.mode);
        EXPECT_FALSE(GetRenderModeDescription(mode).empty());
        mode = GetNextRenderMode(mode);
    }

    EXPECT_EQ(mode, RenderMode::DeferredShading);
}

TEST(MathMigration, DefaultVectorsAreZeroInitialized) {
    const glm::vec3 value;
    EXPECT_EQ(value.x, 0.0F);
    EXPECT_EQ(value.y, 0.0F);
    EXPECT_EQ(value.z, 0.0F);
}

TEST(ObjectTransform, UsesRightHandedEulerAxes) {
    const glm::vec3 rightAfterYaw = rotate(0, 90, 0, glm::vec3(1, 0, 0));
    const glm::vec3 upAfterPitch = rotate(90, 0, 0, glm::vec3(0, 1, 0));
    const glm::vec3 upAfterRoll = rotate(0, 0, 90, glm::vec3(1, 0, 0));
    const glm::vec3 upAfterTwoRotations = rotate(90, 90, 0, glm::vec3(0, 1, 0));

    EXPECT_NEAR(rightAfterYaw.z, -1.0F, kTolerance);
    EXPECT_NEAR(upAfterPitch.z, 1.0F, kTolerance);
    EXPECT_NEAR(upAfterRoll.y, 1.0F, kTolerance);
    EXPECT_NEAR(upAfterTwoRotations.x, 1.0F, kTolerance);
}

TEST(ObjectTransform, AppliesScaleThenRotationThenTranslation) {
    const Transform model{.position = glm::vec3(5, 6, 7),
                          .rotationDegrees = glm::vec3(0, 90, 0),
                          .scale = glm::vec3(2, 3, 4)};

    const glm::vec4 transformed = model.ModelMatrix() * glm::vec4(1, 0, 0, 1);
    EXPECT_NEAR(transformed.x, 5.0F, kTolerance);
    EXPECT_NEAR(transformed.y, 6.0F, kTolerance);
    EXPECT_NEAR(transformed.z, 5.0F, kTolerance);
}

TEST(ObjectTransform, RotationMatrixOmitsTranslationAndScale) {
    const Transform transform{.position = glm::vec3(5, 6, 7),
                              .rotationDegrees = glm::vec3(0, 90, 0),
                              .scale = glm::vec3(2, 3, 4)};
    const glm::vec4 rotated =
        transform.RotationMatrix() * glm::vec4(1, 0, 0, 1);
    EXPECT_NEAR(rotated.x, 0.0F, kTolerance);
    EXPECT_NEAR(rotated.y, 0.0F, kTolerance);
    EXPECT_NEAR(rotated.z, -1.0F, kTolerance);
    EXPECT_NEAR(rotated.w, 1.0F, kTolerance);
}

TEST(ObjectTransform,
     NormalMatrixPreservesPerpendicularityAfterNonuniformScale) {
    const Transform transform{.rotationDegrees = glm::vec3(20, 35, 10),
                              .scale = glm::vec3(2.0F, 1.0F, 0.5F)};
    const glm::vec3 localNormal = glm::normalize(glm::vec3(1, 1, 0));
    const glm::vec3 localTangent = glm::normalize(glm::vec3(1, -1, 0));

    const glm::vec3 worldNormal = glm::normalize(
        glm::vec3(transform.NormalMatrix() * glm::vec4(localNormal, 0.0F)));
    const glm::vec3 worldTangent = glm::normalize(
        glm::vec3(transform.ModelMatrix() * glm::vec4(localTangent, 0.0F)));

    EXPECT_NEAR(glm::dot(worldNormal, worldTangent), 0.0F, kTolerance);
}

TEST(ObjectTransform, NormalMatrixUsesFiniteRotationFallbackForCollapsedScale) {
    const Transform transform{.rotationDegrees = glm::vec3(20, 35, 10),
                              .scale = glm::vec3(0.0F, 2.0F, 3.0F)};
    const glm::mat4 normalMatrix = transform.NormalMatrix();
    const glm::mat4 rotationMatrix = transform.RotationMatrix();

    for (glm::length_t column = 0; column < 4; ++column) {
        for (glm::length_t row = 0; row < 4; ++row) {
            EXPECT_TRUE(std::isfinite(normalMatrix[column][row]));
            EXPECT_NEAR(normalMatrix[column][row], rotationMatrix[column][row],
                        kTolerance);
        }
    }
}

TEST(ObjectTransform, MatricesMatchTheGlmRotateProduct) {
    constexpr float kMatrixTolerance = 1e-5F;
    for (const glm::vec3 angles : {glm::vec3(0.0F),
                                   glm::vec3(30.0F, 45.0F, 60.0F),
                                   glm::vec3(-15.0F, 120.0F, -200.0F),
                                   glm::vec3(180.0F, -90.0F, 45.0F)}) {
        for (const glm::vec3 scale : {glm::vec3(1.0F),
                                      glm::vec3(2.0F, 3.0F, 4.0F),
                                      glm::vec3(-1.0F, 2.5F, 0.5F),
                                      glm::vec3(-0.25F, -0.25F, -0.25F)}) {
            SCOPED_TRACE(::testing::Message() << "angles: " << angles.x << ", "
                                              << angles.y << ", " << angles.z
                                              << "; scale: " << scale.x << ", "
                                              << scale.y << ", " << scale.z);
            const Transform transform{.rotationDegrees = angles,
                                      .scale = scale};
            const glm::mat4 rotation =
                glm::rotate(glm::mat4(1.0F), glm::radians(angles.z),
                            glm::vec3(0.0F, 0.0F, 1.0F)) *
                glm::rotate(glm::mat4(1.0F), glm::radians(angles.y),
                            glm::vec3(0.0F, 1.0F, 0.0F)) *
                glm::rotate(glm::mat4(1.0F), glm::radians(angles.x),
                            glm::vec3(1.0F, 0.0F, 0.0F));
            const glm::mat4 model =
                glm::translate(glm::mat4(1.0F), transform.position) * rotation *
                glm::scale(glm::mat4(1.0F), scale);
            const glm::mat4 normal =
                rotation *
                glm::scale(glm::mat4(1.0F),
                           glm::vec3(1.0F / scale.x, 1.0F / scale.y,
                                     1.0F / scale.z));
            for (glm::length_t column = 0; column < 4; ++column) {
                for (glm::length_t row = 0; row < 4; ++row) {
                    EXPECT_NEAR(transform.RotationMatrix()[column][row],
                                rotation[column][row], kMatrixTolerance);
                    EXPECT_NEAR(transform.ModelMatrix()[column][row],
                                model[column][row], kMatrixTolerance);
                    EXPECT_NEAR(transform.NormalMatrix()[column][row],
                                normal[column][row], kMatrixTolerance);
                }
            }
        }
    }
}

TEST(ObjectTransform, TransformableKeepsSpatialStateTogether) {
    Transformable object;
    object.SetPosition(1.0F, 2.0F, 3.0F);
    object.SetRotation(glm::vec3(10.0F, 20.0F, 30.0F));
    object.SetScale(2.0F, 3.0F, 4.0F);

    EXPECT_EQ(object.GetTransform().position, glm::vec3(1.0F, 2.0F, 3.0F));
    EXPECT_EQ(object.GetTransform().rotationDegrees,
              glm::vec3(10.0F, 20.0F, 30.0F));
    EXPECT_EQ(object.GetTransform().scale, glm::vec3(2.0F, 3.0F, 4.0F));
}

TEST(ObjectTransform, CanBeUsedThroughTransformInterface) {
    Transformable object;
    ITransformable& transformable = object;
    transformable.SetTransform(Transform{.position = glm::vec3(4.0F)});

    EXPECT_EQ(transformable.GetTransform().position, glm::vec3(4.0F));
    EXPECT_EQ(transformable.GetTransform().scale, glm::vec3(1.0F));
}

TEST(TextLayout, KeepsPositionAndFontSizeAsDistinctProperties) {
    const TextLayout layout{.position = glm::vec2(-0.5F, 0.25F),
                            .fontSizePixels = 36.0F};

    EXPECT_EQ(layout.position, glm::vec2(-0.5F, 0.25F));
    EXPECT_EQ(layout.fontSizePixels, 36.0F);
}

TEST(FontMetrics, StoresGlyphsAndDefaultsMissingKerningToZero) {
    FontMetrics metrics;
    metrics.SetFont("Example", 32);
    metrics.SetAtlasSize(256, 128);
    metrics.AddCharacter(u'A', FontCharacter{.width = 12, .height = 20});
    metrics.AddKerning(u'A', u'V', -1.5F);

    EXPECT_EQ(metrics.GetFontName(), "Example");
    EXPECT_EQ(metrics.GetFontHeight(), 32U);
    EXPECT_EQ(metrics.GetAtlasWidth(), 256U);
    EXPECT_EQ(metrics.GetCharacter(u'A').width, 12U);
    EXPECT_FLOAT_EQ(metrics.GetKerning(u'A', u'V'), -1.5F);
    EXPECT_FLOAT_EQ(metrics.GetKerning(u'A', u'A'), 0.0F);
}

TEST(TextModel, StoresPresentationDataWithoutRenderingDependencies) {
    FontLine2d line;
    line.SetText("status");
    line.SetPosition(-0.75F, 0.5F);
    line.SetFontSize(24.0F);
    line.SetColor(glm::vec4(0.25F, 0.5F, 0.75F, 1.0F));

    EXPECT_EQ(line.GetText(), "status");
    EXPECT_EQ(line.GetPosition(), glm::vec2(-0.75F, 0.5F));
    EXPECT_EQ(line.GetFontSize(), 24.0F);
    EXPECT_EQ(line.GetColor(), glm::vec4(0.25F, 0.5F, 0.75F, 1.0F));
}

TEST(RenderQueue, SnapshotsTextAtSubmissionTime) {
    RenderQueue queue;
    FontLine2d line;
    line.SetText("first");
    line.SetPosition(-1.0F, 0.5F);
    queue.SubmitText(line);

    line.SetText("second");
    line.SetPosition(0.0F, 0.0F);
    queue.SubmitText(line);

    ASSERT_EQ(queue.GetText().size(), 2U);
    EXPECT_EQ(queue.GetText()[0].text.GetText(), "first");
    EXPECT_EQ(queue.GetText()[0].text.GetPosition(), glm::vec2(-1.0F, 0.5F));
    EXPECT_EQ(queue.GetText()[1].text.GetText(), "second");
}

TEST(RenderQueue, KeepsDebugDataIndependentFromDebugObjects) {
    RenderQueue queue;
    FontLine2d text;
    text.SetText("overlay");
    queue.SubmitText(text);
    queue.SubmitDebugLine({.start = glm::vec3(1.0F, 2.0F, 3.0F),
                           .end = glm::vec3(4.0F, 5.0F, 6.0F),
                           .color = glm::vec3(1.0F, 0.0F, 0.0F)});

    ASSERT_EQ(queue.GetDebugLines().size(), 1U);
    EXPECT_EQ(queue.GetDebugLines().front().end, glm::vec3(4.0F, 5.0F, 6.0F));
    queue.ClearDebugLines();
    EXPECT_TRUE(queue.GetDebugLines().empty());
    EXPECT_EQ(queue.GetText().size(), 1U);
    queue.Clear();
    EXPECT_TRUE(queue.GetDebugLines().empty());
    EXPECT_TRUE(queue.GetText().empty());
}

TEST(CameraControls, KeyboardMovesAlongStandardAxes) {
    Camera camera(800, 600, 60, 1, 100);
    EXPECT_NEAR(camera.GetTarget().z, -1.0F, kTolerance);

    camera.OnKeyboard(GLFW_KEY_A);
    EXPECT_NEAR(camera.GetPos().x, -0.1F, kTolerance);
    camera.OnKeyboard(GLFW_KEY_D);
    EXPECT_NEAR(camera.GetPos().x, 0.0F, kTolerance);
    camera.OnKeyboard(GLFW_KEY_W);
    EXPECT_NEAR(camera.GetPos().z, -0.1F, kTolerance);
}

TEST(CameraControls, MoveFliesAtTheMoveSpeed) {
    Camera camera(800, 600, 60, 1, 100);
    camera.SetMoveSpeed(2.0F);
    camera.Move({0.0F, 0.0F, 1.0F}, 0.5F);  // forward is -Z
    EXPECT_NEAR(camera.GetPos().z, -1.0F, kTolerance);
    camera.Move({1.0F, 0.0F, 1.0F}, 1.0F);  // a diagonal is not faster
    EXPECT_NEAR(glm::distance(camera.GetPos(), glm::vec3(0, 0, -1)), 2.0F,
                kTolerance);
    camera.Move({0.0F, 1.0F, 0.0F}, 0.5F);
    EXPECT_GT(camera.GetPos().y, 0.0F);
}

TEST(CameraControls, MoveStaysFiniteLookingStraightDown) {
    // Built looking straight down, before any mouse look clamps the pitch.
    Camera camera(800, 600, 60, 1, 100, glm::vec3(0), glm::vec3(0, -1, 0),
                  glm::vec3(0, 0, -1));
    camera.SetMoveSpeed(1.0F);
    camera.Move({1.0F, 0.0F, 1.0F}, 1.0F);
    const glm::vec3 position = camera.GetPos();
    EXPECT_TRUE(std::isfinite(position.x) && std::isfinite(position.y) &&
                std::isfinite(position.z));
    EXPECT_NEAR(glm::length(position), 1.0F, kTolerance);
    EXPECT_LT(position.y, 0.0F);  // forward is down
}

TEST(SpotLightCone, ClampsTheCutoffToALightableCone) {
    for (const float cutoff : {0.0F, -10.0F, 90.0F, 120.0F, 35.0F}) {
        SCOPED_TRACE(::testing::Message() << "cutoff: " << cutoff);
        const SpotLight light(0.0F, 0.0F, -2.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                              0.0F, cutoff, LuminousIntensity(100.0F));
        const SpotLightCone cone = ConeOf(light);
        // smoothstep(outerCos, innerCos, x) needs outer strictly below inner.
        EXPECT_GT(cone.innerCos, cone.outerCos);
        EXPECT_GT(cone.outerCos, 0.0F);
        EXPECT_TRUE(std::isfinite(cone.range) &&
                    std::isfinite(cone.baseRadius));
        EXPECT_GE(cone.range, 2.0F);
        EXPECT_LE(
            cone.range,
            2.0F / std::cos(glm::radians(kMaxSpotCutoffDegrees)) + kTolerance);
        EXPECT_GT(cone.baseRadius, 0.0F);
    }
}

TEST(CameraControls, MouseTurnsRightAndDown) {
    Camera camera(800, 600, 60, 1, 100);
    camera.OnMouse(420, 300);
    EXPECT_GT(camera.GetTarget().x, 0.0F);
    camera.OnMouse(420, 320);
    EXPECT_LT(camera.GetTarget().y, 0.0F);
}

TEST(CameraControls, UnchangedMousePositionPreservesInitialHeading) {
    for (const glm::vec3 forward : {glm::vec3(1, 0, 0), glm::vec3(0, 0, 1),
                                    glm::vec3(-1, 0, 0), glm::vec3(0, 0, -1)}) {
        SCOPED_TRACE(::testing::Message() << "forward: " << forward.x << ", "
                                          << forward.y << ", " << forward.z);
        Camera camera(800, 600, 60, 1, 100, glm::vec3(0), forward,
                      glm::vec3(0, 1, 0));
        camera.OnMouse(400, 300);
        EXPECT_LT(glm::distance(camera.GetTarget(), forward), kTolerance);
    }
}

TEST(CameraProjection, MapsNearAndFarPlanesToOpenGLDepth) {
    Camera const camera(800, 600, 60, 1, 100);
    const glm::mat4 projectionView = camera.GetViewProjectionMatrix();
    const glm::vec4 nearClip = projectionView * glm::vec4(0, 0, -1, 1);
    const glm::vec4 farClip = projectionView * glm::vec4(0, 0, -100, 1);
    EXPECT_NEAR(nearClip.z / nearClip.w, -1.0F, kTolerance);
    EXPECT_NEAR(farClip.z / farClip.w, 1.0F, kTolerance);
}

TEST(CameraProjection, FieldOfViewChangesProjectedGeometrySize) {
    Camera camera(800, 600, 60, 1, 100);
    const glm::vec4 point(1, 0, -3, 1);
    const glm::vec4 wideClip = camera.GetViewProjectionMatrix() * point;

    camera.SetFOV(30.0F);
    const glm::vec4 narrowClip = camera.GetViewProjectionMatrix() * point;

    EXPECT_GT(narrowClip.x / narrowClip.w, wideClip.x / wideClip.w);
}

TEST(CameraProjection, UpdatedNearPlaneControlsClipping) {
    Camera camera(800, 600, 60, 1, 100);
    camera.SetZNear(2.0F);
    const glm::mat4 projectionView = camera.GetViewProjectionMatrix();
    const glm::vec4 beforeNear = projectionView * glm::vec4(0, 0, -1, 1);
    const glm::vec4 onNear = projectionView * glm::vec4(0, 0, -2, 1);

    EXPECT_LT(beforeNear.z / beforeNear.w, -1.0F);
    EXPECT_NEAR(onNear.z / onNear.w, -1.0F, kTolerance);
}

TEST(CameraProjection, ViewMatrixUsesPositionAndForwardDirection) {
    Camera const camera(800, 600, 60, 1, 100, glm::vec3(2, 3, 4),
                        glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    const glm::mat4 view = camera.GetViewMatrix();
    const glm::vec4 eye = view * glm::vec4(2, 3, 4, 1);
    const glm::vec4 ahead = view * glm::vec4(2, 3, 3, 1);
    EXPECT_NEAR(eye.x, 0.0F, kTolerance);
    EXPECT_NEAR(eye.y, 0.0F, kTolerance);
    EXPECT_NEAR(eye.z, 0.0F, kTolerance);
    EXPECT_NEAR(ahead.z, -1.0F, kTolerance);
}

TEST(CameraProjection, WorldRightAppearsOnScreenRight) {
    Camera const camera(800, 600, 60, 1, 100);

    const glm::vec4 rightClip =
        camera.GetViewProjectionMatrix() * glm::vec4(1, 0, -3, 1);
    EXPECT_GT(rightClip.x / rightClip.w, 0.0F);
}

TEST(MathMigration, GlmMatricesExposeColumnMajorData) {
    const glm::mat4 matrix(1.0F);
    // Both indices are constant and within GLM's fixed-size matrix.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    EXPECT_EQ(glm::value_ptr(matrix), &matrix[0][0]);
}
