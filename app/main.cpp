#include "Main.hpp"

#include <GLFW/glfw3.h>
#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <expected>
#include <filesystem>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <initializer_list>
#include <memory>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "Camera.hpp"
#include "Light.hpp"
#include "Screenshot.hpp"
#include "Shader.hpp"
#include "Texture.hpp"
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
    if (std::sscanf(text.c_str(), "%f,%f,%f,%f,%f", &x, &y, &z, &yaw,
                    &pitch) != 5) {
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
    simulation_ = std::make_unique<SimulationThread>(
        FixedStepClockSettings{.stepSeconds = 1.0 / kSimulationStepsPerSecond},
        [this](const SimulationStep& step) { UpdateSimulation(step); });
}

void Application::UpdateSimulation(const SimulationStep& step) {
    animationPhase_ += step.stepSeconds * kAnimationRadiansPerSecond;
    const auto yaw = static_cast<float>(kAnimationYawAmplitudeDegrees *
                                        std::sin(animationPhase_));
    yawSnapshots_.Publish(step.EndSeconds(), yaw);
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

void Application::RenderScene() {
    renderQueue.Clear();
    const double now = glfwGetTime();
    fountain_->Update(
        static_cast<float>(std::min(now - lastParticleTime_, 0.1)));
    lastParticleTime_ = now;
    renderQueue.SubmitParticles(*fountain_);
    scene.SetAnimatedYaw(SampleAnimatedYaw());
    scene.Submit(renderQueue);
    const SceneView sceneView = scene.CreateView(pGameCamera, renderQueue);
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
void Application::PreInitScene(GLFWwindow& window) {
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
        return;
    }
    textRenderer =
        std::make_unique<TextRenderer>(gsl_lite::not_null{textShader});
    if (!textRenderer->RegisterFont(*interfaceFont)) {
        return;
    }
    fLine1 = std::make_unique<FontLine2d>();
    fLine1->SetFont(interfaceFont);

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    fLine1->SetText("Loading...");
    fLine1->SetPosition(-1.0F, -0.1F);
    fLine1->SetFontSize(72.0F);
    textRenderer->Render(*fLine1, pGameCamera);
    glfwSwapBuffers(&window);
    initialized = false;
}

void Application::InitRender(GLFWwindow& window, std::string message) {
    if (!initialized) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        CalcFPS();
        fLine1->SetText(ConvertToString(fps));
        fLine1->SetPosition(-1.0F, 0.9F);
        fLine1->SetFontSize(24.0F);
        textRenderer->Render(*fLine1, pGameCamera);

        fLine1->SetText(std::move(message));
        fLine1->SetPosition(-1.0F, -0.1F);
        fLine1->SetFontSize(36.0F);
        textRenderer->Render(*fLine1, pGameCamera);

        glfwSwapBuffers(&window);
        glfwPollEvents();
    }
}

namespace {
// Loads a demo texture, or returns nullptr (the material keeps its
// default) when the file is missing.
std::shared_ptr<Texture2D> LoadDemoTexture(const std::string& path,
                                           ColorSpace colorSpace) {
    auto texture = std::make_shared<Texture2D>();
    if (!texture->Load(path, colorSpace)) {
        return nullptr;
    }
    return texture;
}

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
// A material from one of Poly Haven's CC0 texture sets in textures/:
// <name>_diff_<res>.jpg (base color), <name>_nor_gl_<res>.jpg (OpenGL
// normals) and <name>_arm_<res>.jpg, whose occlusion .r, roughness .g and
// metal .b already are glTF's layout. The factors stay at 1 so the maps
// decide; `repeat` tiles the set over the mesh's UVs.
std::shared_ptr<Material> MakeTexturedMaterial(
    const std::shared_ptr<Shader>& shader, const std::string& name,
    const std::string& resolution, float repeat) {
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    const std::string prefix = "textures/" + name + "_";
    const std::string suffix = "_" + resolution + ".jpg";
    if (auto diffuse =
            LoadDemoTexture(prefix + "diff" + suffix, ColorSpace::Srgb)) {
        material->SetBaseColorTexture(diffuse);
    }
    if (auto normals =
            LoadDemoTexture(prefix + "nor_gl" + suffix, ColorSpace::Linear)) {
        material->SetNormalTexture(normals);
    }
    if (auto arm =
            LoadDemoTexture(prefix + "arm" + suffix, ColorSpace::Linear)) {
        material->SetMetallicRoughnessTexture(arm);
        material->SetOcclusionTexture(arm);
    }
    material->SetMetallic(1.0F);
    material->SetRoughness(1.0F);
    material->SetVector("uvScale", {repeat, repeat, 1.0F, 1.0F});
    return material;
}
}  // namespace

