#ifndef CAMERA_H_INCLUDED
#define CAMERA_H_INCLUDED

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/vector_int2.hpp>

#include "PhotometricUnits.hpp"

class Camera {
public:
    Camera(int WindowWidth, int WindowHeight, float fov, float znear,
           float zfar);

    Camera(int WindowWidth, int WindowHeight, float fov, float znear,
           float zfar, const glm::vec3& Pos, const glm::vec3& Target,
           const glm::vec3& Up);

    bool OnKeyboard(int key);

    // Turns by the cursor's movement since the last call, at the look
    // sensitivity in degrees per pixel.
    void OnMouse(int x, int y);
    // Moves the reference point for mouse look without turning, for example
    // while the cursor is over UI, so mouse look does not jump afterwards.
    void SetMouseReference(int x, int y);

    void OnRender();

    // Flies the camera for `seconds` at the move speed. `input` is the
    // wanted direction in view space: x right, y world up, z forward, each
    // in [-1, 1]; diagonals are no faster than straight lines.
    void Move(const glm::vec3& input, float seconds);

    [[nodiscard]] float GetLookSensitivity() const noexcept {
        return lookSensitivity_;
    }
    void SetLookSensitivity(float degreesPerPixel) noexcept {
        lookSensitivity_ = degreesPerPixel;
    }
    // Metres per second.
    [[nodiscard]] float GetMoveSpeed() const noexcept { return moveSpeed_; }
    void SetMoveSpeed(float metresPerSecond) noexcept {
        moveSpeed_ = metresPerSecond;
    }

    [[nodiscard]] const glm::vec3& GetPos() const;

    [[nodiscard]] const glm::vec3& GetTarget() const;

    [[nodiscard]] const glm::vec3& GetUp() const;

    [[nodiscard]] glm::mat4 GetViewMatrix() const;
    [[nodiscard]] glm::mat4 GetProjectionMatrix() const;
    [[nodiscard]] glm::mat4 GetViewProjectionMatrix() const;

    [[nodiscard]] float GetFov() const;

    void SetFOV(float fov);

    [[nodiscard]] float GetZNear() const;

    [[nodiscard]] float GetZFar() const;

    void SetZNear(float znear);

    void SetZFar(float zfar);

    // The scene brightness the camera exposes, quoted as EV100. The light,
    // emissive and sky shaders pre-expose their HDR output by 2^(-EV100) so
    // sunlit values stay inside the half-float light target; 0 leaves them
    // as they are.
    [[nodiscard]] Exposure GetExposure() const noexcept { return exposure_; }
    void SetExposure(Exposure exposure) noexcept { exposure_ = exposure; }

    void OnViewportResize(int width, int height);

    [[nodiscard]] int GetWidth() const;

    [[nodiscard]] int GetHeight() const;

private:
    float FOV;
    float zNear;
    float zFar;
    Exposure exposure_{};
    float lookSensitivity_ = 0.15F;
    float moveSpeed_ = 4.0F;

    void ResetInteractionState();
    void Update();

    glm::vec3 m_pos;
    glm::vec3 m_target;
    glm::vec3 m_up;

    int m_windowWidth;
    int m_windowHeight;

    float m_AngleH{};
    float m_AngleV{};

    bool m_OnUpperEdge{};
    bool m_OnLowerEdge{};
    bool m_OnLeftEdge{};
    bool m_OnRightEdge{};

    glm::ivec2 m_mousePos;
};

#endif  // CAMERA_H_INCLUDED
