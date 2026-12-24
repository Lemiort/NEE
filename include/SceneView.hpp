#ifndef SCENE_VIEW_HPP_INCLUDED
#define SCENE_VIEW_HPP_INCLUDED

#include <span>

class Camera;
class DirectionalLight;
class PointLight;
class RenderQueue;
class SkyBox;
class SpotLight;

// Non-owning description of one frame. Every rendering pipeline consumes the
// same scene shape and keeps its implementation-specific resources internally.
struct SceneView {
    const Camera& camera;
    std::span<const DirectionalLight> directionalLights;
    std::span<const PointLight> pointLights;
    std::span<const SpotLight> spotLights;
    const SkyBox* skybox{};
    const RenderQueue& queue;
    // How far a level may stray on screen, in pixels: 0 keeps the full mesh,
    // larger values trade quality for speed.
    float lodPixelError{1.0F};
};

#endif  // SCENE_VIEW_HPP_INCLUDED