int Application::InitScene(GLFWwindow& window) {
    initialized = false;
    glfwMakeContextCurrent(&window);

    {
        meshShader = CreateShader(
            {{"shaders/vertexShader.vsh", ShaderType::Vertex},
             {"shaders/fragmentShader.fsh", ShaderType::Fragment}});
    }
    forwardPipeline =
        std::make_unique<ForwardPipeline>(gsl_lite::not_null{meshShader});

    debugShader = CreateShader({{"shaders/lightVS.vsh", ShaderType::Vertex},
                                {"shaders/lightFS.fsh", ShaderType::Fragment}});
    debugRenderer =
        std::make_unique<DebugRenderer>(gsl_lite::not_null{debugShader});

    // main material
    {
        InitRender(window, "Main material loading...");
        mainMaterial =
            std::make_shared<Material>(gsl_lite::not_null{meshShader});
        // The transparent teapot: a smooth, pale blue dielectric.
        mainMaterial->SetBaseColor({0.7F, 0.85F, 1.0F, 1.0F});
        mainMaterial->SetRoughness(0.1F);
    }

    const MeshHandle transparentTeapot = scene.AddMesh(
        Mesh(gsl_lite::not_null{mainMaterial}, "models/teapot.obj"));
    const MeshHandle sphere = scene.AddMesh(
        Mesh(gsl_lite::not_null{mainMaterial}, "models/normal_geosphere.obj"));
    const MeshHandle plane = scene.AddMesh(
        Mesh(gsl_lite::not_null{mainMaterial}, "models/normal_plane.obj"));
    const MeshHandle cube = scene.AddMesh(
        Mesh(gsl_lite::not_null{mainMaterial}, "models/cube2x2x2.obj"));

    // StencilPass material shader
    {
        InitRender(window, "StencilPass shader loading...");
        // load shader
        {
            DSStencilPassShader = CreateShader(
                {{"shaders/DSStencilPass.vsh", ShaderType::Vertex}});
        }
        // load material
        {
            DSStencilPassMaterial = std::make_shared<Material>(
                gsl_lite::not_null{DSStencilPassShader});
        }
    }

    // GBuffer shader and buffer, material
    {
        InitRender(window, "Gbuffer shader loading...");
        gBuffer1 = std::make_shared<GBuffer>(width, height);
        // load shader
        {
            DSGeometryPassShader = CreateShader(
                {{"shaders/DSGeometryPass.vsh", ShaderType::Vertex},
                 {"shaders/DSGeometryPass.fsh", ShaderType::Fragment}});
        }
    }

    // light shaders
    {
        InitRender(window, "Light shader loading...");
        // point light shader
        {  // load shader
            {
                DSPointLightShader = CreateShader(
                    {{"shaders/DSPointLight.vsh", ShaderType::Vertex},
                     {"shaders/DSPointLight.fsh", ShaderType::Fragment}});
            }
            // load material
            {
                DSPointLightMaterial = std::make_shared<Material>(
                    gsl_lite::not_null{DSPointLightShader});
            }
        }

        // directional light shader
        {  // load shader
            {
                DSDirectionalLightShader = CreateShader(
                    {{"shaders/DSDirectionalLight.vsh", ShaderType::Vertex},
                     {"shaders/DSDirectionalLight.fsh", ShaderType::Fragment}});
            }
            // load material
            {
                DSDirectionalLightMaterial = std::make_shared<Material>(
                    gsl_lite::not_null{DSDirectionalLightShader});
            }
        }

        // spotlight shader
        {
            // load shader
            {
                DSSpotLightShader = CreateShader(
                    {{"shaders/DSSpotLight.vsh", ShaderType::Vertex},
                     {"shaders/DSSpotLight.fsh", ShaderType::Fragment}});
            }
            // load material
            {
                DSSpotLightMaterial = std::make_shared<Material>(
                    gsl_lite::not_null{DSSpotLightShader});
            }
        }
    }

    // The demo's sky is the procedural sky set up below, in photometric
    // units: the LDR cubemap skybox is retired, and it would have drawn
    // over the atmosphere sky anyway.
    // setup lights and unit vectors
    {
        InitRender(window, "Init lights...");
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
        InitRender(window, "Final steps...");
        scene.AddBillboard(Billboard("textures/monster_hellknight.png"),
                           glm::vec3(0.0F));

        // The ground is Poly Haven's forest ground, tiled ten times: one tile
        // covers 3 m of the 30 m plane.
        const auto groundMaterial =
            MakeTexturedMaterial(meshShader, "forrest_ground_01", "2k", 10.0F);
        scene.AddMeshInstance(
            plane,
            Transform{.position = glm::vec3(0.0F, -3.0F, 0.0F),
                      .rotationDegrees = glm::vec3(0.0F),
                      .scale = glm::vec3(30.0F)},
            groundMaterial);
        // The spheres mix scanned materials (Poly Haven, CC0) with two plain
        // metals as references: polished gold and brushed copper (base
        // colors are linear glTF values).
        const auto white =
            LoadDemoTexture("textures/white.png", ColorSpace::Srgb);
        const auto flat =
            LoadDemoTexture("textures/normal_up.jpg", ColorSpace::Linear);
        const std::array sphereMaterials{
            MakeTexturedMaterial(meshShader, "metal_plate", "1k", 1.0F),
            MakeTexturedMaterial(meshShader, "rusty_metal_02", "1k", 1.0F),
            MakeTexturedMaterial(meshShader, "wood_table_001", "1k", 1.0F),
            MakeTexturedMaterial(meshShader, "red_brick_03", "1k", 2.0F),
            MakeTexturedMaterial(meshShader, "marble_01", "1k", 1.0F),
            MakeTexturedMaterial(meshShader, "leather_red_02", "1k", 2.0F),
            MakePlainMaterial(meshShader, white, flat,
                              {1.0F, 0.766F, 0.336F, 1.0F}, 1.0F,
                              0.2F),  // polished gold
            MakePlainMaterial(meshShader, white, flat,
                              {0.955F, 0.638F, 0.538F, 1.0F}, 1.0F,
                              0.55F),  // brushed copper
        };
        // Every seventh sphere glows cyan in a checker pattern, for the
        // emissive buffer to show: its color is luminance in nits, bright
        // LEDs that still read against the daylight exposure.
        auto glowMaterial =
            std::make_shared<Material>(gsl_lite::not_null{meshShader});
        auto glowTexture = std::make_shared<Texture2D>();
        if (glowTexture->Load("textures/checker.tga", ColorSpace::Srgb)) {
            glowMaterial->SetEmissiveTexture(glowTexture);
        }
        // A plain checker: the flat normal map keeps the default one's
        // embossed letters off it.
        glowMaterial->SetNormalTexture(flat);
        glowMaterial->SetEmissiveColor({2000.0F, 8000.0F, 10000.0F});
        constexpr auto kSphereMaterialCount =
            static_cast<int>(std::tuple_size_v<decltype(sphereMaterials)>);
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
        // The screen-space reflections showcase: a polished steel platform
        // past the sphere grid, under three coloured emissive lightboxes
        // whose mirrors in the floor are the demo's proof of the pass
        // (decision 9 of docs/screen-space-reflections-plan.md). The
        // platform's roughness sits at the reflections' full-weight end of
        // the band, and the panels stay low: the demo camera watches from
        // between the ground and the sphere canopy, where only low panels
        // mirror back onto the near platform.
        const auto platform =
            MakePlainMaterial(meshShader, white, flat,
                              {0.32F, 0.34F, 0.38F, 1.0F}, 1.0F, 0.15F);
        scene.AddMeshInstance(
            cube,
            Transform{.position = glm::vec3(0.0F, -3.2F, -10.5F),
                      .scale = glm::vec3(5.0F, 0.25F, 4.0F)},
            platform);
        // The panels outshine the sky the platform mirrors from the demo's
        // viewpoint, so the reflections stay legible against it: nits above
        // the glow spheres' register, three colours so the reflection is not
        // one smear.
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
        // fLine1->SetAspectRatio(width,height);
    }
    fountain_ = std::make_unique<ParticleSystem>(
        gsl_lite::not_null{CreateShader(
            {{"shaders/particle_update.vsh", ShaderType::Vertex}})},
        gsl_lite::not_null{
            CreateShader({{"shaders/particle.vsh", ShaderType::Vertex},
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
    postProcess = std::make_shared<PostProcess>(PostProcessResources{
        .toneMapShader = gsl_lite::not_null{CreateShader(
            {{"shaders/tonemap.vsh", ShaderType::Vertex},
             {"shaders/tonemap.fsh", ShaderType::Fragment}})},
        .bloomDownsampleShader = gsl_lite::not_null{CreateShader(
            {{"shaders/fullscreen.vsh", ShaderType::Vertex},
             {"shaders/bloom_downsample.fsh", ShaderType::Fragment}})},
        .bloomUpsampleShader = gsl_lite::not_null{CreateShader(
            {{"shaders/fullscreen.vsh", ShaderType::Vertex},
             {"shaders/bloom_upsample.fsh", ShaderType::Fragment}})},
        .skyShader = gsl_lite::not_null{CreateShader(
            {{"shaders/sky.vsh", ShaderType::Vertex},
             {"shaders/sky.fsh", ShaderType::Fragment}})},
    });
    // A 100,000 lux sun, pre-exposed by the camera, still overflows a plain
    // clamp, so the demo tone maps with ACES.
    postProcess->SetToneMapping(ToneMapping{.op = ToneMapOperator::Aces});
    // The procedural sky is the scene's sky: an atmosphere model lit by a
    // 100,000 lux sun at the demo's default height, with a full moon of
    // 0.2 lux opposite it.
    {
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
    }
    deferredPipeline =
        std::make_unique<DeferredPipeline>(DeferredPipelineResources{
            .gBuffer = gsl_lite::not_null{gBuffer1},
            .geometryShader = gsl_lite::not_null{DSGeometryPassShader},
            .stencilShader = gsl_lite::not_null{DSStencilPassShader},
            .pointLightShader = gsl_lite::not_null{DSPointLightShader},
            .spotLightShader = gsl_lite::not_null{DSSpotLightShader},
            .directionalLightShader =
                gsl_lite::not_null{DSDirectionalLightShader},
            .postProcess = gsl_lite::not_null{postProcess},
            .stencilMaterial = gsl_lite::not_null{DSStencilPassMaterial},
            .pointLightMaterial = gsl_lite::not_null{DSPointLightMaterial},
            .spotLightMaterial = gsl_lite::not_null{DSSpotLightMaterial},
            .directionalLightMaterial =
                gsl_lite::not_null{DSDirectionalLightMaterial},
            // The shadow debug view shows a shadow map's depth as grayscale.
            .shadowDebugShader = CreateShader(
                {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                 {"shaders/shadowDebug.fsh", ShaderType::Fragment}}),
            // The screen-space reflections' march and fold, both over the
            // shared fullscreen pass.
            .ssrMarchShader = CreateShader(
                {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                 {"shaders/DSScreenSpaceReflections.fsh",
                  ShaderType::Fragment}}),
            .ssrFoldShader = CreateShader(
                {{"shaders/fullscreen.vsh", ShaderType::Vertex},
                 {"shaders/DSAddToLight.fsh", ShaderType::Fragment}})});
    // The demo opts into the reflections for its glossy-floor showcase
    // (decision 9 of the plan); the defaults' roughness band gives the
    // platform's polish full reflection weight. The march budget is the
    // showcase's: a screen-constant step is millimetre-small across the
    // dozen metres to the panels, so the step and the step count are raised
    // until the march can actually reach them.
    deferredPipeline->SetScreenSpaceReflections(
        ScreenSpaceReflectionSettings{.enabled = true,
                                      .maxSteps = 128,
                                      .stepScale = 6.0F});
    glFlush();
    initialized = true;
    return 0;
}

void Application::DrawDebugUi() {
    constexpr ImVec2 kPosition{16.0F, 150.0F};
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

    if (simulation_ != nullptr) {
        DrawAnimationControls();
    }
    ImGui::End();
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
        PreInitScene(window);
        if (InitScene(window) != 0) {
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
                pGameCamera = Camera{
                    pGameCamera.GetWidth(), pGameCamera.GetHeight(),
                    pGameCamera.GetFov(), pGameCamera.GetZNear(),
                    pGameCamera.GetZFar(), initialCameraPos_,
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
    bool hasCameraPose = false;
    glm::vec3 cameraPosePos{0.0F};
    float cameraPoseYaw = 0.0F;
    float cameraPosePitch = 0.0F;
    bool hasAutoCapture = false;
    std::string autoCapturePath;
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
        result = app.Run(*window);
    }  // Destroy GL resources while the window's context still exists.
    glfwDestroyWindow(window);
    glfwTerminate();
    spdlog::shutdown();
    return result;
}
