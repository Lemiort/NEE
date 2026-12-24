#ifndef MESH_INSTANCE_RENDERER_HPP_INCLUDED
#define MESH_INSTANCE_RENDERER_HPP_INCLUDED

#include <memory>
#include <span>
#include <vector>

#include "BakedClips.hpp"
#include "Bounds.hpp"
#include "Mesh.hpp"
#include "MeshBatch.hpp"
#include "RenderQueue.hpp"
#include "RenderStatistics.hpp"

class InstanceGroup;

// What a pass needs to choose each object's level: where the camera is, and
// the allowed on-screen error per world unit, lodPixelError / pixelsPerUnit,
// where pixelsPerUnit is 0.5 * viewportHeight * projection[1][1], the pixels
// a world unit covers at one unit of distance.
struct LodSettings {
    [[nodiscard]] static LodSettings FromCamera(const Camera& camera,
                                                float lodPixelError) {
        const float pixelsPerUnit =
            0.5F * camera.GetHeight() * camera.GetProjectionMatrix()[1][1];
        return {.cameraPosition = camera.GetPos(),
                .errorPerUnit = lodPixelError / pixelsPerUnit};
    }

    glm::vec3 cameraPosition;
    float errorPerUnit{};
    // Levels simpler than the chosen one, never past the simplest; shadow
    // maps that see an object smaller than the camera set it to 1.
    std::size_t simplerBy{};
};

// Owns streaming GPU storage; scene commands and meshes remain borrowed for a
// frame.
class MeshInstanceRenderer {
public:
    MeshInstanceRenderer() = default;
    ~MeshInstanceRenderer();
    MeshInstanceRenderer(const MeshInstanceRenderer&) = delete;
    MeshInstanceRenderer& operator=(const MeshInstanceRenderer&) = delete;

    // Draws the commands whose mesh bounds lie inside `frustum` and returns
    // what it drew and skipped. A pass shader overrides shader selection
    // while each command retains its surface material and textures.
    RenderStatistics Render(std::span<const MeshRenderCommand> commands,
                            const MeshShaderBindings& bindings,
                            const Frustum& frustum,
                            const LodSettings& lodSettings,
                            Shader* passShader = nullptr);
    // Draws the batches inside `frustum` and returns what it drew and
    // skipped.
    static RenderStatistics RenderBatches(
        std::span<const std::reference_wrapper<const MeshBatch>> batches,
        const MeshShaderBindings& bindings, const Frustum& frustum,
        const LodSettings& lodSettings, Shader* passShader = nullptr);
    // Draws the instance groups for one view: culls each group that has a
    // part to draw here, then draws those parts with `passShader` in use,
    // each retaining its material and textures. A part draws when
    // `everyPart`, or when its material's geometry-pass shader is
    // `partShader` — null, the pass's own shader, included — the rule the
    // deferred geometry pass applies to meshes and batches. The counts
    // stay on the GPU: only the draw calls are reported.
    RenderStatistics RenderGroups(std::span<const InstanceGroupCommand> groups,
                                  const MeshShaderBindings& bindings,
                                  const Frustum& frustum,
                                  const LodSettings& lodSettings,
                                  Shader* passShader,
                                  Shader* partShader = nullptr,
                                  bool everyPart = false);

private:
    struct InstanceData {
        glm::mat4 world;
        glm::mat4 normal;
    };
    // A visible command and the level it draws at.
    struct VisibleCommand {
        std::reference_wrapper<const MeshRenderCommand> command;
        std::size_t lod;
    };
    // Uploads poses_ and binds it, with the clips' joint matrices, for the
    // instances of one baked group.
    void BindPoses(const BakedClips& clips);
    // Culls one group for one view and copies the levels' counts into its
    // indirect commands.
    void CullGroup(const InstanceGroup& group, const Frustum& frustum,
                   const LodSettings& lodSettings) const;
    // Draws the group's parts this pass draws, adding their draw calls to
    // `counts`.
    void DrawGroup(const InstanceGroup& group, float seconds,
                   const MeshShaderBindings& bindings, Shader* passShader,
                   Shader* partShader, bool everyPart,
                   RenderStatistics& counts) const;
    GLuint buffer_{};
    // Holds the poses of the instances, in the same order.
    GLuint poseBuffer_{};
    std::unique_ptr<Shader> cullShader_;
    std::vector<VisibleCommand> visible_;
    std::vector<InstanceData> instances_;
    std::vector<InstancePose> poses_;
};

#endif
