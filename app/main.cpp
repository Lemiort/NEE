#include "Main.hpp"

#include <GLFW/glfw3.h>
#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <expected>
#include <filesystem>
#include <functional>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <initializer_list>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "AsyncAssetLoader.hpp"
#include "Camera.hpp"
#include "Light.hpp"
#include "MeshLod.hpp"
#include "Screenshot.hpp"
#include "Shader.hpp"
#include "Texture.hpp"
#include "TextureCache.hpp"
#include "Util.hpp"
#include "Version.hpp"
#include "imgui.h"
#include "spdlog/sinks/basic_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#include "spdlog/spdlog.h"

namespace {
constexpr int kGridExtentSteps = 50;
constexpr float kGridStepsPerUnit = 10.0F;
// The demo animation originally advanced 0.021 rad per frame at ~60 FPS.
constexpr double kAnimationRadiansPerSecond = 0.021 * 60.0;
constexpr double kAnimationYawAmplitudeDegrees = 30.0;
// The simulation deliberately runs slower than typical displays; rendering
// interpolates between its steps.
constexpr double kSimulationStepsPerSecond = 20.0;
// Frames to render before the command-line auto-capture saves its screenshot,
// so the scene, cascades and post-processing are all up and the first-frame
// shader-compilation stutter has passed.
constexpr int kAutoCaptureFrameDelay = 120;
constexpr const char* kRenderSettingsFile = "render-settings.json";

// The demo's required assets: without them the scene cannot be built, so
// their failure stops the boot with an error line instead of degrading.
constexpr const char* kTeapotModel = "models/teapot.obj";
constexpr const char* kGeosphereModel = "models/normal_geosphere.obj";
constexpr const char* kPlaneModel = "models/normal_plane.obj";
constexpr const char* kCubeModel = "models/cube2x2x2.obj";
constexpr std::array<const char*, 4> kRequiredModels{
    {kTeapotModel, kGeosphereModel, kPlaneModel, kCubeModel}};
constexpr const char* kBillboardTexture = "textures/monster_hellknight.png";
constexpr const char* kWhiteTexture = "textures/white.png";
constexpr const char* kFlatNormalTexture = "textures/normal_up.jpg";
constexpr const char* kCheckerTexture = "textures/checker.tga";

constexpr const char* kMannequinModel = "models/Mannequin.glb";
constexpr const char* kMannequinClips = "models/MannequinClips.glb";
constexpr const char* kMannequinFirstClip = "Dance_Loop";
// On the ground in front of the steel platform, clear of the panels' shadows,
// facing the sun.
const Transform kMannequinTransform{.position = {1.0F, -3.0F, -5.4F},
                                    .rotationDegrees = {0.0F, 180.0F, 0.0F}};
constexpr float kClipFadeSeconds = 0.4F;

constexpr float kGroundHeight = -3.0F;
constexpr float kGroundSize = 30.0F;
// About as tight as a real crowd gets.
constexpr float kCrowdPerSquareMeter = 5.0F;
// Where the --crowd option's square starts, on -Z's side of the ground.
constexpr float kCrowdFrontZ = -kGroundSize / 2.0F;

float CrowdSide(std::size_t count) {
    return std::sqrt(static_cast<float>(count) / kCrowdPerSquareMeter);
}

// A Poly Haven texture set (CC0) in textures/: its <name>_diff_<res>.jpg,
// <name>_nor_gl_<res>.jpg and <name>_arm_<res>.jpg, whose occlusion .r,
// roughness .g and metal .b already are glTF's layout. `repeat` tiles the
// set over the mesh's UVs.
struct DemoTextureSet {
    const char* name;
    const char* resolution;
    float repeat;
};

// The path of one map of a set: `kind` is "diff", "nor_gl" or "arm".
std::string TextureSetMapPath(const DemoTextureSet& set, const char* kind) {
    return std::string{"textures/"} + set.name + "_" + kind + "_" +
           set.resolution + ".jpg";
}

// The ground is Poly Haven's forest ground, tiled ten times: one tile
// covers 3 m of the 30 m plane.
constexpr DemoTextureSet kGroundSet{"forrest_ground_01", "2k", 10.0F};
// The spheres mix scanned materials (Poly Haven, CC0) with two plain metals
// as references: polished gold and brushed copper (base colors are linear
// glTF values).
constexpr std::array<DemoTextureSet, 6> kSphereSets{{
    {"metal_plate", "1k", 1.0F},
    {"rusty_metal_02", "1k", 1.0F},
    {"wood_table_001", "1k", 1.0F},
    {"red_brick_03", "1k", 2.0F},
    {"marble_01", "1k", 1.0F},
    {"leather_red_02", "1k", 2.0F},
}};

// The demo scene's photometric values: a sun of daylight lux, lamps of real
// lumen output, and the faint light of a full moon.
constexpr Illuminance kSunlight = 100000.0_lx;
constexpr Illuminance kMoonlight = 0.2_lx;
constexpr LuminousPower kRoomLamp = 800.0_lm;
constexpr LuminousPower kAccentLamp = 100.0_lm;

// Toward the sun or moon at a height in degrees: the demo's sky convention,
// -Z the direction the viewer faces by default.
glm::vec3 SunDirection(float heightDegrees) {
    const float height = glm::radians(heightDegrees);
    return {0.0F, glm::sin(height), -glm::cos(height)};
}

// Parses "x,y,z,yaw,pitch" into a camera pose. Yaw and pitch are degrees in
// the camera's convention: yaw 0 faces -Z and positive yaw turns toward +X,
// pitch positive looks up. Returns false unless all five numbers are present.
bool ParseCameraPose(const std::string& text, glm::vec3& position,
                     float& yawDegrees, float& pitchDegrees) {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float yaw = 0.0F;
    float pitch = 0.0F;
    if (std::sscanf(text.c_str(), "%f,%f,%f,%f,%f", &x, &y, &z, &yaw, &pitch) !=
        5) {
        return false;
    }
    position = glm::vec3{x, y, z};
    yawDegrees = yaw;
    pitchDegrees = pitch;
    return true;
}

// The unit look direction a camera faces at a yaw and pitch in degrees, in
// the camera's convention: yaw 0 faces -Z, positive yaw turns toward +X, and
// pitch positive looks up.
glm::vec3 CameraForwardFromYawPitch(float yawDegrees, float pitchDegrees) {
    const float yaw = glm::radians(yawDegrees);
    const float pitch = glm::radians(pitchDegrees);
    return {std::sin(yaw) * std::cos(pitch), std::sin(pitch),
            -std::cos(yaw) * std::cos(pitch)};
}

struct ShaderStageSource {
    std::filesystem::path path;
    ShaderType type;
};

std::shared_ptr<Shader> CreateShader(
    std::initializer_list<ShaderStageSource> stages) {
    auto shader = std::make_shared<Shader>();
    for (const auto& [path, type] : stages) {
        shader->AddShader(ReadShaderSource(path), type);
    }
    shader->Link();
    return shader;
}

void ConfigureLogging(const std::filesystem::path& executablePath) {
    std::error_code pathError;
    const auto absoluteExecutablePath =
        std::filesystem::absolute(executablePath, pathError);
    std::filesystem::path logDirectory;
    if (pathError) {
        pathError.clear();
        logDirectory = std::filesystem::current_path(pathError);
    } else {
        logDirectory = absoluteExecutablePath.parent_path();
    }
    if (pathError) {
        std::fprintf(stderr, "Unable to determine log file location: %s\n",
                     pathError.message().c_str());
        return;
    }

    const auto logPath = logDirectory / "NEE.log";
    try {
        auto consoleSink =
            std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
        auto fileSink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
            logPath.string(), true);
        auto logger = std::make_shared<spdlog::logger>(
            "nee", spdlog::sinks_init_list{consoleSink, fileSink});
        logger->flush_on(spdlog::level::err);
        spdlog::set_default_logger(std::move(logger));
        spdlog::info("Logging to '{}'", logPath.string());
    } catch (const spdlog::spdlog_ex& error) {
        std::fprintf(stderr, "Unable to create log file '%s': %s\n",
                     logPath.string().c_str(), error.what());
    }
}

void LogSimulationFailure(const std::exception_ptr& failure) {
    try {
        std::rethrow_exception(failure);
    } catch (const std::exception& error) {
        spdlog::critical("Simulation step failed: {}", error.what());
    } catch (...) {
        spdlog::critical("Simulation step failed with an unknown exception");
    }
}

// What the boot screen shows: the status line's text, overall progress in
// [0, 1] and, when a required asset failed, the error line.
struct BootScreenInfo {
    std::string status;
    float progress{};
    bool failed = false;
    std::string error;
};

constexpr float kBootRingRadius = 60.0F;
constexpr float kBootRingThickness = 5.0F;
constexpr int kBootRingSegments = 72;
// The spinner arc sweeps the ring once per this many seconds.
constexpr double kBootSpinnerPeriodSeconds = 1.6;
constexpr float kBootSpinnerSweepDegrees = 50.0F;
constexpr ImU32 kBootRingTrackColor = IM_COL32(64, 64, 72, 255);
constexpr ImU32 kBootRingProgressColor = IM_COL32(96, 150, 250, 255);
constexpr ImU32 kBootSpinnerColor = IM_COL32(190, 215, 255, 255);
constexpr ImU32 kBootTextColor = IM_COL32(224, 224, 224, 255);
constexpr ImU32 kBootErrorColor = IM_COL32(255, 128, 118, 255);
// How long the boot screen keeps a required asset's failure on screen after
// every asset has landed, so the error line can be read before the demo
// gives up; closing the window ends the linger sooner.
constexpr double kBootFailureLingerSeconds = 3.0;

