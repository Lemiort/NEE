#ifndef MAIN_H_INCLUDED
#define MAIN_H_INCLUDED
#include <glad/gl.h>
// gl goes first
#include <GLFW/glfw3.h>

#include <memory>
#include <string>

#include "Billboard.hpp"
#include "DebugRenderer.hpp"
#include "DeferredPipeline.hpp"
#include "ForwardPipeline.hpp"
#include "GBuffer.hpp"
#include "ImGuiOverlay.hpp"
#include "Light.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "ParticleSystem.hpp"
#include "PerlinNoise.hpp"
#include "PostProcess.hpp"
#include "RenderMode.hpp"
#include "RenderQueue.hpp"
#include "Scene.hpp"
#include "SimulationThread.hpp"
#include "SnapshotBuffer.hpp"
#include "Text2D.hpp"
#include "TextRenderer.hpp"

constexpr int WINDOW_WIDTH = 1366;
constexpr int WINDOW_HEIGHT = 768;

class Application {
public:
    Application() = default;
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int Run(GLFWwindow& window);
    static void ErrorCallback(int error, const char* description);

    // Command-line capture tooling. SetInitialCameraPose flies the camera to
    // `position`, looking along `yawDegrees`/`pitchDegrees` (yaw 0 faces -Z,
    // positive yaw turns toward +X, pitch positive looks up) instead of the
    // demo's default pose. EnableAutoCapture saves a screenshot to `path` a
    // few frames after the scene is up, then exits.
    void SetInitialCameraPose(const glm::vec3& position, float yawDegrees,
                              float pitchDegrees);
    void EnableAutoCapture(const std::string& path);

private:
    struct Mouse {
        bool rightButtonPressed = false;
        bool leftButtonPressed = false;
        double posX = 0.0;
        double posY = 0.0;
        double dx = 0.0;
        double dy = 0.0;

        void Update(double x, double y) {
            dx = x - posX;
            dy = y - posY;
            posX = x;
            posY = y;
        }
    };

    static void KeyCallback(GLFWwindow* window, int key, int scancode,
                            int action, int mods);
    static void MousePosCallBack(GLFWwindow* window, double x, double y);
    static void MouseButtonCallback(GLFWwindow* window, int button, int action,
                                    int mods);
    static void FrameBufferSizeCallback(GLFWwindow* window, int w, int h);

    void OnKey(GLFWwindow& window, int key, int action);
    void OnMousePos(double x, double y);
    void OnMouseButton(GLFWwindow& window, int button, int action);
    // Flies the camera with WASD (Q/E down/up, Shift faster) while mouse
    // look is on.
    void UpdateCameraMovement(GLFWwindow& window);
    void DrawCameraControls();
    void OnFrameBufferSize(int w, int h);
    void CalcFPS();
    void PreInitScene(GLFWwindow& window);
    void InitRender(GLFWwindow& window, std::string message);
    int InitScene(GLFWwindow& window);
    void StartSimulation();
    // Runs on the simulation thread.
    void UpdateSimulation(const SimulationStep& step);
    [[nodiscard]] float SampleAnimatedYaw() const;
    void RenderScene();
    void InterfacePass();
    void DrawDebugUi();
    void DrawAnimationControls();
    void DrawToneMappingControls();
    void DrawSkyControls();
    void DrawRenderStatistics();

    int width = WINDOW_WIDTH;
    int height = WINDOW_HEIGHT;
    Mouse mouse;
    // Mouse look and camera movement are on only while the right mouse
    // button is held, started outside the UI.
    bool mouseLook_ = false;
    double lastCameraMoveTime_ = 0.0;
    Camera pGameCamera{WINDOW_WIDTH, WINDOW_HEIGHT, 30.0F, 0.1F, 1000.0F};
    // Owned by the simulation thread while it runs.
    double animationPhase_ = 0.0;
    // Yaw published after every simulation step; frames interpolate the
    // latest two.
    SnapshotBuffer<float> yawSnapshots_;
    float fps = 0.0F;
    int frameCount = 0;
    double lastTime = 0.0;
    // A fountain of sparks showing the GPU particle system.
    std::unique_ptr<ParticleSystem> fountain_;
    double lastParticleTime_ = 0.0;
    RenderMode renderMode = RenderMode::DeferredShading;
    bool initialized = false;

    std::shared_ptr<Shader> meshShader, textShader, debugShader;
    std::shared_ptr<Shader> DSGeometryPassShader, DSPointLightShader;
    std::shared_ptr<Shader> DSDirectionalLightShader, DSSpotLightShader,
        DSStencilPassShader;
    std::shared_ptr<Material> mainMaterial;
    std::shared_ptr<Material> DSPointLightMaterial;
    std::shared_ptr<Material> DSDirectionalLightMaterial, DSSpotLightMaterial,
        DSStencilPassMaterial;
    std::shared_ptr<GBuffer> gBuffer1;
    std::unique_ptr<DeferredPipeline> deferredPipeline;
    std::shared_ptr<PostProcess> postProcess;
    std::unique_ptr<DebugRenderer> debugRenderer;
    std::unique_ptr<ForwardPipeline> forwardPipeline;
    std::shared_ptr<Font2d> interfaceFont;
    std::unique_ptr<TextRenderer> textRenderer;
    std::unique_ptr<FontLine2d> fLine1;
    Scene scene;
    RenderQueue renderQueue;
    // Declared last: it is destroyed, and its worker joined, before the state
    // its step function uses.
    std::unique_ptr<SimulationThread> simulation_;
    std::unique_ptr<ImGuiOverlay> overlay_;
    float timeScale_ = 1.0F;
    float skySunDegrees_ = 20.0F;
    // Command-line capture tooling state; see SetInitialCameraPose and
    // EnableAutoCapture.
    bool hasInitialCameraPose_ = false;
    glm::vec3 initialCameraPos_;
    float initialCameraYaw_ = 0.0F;
    float initialCameraPitch_ = 0.0F;
    bool autoCapture_ = false;
    std::string autoCapturePath_;
    int autoCaptureFrameCount_ = 0;
};

#endif  // MAIN_H_INCLUDED