// Strokes a thick arc from `fromDegrees` to `toDegrees` (0 is +X, angles
// grow clockwise because screen Y grows down) into the draw list.
void StrokeArc(ImDrawList& drawList, const ImVec2& center, float radius,
               float fromDegrees, float toDegrees, ImU32 color,
               float thickness) {
    const float sweep = toDegrees - fromDegrees;
    const int segments = std::max<int>(
        2, static_cast<int>(std::abs(sweep) / 360.0F * kBootRingSegments));
    std::vector<ImVec2> points;
    points.reserve(static_cast<std::size_t>(segments) + 1);
    for (int i = 0; i <= segments; ++i) {
        const float angle = glm::radians(
            fromDegrees + sweep * (static_cast<float>(i) / segments));
        points.push_back({center.x + radius * std::cos(angle),
                          center.y + radius * std::sin(angle)});
    }
    drawList.AddPolyline(points.data(), segments + 1, color, thickness);
}

// The boot screen: a progress ring animating from frame time — no thread
// involvement — with the status line under it and, when a required asset
// failed, the error line. Drawn with ImGui over the cleared frame; the
// caller has begun the overlay frame.
void DrawBootScreen(const BootScreenInfo& info) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 center{io.DisplaySize.x * 0.5F, io.DisplaySize.y * 0.42F};
    ImDrawList& drawList = *ImGui::GetForegroundDrawList();

    // The ring: track, progress arc from twelve o'clock, and the spinner
    // sweeping over both.
    drawList.AddCircle(center, kBootRingRadius, kBootRingTrackColor,
                       kBootRingSegments, kBootRingThickness);
    const float progress = std::clamp(info.progress, 0.0F, 1.0F);
    if (progress > 0.0F) {
        StrokeArc(drawList, center, kBootRingRadius, -90.0F,
                  -90.0F + progress * 360.0F, kBootRingProgressColor,
                  kBootRingThickness);
    }
    const float spinnerDegrees = static_cast<float>(
        std::fmod(glfwGetTime() / kBootSpinnerPeriodSeconds, 1.0) * 360.0);
    StrokeArc(drawList, center, kBootRingRadius, spinnerDegrees,
              spinnerDegrees + kBootSpinnerSweepDegrees, kBootSpinnerColor,
              kBootRingThickness);

    // The percentage inside the ring, the status line under it, the error
    // line below that.
    const std::string percent =
        ConvertToString(static_cast<int>(progress * 100.0F)) + "%";
    const ImVec2 percentSize = ImGui::CalcTextSize(percent.c_str());
    drawList.AddText(
        {center.x - percentSize.x * 0.5F, center.y - percentSize.y * 0.5F},
        kBootTextColor, percent.c_str());
    const ImVec2 statusSize = ImGui::CalcTextSize(info.status.c_str());
    const float statusY = center.y + kBootRingRadius + 28.0F;
    drawList.AddText({center.x - statusSize.x * 0.5F, statusY}, kBootTextColor,
                     info.status.c_str());
    if (info.failed) {
        const ImVec2 errorSize = ImGui::CalcTextSize(info.error.c_str());
        drawList.AddText(
            {center.x - errorSize.x * 0.5F, statusY + statusSize.y + 12.0F},
            kBootErrorColor, info.error.c_str());
    }
}

}  // namespace

void Application::CalcFPS() {
    double const currentTime = glfwGetTime();
    ++frameCount;
    if (currentTime - lastTime >= 1.0) {
        fps = static_cast<float>(static_cast<double>(frameCount) /
                                 (currentTime - lastTime));
        lastTime += 1.0;
        frameCount = 0;
    }
}

void Application::ErrorCallback(int error, const char* description) {
    spdlog::error("GLFW Error {}: {}", error, description);
}
void Application::KeyCallback(GLFWwindow* window, int key, int /*scancode*/,
                              int action, int /*mods*/) {
    auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
    if (app != nullptr) {
        app->OnKey(*window, key, action);
    }
}

void Application::OnKey(GLFWwindow& window, int key, int action) {
    if (overlay_ != nullptr && overlay_->WantsKeyboard()) {
        return;
    }
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) {
        glfwSetWindowShouldClose(&window, GL_TRUE);
    }
    if (action == GLFW_PRESS || action == GLFW_REPEAT) {
        const auto spotLights = scene.GetSpotLights();
        if (!spotLights.empty()) {
            SpotLight& spotLight = spotLights.front();
            glm::vec3 target = spotLight.GetTarget();
            if (key == GLFW_KEY_I) target.x += 0.1F;
            if (key == GLFW_KEY_K) target.x -= 0.1F;
            if (key == GLFW_KEY_O) target.y += 0.1F;
            if (key == GLFW_KEY_L) target.y -= 0.1F;
            if (key == GLFW_KEY_U) target.z += 0.1F;
            if (key == GLFW_KEY_J) target.z -= 0.1F;
            spotLight.SetTarget(target);
        }
        if (key == GLFW_KEY_F5) {
            renderMode = GetNextRenderMode(renderMode);
        }
        if (key == GLFW_KEY_P && action == GLFW_PRESS) {
            if (simulation_ != nullptr) {
                simulation_->SetPaused(!simulation_->IsPaused());
            }
        }
        if (key == GLFW_KEY_N) {
            if (simulation_ != nullptr) {
                simulation_->RequestSingleStep();
            }
        }
        if (key == GLFW_KEY_F12) {
            const auto path = TimestampedScreenshotPath("screenshots", ".jpg");
            const auto saved = path ? SaveScreenshot(*path, width, height)
                                    : std::expected<void, std::string>(
                                          std::unexpected(path.error()));
            if (saved) {
                spdlog::info("Screenshot saved as {}", path->string());
            } else {
                spdlog::error("Screenshot failed: {}", saved.error());
            }
        }
    }
}
void Application::MousePosCallBack(GLFWwindow* window, double x, double y) {
    auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
    if (app != nullptr) {
        app->OnMousePos(x, y);
    }
}

void Application::OnMousePos(double x, double y) {
    mouse.Update(x, y);
    const auto cursorX = static_cast<int>(mouse.posX);
    const auto cursorY = static_cast<int>(mouse.posY);
    // The camera turns only while the right button holds mouse look on.
    if (mouseLook_) {
        pGameCamera.OnMouse(cursorX, cursorY);
    } else {
        pGameCamera.SetMouseReference(cursorX, cursorY);
    }
}

void Application::MouseButtonCallback(GLFWwindow* window, int button,
                                      int action, int /*mods*/) {
    auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
    if (app != nullptr) {
        app->OnMouseButton(*window, button, action);
    }
}

void Application::OnMouseButton(GLFWwindow& window, int button, int action) {
    if (button != GLFW_MOUSE_BUTTON_RIGHT) {
        return;
    }
    mouse.rightButtonPressed = action == GLFW_PRESS;
    // A right click on the UI belongs to the UI, not to mouse look.
    const bool overUi = overlay_ != nullptr && overlay_->WantsMouse();
    if (action == GLFW_PRESS && !overUi) {
        mouseLook_ = true;
        // A hidden, captured cursor turns without limit at the window edges.
        glfwSetInputMode(&window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        if (glfwRawMouseMotionSupported() != 0) {
            glfwSetInputMode(&window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        }
        double x = 0.0;
        double y = 0.0;
        glfwGetCursorPos(&window, &x, &y);
        mouse.Update(x, y);
        pGameCamera.SetMouseReference(static_cast<int>(x), static_cast<int>(y));
    } else if (action == GLFW_RELEASE && mouseLook_) {
        mouseLook_ = false;
        glfwSetInputMode(&window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    }
}

void Application::UpdateCameraMovement(GLFWwindow& window) {
    const double now = glfwGetTime();
    // Clamped so a stalled frame does not throw the camera across the scene.
    const auto seconds =
        static_cast<float>(std::min(now - lastCameraMoveTime_, 0.1));
    lastCameraMoveTime_ = now;
    if (!mouseLook_) {
        return;
    }
    const auto held = [&window](int key) {
        return glfwGetKey(&window, key) == GLFW_PRESS ? 1.0F : 0.0F;
    };
    const glm::vec3 input{held(GLFW_KEY_D) - held(GLFW_KEY_A),
                          held(GLFW_KEY_E) - held(GLFW_KEY_Q),
                          held(GLFW_KEY_W) - held(GLFW_KEY_S)};
    constexpr float kSprintFactor = 4.0F;
    const float sprint = glfwGetKey(&window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS
                             ? kSprintFactor
                             : 1.0F;
    pGameCamera.Move(input, seconds * sprint);
}

void Application::FrameBufferSizeCallback(GLFWwindow* window, int w, int h) {
    auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
    if (app != nullptr) {
        app->OnFrameBufferSize(w, h);
    }
}

void Application::OnFrameBufferSize(int w, int h) {
    width = w;
    height = h;
    if (gBuffer1 != nullptr) {
        gBuffer1->Resize(w, h);
    }
    pGameCamera.OnViewportResize(width, height);
    glViewport(0, 0, width, height);
}

void Application::StartSimulation() {
    animationPhase_ = 0.0;
    yawSnapshots_.Clear();
    yawSnapshots_.Publish(0.0, 0.0F);
    mannequin_.playingClip = mannequin_.clip;
    mannequin_.animator = std::make_unique<Animator>(mannequin_.animations);
    mannequin_.animator->Play(mannequin_.playingClip);
    mannequin_.poses.Clear();
    mannequin_.poses.Publish(0.0, mannequin_.animator->GetPose());
    simulation_ = std::make_unique<SimulationThread>(
        FixedStepClockSettings{.stepSeconds = 1.0 / kSimulationStepsPerSecond},
        [this](const SimulationStep& step) { UpdateSimulation(step); });
}

void Application::UpdateSimulation(const SimulationStep& step) {
    animationPhase_ += step.stepSeconds * kAnimationRadiansPerSecond;
    const auto yaw = static_cast<float>(kAnimationYawAmplitudeDegrees *
                                        std::sin(animationPhase_));
    yawSnapshots_.Publish(step.EndSeconds(), yaw);

    if (const std::size_t clip = mannequin_.clip;
        clip != mannequin_.playingClip) {
        mannequin_.playingClip = clip;
        mannequin_.animator->Play(clip, kClipFadeSeconds);
    }
    mannequin_.animator->Advance(static_cast<float>(step.stepSeconds));
    mannequin_.poses.Publish(step.EndSeconds(),
                             mannequin_.animator->GetPose());
}

float Application::SampleAnimatedYaw() const {
    if (simulation_ == nullptr) {
        return 0.0F;
    }
    // Render one step behind the estimated simulation time so the frame
    // always falls between two published steps.
    const SimulationTiming timing = simulation_->GetTiming();
    const auto sample =
        yawSnapshots_.SampleAt(timing.estimatedSeconds - timing.stepSeconds);
    if (!sample) {
        return 0.0F;
    }
    return std::lerp(sample->previous->value, sample->current->value,
                     static_cast<float>(sample->alpha));
}

void Application::SubmitMannequin() {
    const SimulationTiming timing = simulation_->GetTiming();
    const auto sample = mannequin_.poses.SampleAt(timing.estimatedSeconds -
                                                  timing.stepSeconds);
    if (!sample) {
        return;
    }
    const Pose pose =
        BlendPoses(sample->previous->value, sample->current->value,
                   static_cast<float>(sample->alpha));
    mannequin_.palette.Update(
        *mannequin_.mesh,
        ComputeJointMatrices(mannequin_.animations->skeleton, pose));
    renderQueue.SubmitOpaqueMesh(*mannequin_.mesh, kMannequinTransform,
                                 mannequin_.materials, mannequin_.palette);
}

void Application::RenderScene() {
    renderQueue.Clear();
    const double now = glfwGetTime();
    fountain_->Update(
        static_cast<float>(std::min(now - lastParticleTime_, 0.1)));
    lastParticleTime_ = now;
    renderQueue.SubmitParticles(*fountain_);
    scene.SetAnimatedYaw(SampleAnimatedYaw());
    scene.Submit(renderQueue);
    SubmitMannequin();
    if (crowd_) {
        renderQueue.SubmitInstances(
            *crowd_,
            static_cast<float>(simulation_->GetTiming().estimatedSeconds));
    }
    SceneView sceneView = scene.CreateView(pGameCamera, renderQueue);
    sceneView.lodPixelError = lodPixelError_;
    switch (renderMode) {
        case RenderMode::ForwardRendering:
            forwardPipeline->Render(sceneView, *gBuffer1, *postProcess);
            break;
        case RenderMode::DeferredShading:
            deferredPipeline->Render(sceneView, *forwardPipeline);
            break;
        case RenderMode::ShadowMap:
            deferredPipeline->RenderShadowDebug(sceneView);
            break;
        default: {
            const GBufferDebugView debugView = [this] {
                switch (renderMode) {
                    case RenderMode::PositionBuffer:
                        return GBufferDebugView::Position;
                    case RenderMode::BaseColorBuffer:
                        return GBufferDebugView::BaseColor;
                    case RenderMode::NormalBuffer:
                        return GBufferDebugView::Normal;
                    case RenderMode::MetallicRoughnessBuffer:
                        return GBufferDebugView::MetallicRoughness;
                    case RenderMode::EmissiveBuffer:
                        return GBufferDebugView::Emissive;
                    default:
                        return GBufferDebugView::Position;
                }
            }();
            deferredPipeline->RenderDebug(sceneView, debugView);
            break;
        }
    }
    InterfacePass();
}

void Application::InterfacePass() {
    renderQueue.ClearText();
    renderQueue.ClearDebugLines();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    renderQueue.SubmitDebugLine({.start = glm::vec3(1.0F, 0.0F, 0.0F),
                                 .end = glm::vec3(0.0F),
                                 .color = glm::vec3(1.0F, 0.0F, 0.0F)});
    renderQueue.SubmitDebugLine({.start = glm::vec3(0.0F, 1.0F, 0.0F),
                                 .end = glm::vec3(0.0F),
                                 .color = glm::vec3(0.0F, 1.0F, 0.0F)});
    renderQueue.SubmitDebugLine({.start = glm::vec3(0.0F, 0.0F, 1.0F),
                                 .end = glm::vec3(0.0F),
                                 .color = glm::vec3(0.0F, 0.0F, 1.0F)});
    const auto directionalLights = scene.GetDirectionalLights();
    if (!directionalLights.empty()) {
        DirectionalLight& light = directionalLights.front();
        renderQueue.SubmitDebugLine({.start = glm::vec3(0.0F),
                                     .end = light.GetDirection(),
                                     .color = light.GetColor()});
    }
    debugRenderer->Render(renderQueue.GetDebugLines(), pGameCamera);
    std::string const strCampos =
        ConvertToString(pGameCamera.GetPos().x) + "; " +
        ConvertToString(pGameCamera.GetPos().y) + "; " +
        ConvertToString(pGameCamera.GetPos().z);
    fLine1->SetText(strCampos);
    fLine1->SetPosition(-1.0F, 0.0F);
    fLine1->SetFontSize(24.0F);
    renderQueue.SubmitText(*fLine1);
    CalcFPS();
    fLine1->SetText(ConvertToString(fps));
    fLine1->SetPosition(-1.0F, 0.9F);
    fLine1->SetFontSize(24.0F);
    renderQueue.SubmitText(*fLine1);

    fLine1->SetText(std::string{GetRenderModeDescription(renderMode)});
    fLine1->SetPosition(-1.0F, -0.2F);
    fLine1->SetFontSize(36.0F);
    renderQueue.SubmitText(*fLine1);

    if (simulation_ != nullptr && simulation_->IsPaused()) {
        fLine1->SetText("Paused (P resume, N step)");
        fLine1->SetPosition(-1.0F, 0.8F);
        fLine1->SetFontSize(24.0F);
        renderQueue.SubmitText(*fLine1);
    }

    textRenderer->Render(renderQueue.GetText(), pGameCamera);
    if (overlay_ != nullptr) {
        overlay_->Render();
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}
bool Application::PreInitScene() {
    lastTime = glfwGetTime();
    frameCount = 0;

    // text shader
    {
        textShader =
            CreateShader({{"shaders/text2d.vsh", ShaderType::Vertex},
                          {"shaders/text2d.fsh", ShaderType::Fragment}});
    }
    // Use smart pointer for automatic lifetime management
    interfaceFont = std::make_shared<Font2d>();
    if (!interfaceFont->Load("fonts/MagistralIC_UTF-8.fnt")) {
        return false;
    }
    textRenderer =
        std::make_unique<TextRenderer>(gsl_lite::not_null{textShader});
    if (!textRenderer->RegisterFont(*interfaceFont)) {
        return false;
    }
    fLine1 = std::make_unique<FontLine2d>();
    fLine1->SetFont(interfaceFont);
    return true;
}

namespace {
// A plain glTF metallic-roughness material: a white base color and a flat
// normal map, so the factors alone decide the look.
std::shared_ptr<Material> MakePlainMaterial(
    const std::shared_ptr<Shader>& shader,
    const std::shared_ptr<Texture2D>& white,
    const std::shared_ptr<Texture2D>& flatNormals, const glm::vec4& baseColor,
    float metallic, float roughness) {
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    if (white) {
        material->SetBaseColorTexture(white);
    }
    if (flatNormals) {
        material->SetNormalTexture(flatNormals);
    }
    material->SetBaseColor(baseColor);
    material->SetMetallic(metallic);
    material->SetRoughness(roughness);
    return material;
}

// A material from the boot-loaded Poly Haven maps of `set`; a map that
// failed to load leaves the material's default in its place.
std::shared_ptr<Material> MakeTexturedMaterial(
    const std::shared_ptr<Shader>& shader, const DemoTextureSet& set,
    const TextureCache& textures) {
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    if (const auto diffuse =
            textures.Find(TextureSetMapPath(set, "diff"), ColorSpace::Srgb)) {
        material->SetBaseColorTexture(diffuse);
    }
    if (const auto normals = textures.Find(TextureSetMapPath(set, "nor_gl"),
                                           ColorSpace::Linear)) {
        material->SetNormalTexture(normals);
    }
    if (const auto arm =
            textures.Find(TextureSetMapPath(set, "arm"), ColorSpace::Linear)) {
        material->SetMetallicRoughnessTexture(arm);
        material->SetOcclusionTexture(arm);
    }
    material->SetMetallic(1.0F);
    material->SetRoughness(1.0F);
    material->SetVector("uvScale", {set.repeat, set.repeat, 1.0F, 1.0F});
    return material;
}

// The material a model file describes, from its boot-loaded textures.
std::shared_ptr<Material> MakeModelMaterial(
    const std::shared_ptr<Shader>& shader, const ModelMaterial& source,
    const TextureCache& textures) {
    const auto textureOr = [&textures](const std::string& path,
                                       const char* fallback,
                                       ColorSpace colorSpace) {
        return textures.Find(path.empty() ? fallback : path, colorSpace);
    };
    auto material = MakePlainMaterial(
        shader,
        textureOr(source.baseColorTexture, kWhiteTexture, ColorSpace::Srgb),
        textureOr(source.normalTexture, kFlatNormalTexture, ColorSpace::Linear),
        source.baseColor, source.metallic, source.roughness);
    if (const auto map = textures.Find(source.metallicRoughnessTexture,
                                       ColorSpace::Linear)) {
        material->SetMetallicRoughnessTexture(map);
    }
    if (const auto map =
            textures.Find(source.occlusionTexture, ColorSpace::Linear)) {
        material->SetOcclusionTexture(map);
    }
    if (const auto map =
            textures.Find(source.emissiveTexture, ColorSpace::Srgb)) {
        material->SetEmissiveTexture(map);
    }
    material->SetEmissiveColor(source.emissive);
    return material;
}

// One main-thread GL step of the boot, staggered one per frame: compiles and
// buffer setup never run on a worker, and one per frame keeps the boot
// screen animating while they run. `label` feeds the status line.
struct BootGlStep {
    const char* label;
    std::function<void()> run;
};
}  // namespace

void Application::EnqueueBootAssets(AsyncAssetLoader& loader) {
    // The required models: the scene cannot be built without them.
    for (const char* model : kRequiredModels) {
        const std::string path{model};
        loader.Enqueue(
            path,
            [path] {
                ModelData data = LoadModelData(path);
                BuildLods(data);
                return data;
            },
            [this, path](std::expected<ModelData, std::exception_ptr> result) {
                if (result) {
                    bootAssets_.models.emplace(path, std::move(*result));
                } else {
                    NoteBootFailure(path, result.error());
                }
            });
    }

    // The required billboard color map.
    loader.Enqueue(
        kBillboardTexture,
        [] {
            auto image = DecodeImage(kBillboardTexture, ColorSpace::Srgb);
            if (!image) {
                throw std::runtime_error{"Unable to decode the image"};
            }
            return *std::move(image);
        },
        [this](std::expected<DecodedImage, std::exception_ptr> result) {
            if (result) {
                bootAssets_.billboard = std::move(*result);
            } else {
                NoteBootFailure(kBillboardTexture, result.error());
            }
        });

    // The optional texture sets and the plain reference textures: a material
    // keeps its default in the slot of one that fails.
    std::vector<const DemoTextureSet*> sets{&kGroundSet};
    for (const auto& set : kSphereSets) {
        sets.push_back(&set);
    }
    for (const DemoTextureSet* set : sets) {
        textures_.LoadAsync(loader, TextureSetMapPath(*set, "diff"),
                            ColorSpace::Srgb);
        textures_.LoadAsync(loader, TextureSetMapPath(*set, "nor_gl"),
                            ColorSpace::Linear);
        textures_.LoadAsync(loader, TextureSetMapPath(*set, "arm"),
                            ColorSpace::Linear);
    }
    textures_.LoadAsync(loader, kWhiteTexture, ColorSpace::Srgb);
    textures_.LoadAsync(loader, kFlatNormalTexture, ColorSpace::Linear);
    textures_.LoadAsync(loader, kCheckerTexture, ColorSpace::Srgb);

    // The mannequin, then the textures its materials name.
    loader.Enqueue(
        kMannequinModel,
        [] {
            SkinnedModelData model = LoadSkinnedModelData(kMannequinModel);
            model.animations.clips = LoadAnimationClipData(
                kMannequinClips, model.animations.skeleton);
            BuildLods(model.mesh);
            return model;
        },
        [this,
         &loader](std::expected<SkinnedModelData, std::exception_ptr> result) {
            if (!result) {
                NoteBootFailure(kMannequinModel, result.error());
                return;
            }
            for (const ModelPart& part : result->mesh.parts) {
                const ModelMaterial& material = part.material;
                textures_.LoadAsync(loader, material.baseColorTexture,
                                    ColorSpace::Srgb);
                textures_.LoadAsync(loader, material.emissiveTexture,
                                    ColorSpace::Srgb);
                for (const std::string& path :
                     {material.normalTexture, material.metallicRoughnessTexture,
                      material.occlusionTexture}) {
                    textures_.LoadAsync(loader, path, ColorSpace::Linear);
                }
            }
            bootAssets_.mannequin = std::move(*result);
        });
}

void Application::NoteBootFailure(const std::string& path,
                                  const std::exception_ptr& failure) {
    std::string message{"unknown exception"};
    try {
        std::rethrow_exception(failure);
    } catch (const std::exception& error) {
        message = error.what();
    }
    spdlog::critical("Required asset '{}' failed: {}", path, message);
    // The first failure is the one the boot screen shows.
    if (bootError_.empty()) {
        bootError_ = path + ": " + message;
    }
}

int Application::BootScene(GLFWwindow& window) {
    AsyncAssetLoader loader;
    EnqueueBootAssets(loader);

    // The boot's main-thread GL steps, one per frame: compiles and buffer
    // setup never run on a worker, and staggering them keeps the boot screen
    // animating while they run. Each step's label feeds the status line.
    std::vector<BootGlStep> glSteps{
        {.label = "Compiling mesh shaders",
         .run =
             [this] {
                 meshShader = CreateShader(
                     {{"shaders/vertexShader.vsh", ShaderType::Vertex},
                      {"shaders/fragmentShader.fsh", ShaderType::Fragment}});
                 forwardPipeline = std::make_unique<ForwardPipeline>(
                     gsl_lite::not_null{meshShader});
                 debugShader = CreateShader(
                     {{"shaders/lightVS.vsh", ShaderType::Vertex},
                      {"shaders/lightFS.fsh", ShaderType::Fragment}});
                 debugRenderer = std::make_unique<DebugRenderer>(
                     gsl_lite::not_null{debugShader});
             }},
        {.label = "Building main material",
         .run =
             [this] {
                 mainMaterial =
                     std::make_shared<Material>(gsl_lite::not_null{meshShader});
                 // The transparent teapot: a smooth, pale blue dielectric.
                 mainMaterial->SetBaseColor({0.7F, 0.85F, 1.0F, 1.0F});
                 mainMaterial->SetRoughness(0.1F);
             }},
        {.label = "Building stencil pass",
         .run =
             [this] {
                 DSStencilPassShader = CreateShader(
                     {{"shaders/DSStencilPass.vsh", ShaderType::Vertex}});
                 DSStencilPassMaterial = std::make_shared<Material>(
                     gsl_lite::not_null{DSStencilPassShader});
             }},
        {.label = "Building G-buffer",
         .run =
             [this] {
                 gBuffer1 = std::make_shared<GBuffer>(width, height);
                 DSGeometryPassShader = CreateShader(
                     {{"shaders/DSGeometryPass.vsh", ShaderType::Vertex},
                      {"shaders/DSGeometryPass.fsh", ShaderType::Fragment}});
             }},
        {.label = "Building point light",
         .run =
             [this] {
                 DSPointLightShader = CreateShader(
                     {{"shaders/DSPointLight.vsh", ShaderType::Vertex},
                      {"shaders/DSPointLight.fsh", ShaderType::Fragment}});
                 DSPointLightMaterial = std::make_shared<Material>(
                     gsl_lite::not_null{DSPointLightShader});
             }},
        {.label = "Building directional light",
         .run =
             [this] {
                 DSDirectionalLightShader = CreateShader(
                     {{"shaders/DSDirectionalLight.vsh", ShaderType::Vertex},
                      {"shaders/DSDirectionalLight.fsh",
                       ShaderType::Fragment}});
                 DSDirectionalLightMaterial = std::make_shared<Material>(
                     gsl_lite::not_null{DSDirectionalLightShader});
             }},
        {.label = "Building spot light",
         .run =
             [this] {
                 DSSpotLightShader = CreateShader(
                     {{"shaders/DSSpotLight.vsh", ShaderType::Vertex},
                      {"shaders/DSSpotLight.fsh", ShaderType::Fragment}});
                 DSSpotLightMaterial = std::make_shared<Material>(
                     gsl_lite::not_null{DSSpotLightShader});
             }},
        {.label = "Compiling billboard shader",
         .run =
             [this] {
                 billboardShader = CreateShader(
                     {{"shaders/billboard.vsh", ShaderType::Vertex},
                      {"shaders/billboard.fsh", ShaderType::Fragment},
                      {"shaders/billboard.gsh", ShaderType::Geometry}});
             }},
        {.label = "Building particle system",
         .run =
             [this] {
                 fountain_ = std::make_unique<ParticleSystem>(
                     gsl_lite::not_null{
                         CreateShader({{"shaders/particle_update.vsh",
                                        ShaderType::Vertex}})},
                     gsl_lite::not_null{CreateShader(
                         {{"shaders/particle.vsh", ShaderType::Vertex},
                          {"shaders/particle.gsh", ShaderType::Geometry},
                          {"shaders/particle.fsh", ShaderType::Fragment}})},
                     3000);
                 fountain_->SetEmitter({.boxMin = {0.28F, -0.42F, -1.02F},
                                        .boxMax = {0.32F, -0.4F, -0.98F},
                                        .velocity = {0.0F, 2.0F, 0.0F},
                                        .velocityJitter = {0.4F, 0.4F, 0.4F},
                                        .acceleration = {0.0F, -9.81F, 0.0F},
                                        .lifetime = 0.6F});
                 fountain_->SetLook({.color = {2.0F, 1.1F, 0.3F},
                                     .opacity = 0.8F,
                                     .width = 0.006F,
                                     .stretch = 0.03F,
                                     .additive = true});
                 lastParticleTime_ = glfwGetTime();
             }},
        {.label = "Building post-process",
         .run =
             [this] {
                 postProcess =
                     std::make_shared<PostProcess>(PostProcessResources{
                         .toneMapShader = gsl_lite::not_null{CreateShader(
                             {{"shaders/tonemap.vsh", ShaderType::Vertex},
                              {"shaders/tonemap.fsh", ShaderType::Fragment}})},
                         .bloomDownsampleShader =
                             gsl_lite::not_null{
                                 CreateShader({{"shaders/fullscreen.vsh",
                                                ShaderType::Vertex},
                                               {"shaders/bloom_downsample.fsh",
                                                ShaderType::Fragment}})},
                         .bloomUpsampleShader = gsl_lite::not_null{CreateShader(
                             {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                              {"shaders/bloom_upsample.fsh",
                               ShaderType::Fragment}})},
                         .skyShader = gsl_lite::not_null{CreateShader(
                             {{"shaders/sky.vsh", ShaderType::Vertex},
                              {"shaders/sky.fsh", ShaderType::Fragment}})},
                     });
                 // A 100,000 lux sun, pre-exposed by the camera, still
                 // overflows a plain clamp, so the demo tone maps with ACES.
                 postProcess->SetToneMapping(
                     ToneMapping{.op = ToneMapOperator::Aces});
                 // The procedural sky is the scene's sky: an atmosphere model
                 // lit by a 100,000 lux sun at the demo's default height, with
                 // a full moon of 0.2 lux opposite it.
                 SkySettings sky;
                 sky.enabled = true;
                 sky.model = SkyModel::Atmosphere;
                 const glm::vec3 toward = SunDirection(skySunDegrees_);
                 sky.sun = {.direction = toward,
                            .color = glm::vec3(1.0F),
                            .illuminance = kSunlight,
                            .radiusDegrees = 1.0F};
                 sky.moon = {.direction = -toward,
                             .illuminance = kMoonlight,
                             .radiusDegrees = 1.0F};
                 postProcess->SetSky(sky);
             }},
        {.label = "Building deferred pipeline",
         .run =
             [this] {
                 deferredPipeline = std::make_unique<
                     DeferredPipeline>(DeferredPipelineResources{
                     .gBuffer = gsl_lite::not_null{gBuffer1},
                     .geometryShader = gsl_lite::not_null{DSGeometryPassShader},
                     .stencilShader = gsl_lite::not_null{DSStencilPassShader},
                     .pointLightShader = gsl_lite::not_null{DSPointLightShader},
                     .spotLightShader = gsl_lite::not_null{DSSpotLightShader},
                     .directionalLightShader =
                         gsl_lite::not_null{DSDirectionalLightShader},
                     .postProcess = gsl_lite::not_null{postProcess},
                     .stencilMaterial =
                         gsl_lite::not_null{DSStencilPassMaterial},
                     .pointLightMaterial =
                         gsl_lite::not_null{DSPointLightMaterial},
                     .spotLightMaterial =
                         gsl_lite::not_null{DSSpotLightMaterial},
                     .directionalLightMaterial =
                         gsl_lite::not_null{DSDirectionalLightMaterial},
                     // The shadow debug view shows a shadow map's depth as
                     // grayscale.
                     .shadowDebugShader = CreateShader(
                         {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                          {"shaders/shadowDebug.fsh", ShaderType::Fragment}}),
                     .ssrMarchShader = CreateShader(
                         {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                          {"shaders/DSScreenSpaceReflections.fsh",
                           ShaderType::Fragment}}),
                     .ssrFoldShader = CreateShader(
                         {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                          {"shaders/DSAddToLight.fsh",
                           ShaderType::Fragment}})});
                 // The march budget is the showcase's: a screen-constant
                 // step is millimetre-small across the dozen metres to
                 // the panels, so the step and the step count are raised
                 // until the march can reach them. The thickness stays
                 // well under the spheres' 0.05 radius.
                 deferredPipeline->SetScreenSpaceReflections(
                     ScreenSpaceReflectionSettings{.enabled = true,
                                                   .maxSteps = 128,
                                                   .thickness = 0.015F,
                                                   .stepScale = 6.0F});
                 if (const auto saved = LoadRenderSettings(
                         kRenderSettingsFile, CurrentRenderSettings())) {
                     ApplyRenderSettings(*saved, *deferredPipeline,
                                         *forwardPipeline, *postProcess);
                 }
             }},
    };

    std::size_t nextGlStep = 0;
    // Set once the first required failure has landed: the error line stays up
    // for the linger period so it can be read.
    double failureDeadline = 0.0;

    while (glfwWindowShouldClose(&window) == 0) {
        // Deliver finished loads first; the texture uploads happen inside
        // their callbacks, on this thread.
        loader.Poll();
        // A step that throws — a shader that fails to compile, an engine
        // default texture missing under the Material constructor — is a
        // required failure like any other: the error line shows it and the
        // boot gives up instead of assembling half-built. Once one has
        // landed the remaining steps are moot, and some cannot even run
        // without what failed.
        if (bootError_.empty() && nextGlStep < glSteps.size()) {
            try {
                glSteps[nextGlStep].run();
            } catch (...) {
                NoteBootFailure(glSteps[nextGlStep].label,
                                std::current_exception());
            }
            ++nextGlStep;
        }

        const AsyncAssetLoader::Status status = loader.GetStatus();
        const bool assetsDone = status.done == status.total;
        const bool bootDone = assetsDone && nextGlStep >= glSteps.size();

        BootScreenInfo info;
        info.progress = status.total == 0
                            ? 0.0F
                            : static_cast<float>(status.done) /
                                  static_cast<float>(status.total);
        if (!bootError_.empty()) {
            info.failed = true;
            info.error = bootError_;
            info.status = "Required asset failed";
            if (failureDeadline == 0.0) {
                failureDeadline = glfwGetTime() + kBootFailureLingerSeconds;
            }
        } else if (bootDone) {
            info.status = "Assembling scene...";
            info.progress = 1.0F;
        } else if (!status.label.empty()) {
            info.status = "Loading " + status.label;
        } else if (nextGlStep < glSteps.size()) {
            info.status = glSteps[nextGlStep].label;
        } else {
            info.status = "Preparing...";
        }

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        overlay_->BeginFrame();
        DrawBootScreen(info);
        overlay_->Render();
        glfwSwapBuffers(&window);
        glfwPollEvents();

        if (!bootError_.empty()) {
            // The error line lingers; closing the window ends the boot early.
            if (glfwWindowShouldClose(&window) != 0 ||
                glfwGetTime() >= failureDeadline) {
                return EXIT_FAILURE;
            }
        } else if (bootDone) {
            AssembleScene();
            return EXIT_SUCCESS;
        }
    }
    // The window closed mid-boot; the loader's destructor joins its workers.
    return EXIT_FAILURE;
}

void Application::AssembleScene() {
    // The boot's GL steps compiled the shaders and built the pipeline, and
    // the loader delivered every asset: here the scene is assembled from
    // them, in the old InitScene's order, all on the render thread.

    // The meshes upload their boot-imported data on this thread.
    const MeshHandle transparentTeapot =
        scene.AddMesh(Mesh(gsl_lite::not_null{mainMaterial},
                           std::move(bootAssets_.models.at(kTeapotModel))));
    const MeshHandle sphere =
        scene.AddMesh(Mesh(gsl_lite::not_null{mainMaterial},
                           std::move(bootAssets_.models.at(kGeosphereModel))));
    const MeshHandle plane =
        scene.AddMesh(Mesh(gsl_lite::not_null{mainMaterial},
                           std::move(bootAssets_.models.at(kPlaneModel))));
    const MeshHandle cube =
        scene.AddMesh(Mesh(gsl_lite::not_null{mainMaterial},
                           std::move(bootAssets_.models.at(kCubeModel))));

    // setup lights and unit vectors
    {
        // The demo is a daylight scene in the engine's photometric units:
        // the sun is a directional light of daylight lux travelling away
        // from the procedural sky's sun, the lamps quote their lumen output,
        // and the camera exposes for sunny daylight below.
        const glm::vec3 towardSun = SunDirection(skySunDegrees_);
        scene.AddDirectionalLight(DirectionalLight(-towardSun.x, -towardSun.y,
                                                   -towardSun.z,  // direction
                                                   1.0F, 1.0F, 1.0F,  // tint
                                                   kSunlight));  // illuminance
        // An 800 lumen lamp is 63.66 candela spread over the whole sphere.
        scene.AddPointLight(PointLight(0, 1, -0.2,     // position
                                       1.0, 1.0, 1.0,  // tint
                                       IntensityFromPower(kRoomLamp)));
        scene.AddPointLight(PointLight(1.5, 0.4, 0.0,  // position
                                       0.3, 0.3, 1.0,  // tint
                                       IntensityFromPower(kAccentLamp)));
        // A spotlight is a directional fixture, spec'd in candela in its
        // beam rather than lumens over the whole sphere.
        scene.AddSpotLight(SpotLight(1.5F, 0.0F, 0.5F,  // target
                                     1.0F, 0.4F, 0.4F,  // tint
                                     0.0F, 1.0F, 0.0F,  // position
                                     35.0F,             // cutoff in degrees
                                     1000.0_cd));       // intensity
        // The camera exposes the scene for sunny daylight, EV100 14; the
        // tone mapping controls fine-tune from there.
        pGameCamera.SetExposure(Exposure(14.0F));
    }

    // other
    {
        // The billboard takes its boot-decoded color map; the shader was one
        // of the boot's GL steps.
        scene.AddBillboard(Billboard(gsl_lite::not_null{billboardShader},
                                     std::move(*bootAssets_.billboard)),
                           glm::vec3(0.0F));

        // The ground is Poly Haven's forest ground, tiled ten times: one tile
        // covers 3 m of the 30 m plane.
        const auto groundMaterial =
            MakeTexturedMaterial(meshShader, kGroundSet, textures_);
        scene.AddMeshInstance(
            plane,
            Transform{.position = glm::vec3(0.0F, kGroundHeight, 0.0F),
                      .rotationDegrees = glm::vec3(0.0F),
                      .scale = glm::vec3(kGroundSize)},
            groundMaterial);
        const int crowdTiles =
            static_cast<int>(std::ceil(CrowdSide(crowdSize_) / kGroundSize));
        for (int row = 0; row < crowdTiles; ++row) {
            for (int column = 0; column < crowdTiles; ++column) {
                const float x = static_cast<float>(column) -
                                static_cast<float>(crowdTiles - 1) / 2.0F;
                scene.AddMeshInstance(
                    plane,
                    Transform{.position = {x * kGroundSize, kGroundHeight,
                                           -kGroundSize *
                                               static_cast<float>(row + 1)},
                              .scale = glm::vec3(kGroundSize)},
                    groundMaterial);
            }
        }
        // The spheres mix scanned materials (Poly Haven, CC0) with two plain
        // metals as references: polished gold and brushed copper (base
        // colors are linear glTF values). A map that failed to load leaves
        // the material's default in its place.
        const auto white = textures_.Find(kWhiteTexture, ColorSpace::Srgb);
        const auto flat =
            textures_.Find(kFlatNormalTexture, ColorSpace::Linear);
        std::vector<std::shared_ptr<Material>> sphereMaterials;
        sphereMaterials.reserve(kSphereSets.size() + 2);
        for (const auto& set : kSphereSets) {
            sphereMaterials.push_back(
                MakeTexturedMaterial(meshShader, set, textures_));
        }
        sphereMaterials.push_back(MakePlainMaterial(
            meshShader, white, flat, {1.0F, 0.766F, 0.336F, 1.0F}, 1.0F,
            0.2F));  // polished gold
        sphereMaterials.push_back(MakePlainMaterial(
            meshShader, white, flat, {0.955F, 0.638F, 0.538F, 1.0F}, 1.0F,
            0.55F));  // brushed copper
        // Every seventh sphere glows cyan in a checker pattern, for the
        // emissive buffer to show: its color is luminance in nits, bright
        // LEDs that still read against the daylight exposure.
        auto glowMaterial =
            std::make_shared<Material>(gsl_lite::not_null{meshShader});
        if (const auto checker =
                textures_.Find(kCheckerTexture, ColorSpace::Srgb)) {
            glowMaterial->SetEmissiveTexture(checker);
        }
        // A plain checker: the flat normal map keeps the default one's
        // embossed letters off it.
        glowMaterial->SetNormalTexture(flat);
        glowMaterial->SetEmissiveColor({2000.0F, 8000.0F, 10000.0F});
        const auto kSphereMaterialCount =
            static_cast<int>(sphereMaterials.size());
        const PerlinNoise noise(1, 10.3, 0.5, 2, 42);
        for (int row = -kGridExtentSteps; row < kGridExtentSteps; ++row) {
            const float i = static_cast<float>(row) / kGridStepsPerUnit;
            for (int column = -kGridExtentSteps; column < kGridExtentSteps;
                 ++column) {
                const float j = static_cast<float>(column) / kGridStepsPerUnit;
                scene.AddMeshInstance(
                    sphere,
                    Transform{
                        .position = glm::vec3(
                            i, static_cast<float>(noise.GetHeight(i, j)), j),
                        .rotationDegrees = glm::vec3(0.0F),
                        .scale = glm::vec3(0.05F)},
                    (row + column) % 7 == 0
                        ? glowMaterial
                        : sphereMaterials.at(static_cast<std::size_t>(
                              ((row - column) % kSphereMaterialCount +
                               kSphereMaterialCount) %
                              kSphereMaterialCount)),
                    RenderLayer::Opaque, 1.0F, true);
            }
        }
        scene.AddMeshInstance(
            transparentTeapot,
            Transform{.position = glm::vec3(0.0F, -1.0F, -3.0F),
                      .rotationDegrees = glm::vec3(0.0F),
                      .scale = glm::vec3(0.05F)},
            mainMaterial, RenderLayer::Transparent, 0.45F, true);
        // The reflections showcase: a polished steel platform mirroring
        // three coloured emissive panels (decision 9 of the plan). The
        // panels stay low: from the demo camera, between the ground and
        // the sphere canopy, only low panels mirror onto the near platform.
        const auto platform =
            MakePlainMaterial(meshShader, white, flat,
                              {0.32F, 0.34F, 0.38F, 1.0F}, 1.0F, 0.15F);
        scene.AddMeshInstance(
            cube,
            Transform{.position = glm::vec3(0.0F, -3.2F, -10.5F),
                      .scale = glm::vec3(5.0F, 0.25F, 4.0F)},
            platform);
        // The panels outshine the sky the platform mirrors, so the
        // reflections stay legible against it; three colours so the
        // reflection is not one smear.
        const std::array panelColours{
            glm::vec3{4500.0F, 18000.0F, 27000.0F},  // cyan
            glm::vec3{27000.0F, 12000.0F, 1800.0F},  // amber
            glm::vec3{24000.0F, 3600.0F, 18000.0F},  // magenta
        };
        const std::array panelPositions{
            glm::vec3{-2.6F, -2.2F, -10.5F},
            glm::vec3{0.0F, -2.2F, -11.5F},
            glm::vec3{2.6F, -2.2F, -10.5F},
        };
        for (std::size_t i = 0; i < panelColours.size(); ++i) {
            auto panelMaterial =
                std::make_shared<Material>(gsl_lite::not_null{meshShader});
            panelMaterial->SetBaseColor({0.02F, 0.02F, 0.02F, 1.0F});
            panelMaterial->SetNormalTexture(flat);
            panelMaterial->SetEmissiveColor(panelColours[i]);
            scene.AddMeshInstance(cube,
                                  Transform{.position = panelPositions[i],
                                            .scale =
                                                glm::vec3(1.0F, 0.75F, 0.05F)},
                                  panelMaterial);
        }
    }

    SkinnedModelData& mannequin = *bootAssets_.mannequin;
    for (const ModelPart& part : mannequin.mesh.parts) {
        mannequin_.materials.push_back(
            MakeModelMaterial(meshShader, part.material, textures_));
    }
    mannequin_.mesh = std::make_unique<Mesh>(gsl_lite::not_null{mainMaterial},
                                             std::move(mannequin.mesh));
    mannequin_.animations =
        std::make_shared<const AnimationSet>(std::move(mannequin.animations));
    mannequin_.clip =
        mannequin_.animations->FindClip(kMannequinFirstClip).value_or(0);
    if (crowdSize_ > 0) {
        AddCrowd();
    }
    textures_.ReleaseUnused();

    glFlush();

    // The capture tooling counts frames from the first rendered scene frame.
    autoCaptureFrameCount_ = 0;
}

void Application::AddCrowd() {
    const std::vector<AnimationClip>& clips = mannequin_.animations->clips;
    const float side = CrowdSide(crowdSize_);
    const auto columns = static_cast<std::size_t>(
        std::ceil(std::sqrt(static_cast<double>(crowdSize_))));
    const float spacing = side / static_cast<float>(columns);
    std::mt19937 random(1);
    std::uniform_real_distribution<float> unit(0.0F, 1.0F);
    std::vector<GroupInstance> people(crowdSize_);
    for (std::size_t index = 0; index < people.size(); ++index) {
        // One person at a random spot of each cell, so few overlap.
        const float x =
            (static_cast<float>(index % columns) + unit(random)) * spacing;
        const float z =
            (static_cast<float>(index / columns) + unit(random)) * spacing;
        const float halfYaw = std::numbers::pi_v<float> * unit(random);
        const std::size_t clip = index % clips.size();
        people[index] = {
            .position = {x - side / 2.0F, kGroundHeight, kCrowdFrontZ - z},
            .scale = 1.0F,
            .rotation =
                {0, static_cast<std::int16_t>(std::sin(halfYaw) * 32767.0F), 0,
                 static_cast<std::int16_t>(std::cos(halfYaw) * 32767.0F)},
            .clip = static_cast<std::uint32_t>(clip),
            .startSeconds = clips[clip].durationSeconds * unit(random)};
    }

    crowdClips_ =
        std::make_unique<BakedClips>(*mannequin_.animations, *mannequin_.mesh);
    crowd_ = std::make_unique<InstanceGroup>(
        *mannequin_.mesh, mannequin_.materials, *crowdClips_);
    try {
        crowd_->Update(people);
    } catch (const std::length_error& error) {
        spdlog::error("No crowd of {}: {}", crowdSize_, error.what());
        crowd_.reset();
        return;
    }

    // Far enough for all of them to be dots.
    const float distance = 800.0F + side;
    pGameCamera.SetZFar(2.0F * distance);
    pGameCamera.SetMoveSpeed(30.0F);
    if (!hasInitialCameraPose_) {
        // From the sun's side, so the lit sides show.
        const float offset = distance * std::numbers::sqrt2_v<float> / 2.0F;
        SetInitialCameraPose(
            {0.0F, kGroundHeight + offset, kCrowdFrontZ - side / 2.0F - offset},
            180.0F, -45.0F);
    }
}

void Application::DrawDebugUi() {
    constexpr ImVec2 kPosition{16.0F, 80.0F};
    ImGui::SetNextWindowPos(kPosition, ImGuiCond_FirstUseEver);
    // End() is required even when Begin() reports the window collapsed.
    if (!ImGui::Begin("NEE demo", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    ImGui::Text("%.1f FPS", static_cast<double>(fps));
    const glm::vec3& position = pGameCamera.GetPos();
    ImGui::Text("Camera %.2f, %.2f, %.2f", static_cast<double>(position.x),
                static_cast<double>(position.y),
                static_cast<double>(position.z));

    const std::string current{GetRenderModeDescription(renderMode)};
    if (ImGui::BeginCombo("Render mode", current.c_str())) {
        for (const RenderModeDescriptor& entry : kRenderModes) {
            const std::string label{entry.description};
            if (ImGui::Selectable(label.c_str(), entry.mode == renderMode)) {
                renderMode = entry.mode;
            }
        }
        ImGui::EndCombo();
    }
    DrawCameraControls();
    DrawToneMappingControls();
    DrawRenderStatistics();
    ImGui::SeparatorText("Screen-space reflections");
    ScreenSpaceReflectionSettings reflections =
        deferredPipeline->GetScreenSpaceReflections();
    if (ImGui::Checkbox("Enabled", &reflections.enabled)) {
        deferredPipeline->SetScreenSpaceReflections(reflections);
    }
    DrawShadowControls();
    if (ImGui::Button("Save render settings")) {
        SaveRenderSettings(CurrentRenderSettings(), kRenderSettingsFile);
    }

    if (simulation_ != nullptr) {
        DrawAnimationControls();
    }
    ImGui::End();
}

RenderSettings Application::CurrentRenderSettings() const {
    return {.shadows = deferredPipeline->GetShadows(),
            .reflections = deferredPipeline->GetScreenSpaceReflections(),
            .bloom = postProcess->GetBloom(),
            .toneMapping = postProcess->GetToneMapping()};
}

void Application::DrawShadowControls() {
    ImGui::SeparatorText("Shadows");
    ShadowSettings shadows = deferredPipeline->GetShadows();
    const std::string current = std::to_string(shadows.resolution);
    if (!ImGui::BeginCombo("Resolution", current.c_str())) {
        return;
    }
    for (const int resolution : {512, 1024, 2048, 4096}) {
        const std::string label = std::to_string(resolution);
        if (ImGui::Selectable(label.c_str(),
                              resolution == shadows.resolution)) {
            shadows = {.resolution = resolution,
                       .pointResolution = resolution / 4};
            deferredPipeline->SetShadows(shadows);
            forwardPipeline->SetShadows(shadows);
        }
    }
    ImGui::EndCombo();
}

void Application::DrawCameraControls() {
    ImGui::SeparatorText("Camera");
    ImGui::TextUnformatted(
        "Hold right mouse: look, WASD move, Q/E down/up, Shift faster");
    float sensitivity = pGameCamera.GetLookSensitivity();
    if (ImGui::SliderFloat("Look speed (deg/px)", &sensitivity, 0.02F, 0.6F,
                           "%.2f")) {
        pGameCamera.SetLookSensitivity(sensitivity);
    }
    float speed = pGameCamera.GetMoveSpeed();
    if (ImGui::SliderFloat("Move speed (m/s)", &speed, 0.5F, 30.0F, "%.1f",
                           ImGuiSliderFlags_Logarithmic)) {
        pGameCamera.SetMoveSpeed(speed);
    }
}

void Application::DrawRenderStatistics() {
    // The opaque meshes and batches of the last frame, from the pipeline
    // that drew it.
    ImGui::SeparatorText("Rendering");
    const RenderStatistics& statistics =
        renderMode == RenderMode::ForwardRendering
            ? forwardPipeline->GetStatistics()
            : deferredPipeline->GetStatistics();
    ImGui::Text("Meshes: %zu drawn, %zu culled", statistics.meshesDrawn,
                statistics.meshesCulled);
    ImGui::Text("Batches: %zu drawn (%zu instances), %zu culled",
                statistics.batchesDrawn, statistics.batchInstancesDrawn,
                statistics.batchesCulled);
    ImGui::Text("Draw calls: %zu", statistics.drawCalls);
    ImGui::Text("Triangles: %zu", statistics.trianglesDrawn);
    ImGui::SliderFloat("LOD pixel error", &lodPixelError_, 0.0F, 4.0F, "%.1f");
}

void Application::DrawToneMappingControls() {
    ImGui::SeparatorText("Tone mapping");
    ToneMapping toneMapping = postProcess->GetToneMapping();
    constexpr std::array<const char*, 3> kOperators{"None (clamp)", "Reinhard",
                                                    "ACES"};
    int selected = static_cast<int>(toneMapping.op);
    bool changed = ImGui::Combo("Operator", &selected, kOperators.data(),
                                static_cast<int>(kOperators.size()));
    // The correction rides on the camera's EV100 14 daylight exposure: the
    // positive stops bring the lamps (about +8 at a metre) and the moonlit
    // scene (about +16) up from their dimness below the sun, the negative
    // ones let the daylight scene be pushed down into dusk.
    changed |= ImGui::SliderFloat("Exposure correction (EV)",
                                  &toneMapping.exposure, -8.0F, 16.0F, "%+.2f");
    if (changed) {
        toneMapping.op = static_cast<ToneMapOperator>(selected);
        postProcess->SetToneMapping(toneMapping);
    }
    BloomSettings bloom = postProcess->GetBloom();
    bool bloomChanged =
        ImGui::SliderFloat("Bloom", &bloom.strength, 0.0F, 1.0F, "%.3f");
    bloomChanged |= ImGui::SliderFloat("Bloom threshold", &bloom.threshold,
                                       0.0F, 4.0F, "%.2f");
    bloomChanged |=
        ImGui::SliderFloat("Bloom radius", &bloom.radius, 0.5F, 3.0F, "%.2f");
    if (bloomChanged) {
        postProcess->SetBloom(bloom);
    }
    DrawSkyControls();
}

void Application::DrawSkyControls() {
    ImGui::SeparatorText("Sky");
    SkySettings sky = postProcess->GetSky();
    bool changed = ImGui::Checkbox("Procedural sky", &sky.enabled);
    bool atmosphere = sky.model == SkyModel::Atmosphere;
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Atmosphere", &atmosphere);
    changed |= ImGui::SliderFloat("Sun height", &skySunDegrees_, -20.0F, 90.0F,
                                  "%.1f deg");
    changed |= ImGui::SliderFloat("Stars", &sky.stars, 0.0F, 4.0F, "%.1f");
    changed |=
        ImGui::SliderFloat("Clouds", &sky.cloudCover, 0.0F, 1.0F, "%.2f");
    if (changed) {
        sky.model = atmosphere ? SkyModel::Atmosphere : SkyModel::Gradient;
        const glm::vec3 toward = SunDirection(skySunDegrees_);
        // The bodies' light is their tint times their illuminance in lux:
        // the sun is the same daylight sun the scene's directional light
        // casts, the full moon its faint 0.2 lux. The gradient sky's
        // background is styled in nits and ignores the sun's lux; only its
        // disc takes it.
        sky.sun = {.direction = toward,
                   .color = atmosphere ? glm::vec3(1.0F)
                                       : glm::vec3(1.0F, 0.875F, 0.6875F),
                   .illuminance = kSunlight,
                   .radiusDegrees = 1.0F};
        // A full moon opposite the sun.
        sky.moon = {.direction = -toward,
                    .illuminance = kMoonlight,
                    .radiusDegrees = 1.0F};
        sky.glowColor = glm::vec3(0.6F, 0.4F, 0.2F);
        sky.cloudColor = glm::vec3(0.3F);
        postProcess->SetSky(sky);
        // The scene's sun follows the sky's sun: same direction, same lux.
        if (const auto lights = scene.GetDirectionalLights(); !lights.empty()) {
            lights.front().SetDirection(-toward);
        }
    }
}

void Application::DrawAnimationControls() {
    ImGui::SeparatorText("Animation");
    bool paused = simulation_->IsPaused();
    if (ImGui::Checkbox("Paused", &paused)) {
        simulation_->SetPaused(paused);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!paused);
    if (ImGui::Button("Step")) {
        simulation_->RequestSingleStep();
    }
    ImGui::EndDisabled();
    if (ImGui::SliderFloat("Time scale", &timeScale_, 0.0F, 4.0F, "%.2fx")) {
        simulation_->SetTimeScale(timeScale_);
    }
    ImGui::SetItemTooltip("Simulation steps per real second, relative");
    const std::vector<AnimationClip>& clips = mannequin_.animations->clips;
    if (ImGui::BeginCombo("Mannequin", clips.at(mannequin_.clip).name.c_str())) {
        for (std::size_t clip = 0; clip < clips.size(); ++clip) {
            if (ImGui::Selectable(clips[clip].name.c_str(),
                                  clip == mannequin_.clip)) {
                mannequin_.clip = clip;
            }
        }
        ImGui::EndCombo();
    }
}

void Application::SetInitialCameraPose(const glm::vec3& position,
                                       float yawDegrees, float pitchDegrees) {
    hasInitialCameraPose_ = true;
    initialCameraPos_ = position;
    initialCameraYaw_ = yawDegrees;
    initialCameraPitch_ = pitchDegrees;
}

void Application::EnableAutoCapture(const std::string& path) {
    autoCapture_ = true;
    autoCapturePath_ = path;
}

int Application::Run(GLFWwindow& window) {
    glfwSetWindowUserPointer(&window, this);
    glfwSetFramebufferSizeCallback(&window, &FrameBufferSizeCallback);
    glfwSetKeyCallback(&window, &KeyCallback);
    glfwSetCursorPosCallback(&window, &MousePosCallBack);
    glfwSetMouseButtonCallback(&window, &MouseButtonCallback);
    glfwMakeContextCurrent(&window);

    int result = EXIT_SUCCESS;
    {
        glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
        glEnable(GL_CULL_FACE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        glFrontFace(GL_CCW);
        glCullFace(GL_BACK);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glViewport(0, 0, width, height);

        // After the demo's own callbacks, which ImGui forwards events to.
        overlay_ = std::make_unique<ImGuiOverlay>(window);
        // A font failure skips the boot: without the font the interface
        // pass would crash on its first frame.
        if (!PreInitScene() || BootScene(window) != EXIT_SUCCESS) {
            result = EXIT_FAILURE;
        } else {
            StartSimulation();
            if (hasInitialCameraPose_) {
                // Rebuild the camera at the requested pose, keeping the demo's
                // field of view, clip planes and exposure (the scene's EV100
                // daylight setting, which a fresh camera would reset).
                const Exposure exposure = pGameCamera.GetExposure();
                const float lookSensitivity = pGameCamera.GetLookSensitivity();
                const float moveSpeed = pGameCamera.GetMoveSpeed();
                pGameCamera =
                    Camera{pGameCamera.GetWidth(),
                           pGameCamera.GetHeight(),
                           pGameCamera.GetFov(),
                           pGameCamera.GetZNear(),
                           pGameCamera.GetZFar(),
                           initialCameraPos_,
                           CameraForwardFromYawPitch(initialCameraYaw_,
                                                     initialCameraPitch_),
                           glm::vec3{0.0F, 1.0F, 0.0F}};
                pGameCamera.SetExposure(exposure);
                pGameCamera.SetLookSensitivity(lookSensitivity);
                pGameCamera.SetMoveSpeed(moveSpeed);
            }
            while (glfwWindowShouldClose(&window) == 0) {
                if (const std::exception_ptr failure =
                        simulation_->GetFailure()) {
                    LogSimulationFailure(failure);
                    result = EXIT_FAILURE;
                    break;
                }
                UpdateCameraMovement(window);
                overlay_->BeginFrame();
                DrawDebugUi();
                RenderScene();
                if (autoCapture_ &&
                    ++autoCaptureFrameCount_ >= kAutoCaptureFrameDelay) {
                    // The framebuffer holds this frame's composited image;
                    // capture before the swap, then close the window.
                    const auto saved =
                        SaveScreenshot(autoCapturePath_, width, height);
                    if (saved) {
                        spdlog::info("Auto-captured screenshot to {}",
                                     autoCapturePath_);
                    } else {
                        spdlog::error("Auto-capture failed: {}", saved.error());
                        result = EXIT_FAILURE;
                    }
                    glfwSetWindowShouldClose(&window, GLFW_TRUE);
                }
                glfwSwapBuffers(&window);
                glfwPollEvents();
            }
            simulation_.reset();
        }
        // Restores the demo's callbacks; the GL context is still current.
        overlay_.reset();
    }

    glfwSetWindowUserPointer(&window, nullptr);
    return result;
}

int main(int argc, char* argv[]) {
    ConfigureLogging(argc > 0 ? std::filesystem::path(argv[0])
                              : std::filesystem::path("NEE"));
    // Command-line capture tooling: --cam x,y,z,yaw,pitch starts the camera at
    // that pose; --shot [path] saves a screenshot a few frames after the scene
    // is up, then exits. The path may be given as "--shot path" or
    // "--shot=path"; a bare "--shot" captures to screenshots/autocapture.jpg.
    // --crowd count adds that many animated mannequins.
    bool hasCameraPose = false;
    glm::vec3 cameraPosePos{0.0F};
    float cameraPoseYaw = 0.0F;
    float cameraPosePitch = 0.0F;
    bool hasAutoCapture = false;
    std::string autoCapturePath;
    std::size_t crowdSize = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg.rfind("--cam=", 0) == 0) {
            const std::string value = arg.substr(6);
            hasCameraPose = ParseCameraPose(value, cameraPosePos, cameraPoseYaw,
                                            cameraPosePitch);
            if (!hasCameraPose) {
                spdlog::warn("Ignoring --cam={}: expected x,y,z,yaw,pitch",
                             value);
            }
        } else if (arg == "--cam" && i + 1 < argc) {
            const std::string value = argv[++i];
            hasCameraPose = ParseCameraPose(value, cameraPosePos, cameraPoseYaw,
                                            cameraPosePitch);
            if (!hasCameraPose) {
                spdlog::warn("Ignoring --cam {}: expected x,y,z,yaw,pitch",
                             value);
            }
        } else if (arg.rfind("--shot=", 0) == 0) {
            autoCapturePath = arg.substr(7);
            hasAutoCapture = true;
        } else if (arg == "--shot") {
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                autoCapturePath = argv[++i];
            } else {
                autoCapturePath = "screenshots/autocapture.jpg";
            }
            hasAutoCapture = true;
        } else if (arg == "--crowd" && i + 1 < argc) {
            const std::string value = argv[++i];
            const auto [end, error] = std::from_chars(
                value.data(), value.data() + value.size(), crowdSize);
            if (error != std::errc{} || end != value.data() + value.size()) {
                spdlog::warn("Ignoring --crowd {}: expected a count", value);
                crowdSize = 0;
            }
        }
    }
    glfwSetErrorCallback(&Application::ErrorCallback);
    if (glfwInit() == 0) {
        return EXIT_FAILURE;
    }
    glfwWindowHint(GLFW_SAMPLES, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    std::string title("HOGL ");
    title += AutoVersion::STATUS;
    title += " ";
    title += static_cast<const char*>(AutoVersion::FULLVERSION_STRING);
    title += " build ";
    title += ConvertToString(AutoVersion::BUILDS_COUNT);
    GLFWwindow* window = glfwCreateWindow(WINDOW_WIDTH, WINDOW_HEIGHT,
                                          title.c_str(), nullptr, nullptr);
    if (window == nullptr) {
        glfwTerminate();
        return EXIT_FAILURE;
    }
    glfwMakeContextCurrent(window);
    if (gladLoadGL(static_cast<GLADloadfunc>(glfwGetProcAddress)) == 0) {
        spdlog::critical("Failed to initialize GLAD");
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }
    const int glMajor = glfwGetWindowAttrib(window, GLFW_CONTEXT_VERSION_MAJOR);
    const int glMinor = glfwGetWindowAttrib(window, GLFW_CONTEXT_VERSION_MINOR);
    const int profile = glfwGetWindowAttrib(window, GLFW_OPENGL_PROFILE);
    // OpenGL returns null-terminated byte strings through GLubyte pointers.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* version =
        reinterpret_cast<const char*>(glGetString(GL_VERSION));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* renderer =
        reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* profileName = "unspecified";
    if (profile == GLFW_OPENGL_COMPAT_PROFILE) {
        profileName = "compatibility";
    } else if (profile == GLFW_OPENGL_CORE_PROFILE) {
        profileName = "core";
    }
    spdlog::info("OpenGL {}.{} [{}] ({}), renderer: {}", glMajor, glMinor,
                 profileName, version != nullptr ? version : "unknown",
                 renderer != nullptr ? renderer : "unknown");
    if (!GLAD_GL_VERSION_4_6) {
        spdlog::critical("OpenGL 4.6 or newer is required");
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }
    if (profile != GLFW_OPENGL_CORE_PROFILE) {
        spdlog::critical("This renderer requires an OpenGL core context");
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }

    int result = 0;
    {
        Application app;
        if (hasCameraPose) {
            app.SetInitialCameraPose(cameraPosePos, cameraPoseYaw,
                                     cameraPosePitch);
        }
        if (hasAutoCapture) {
            app.EnableAutoCapture(autoCapturePath);
        }
        app.SetCrowdSize(crowdSize);
        result = app.Run(*window);
    }  // Destroy GL resources while the window's context still exists.
    glfwDestroyWindow(window);
    glfwTerminate();
    spdlog::shutdown();
    return result;
}
