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
class VertexArray;

// How many pixels wide a dot is, per pixel of the instance's height; the
// culling shader and the dots' vertex shader draw them with it. Tuned so a
// crowd of dots covers about as much as the simplest mesh it replaces.
inline constexpr float kDotWidthFactor = 0.18F;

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
                .errorPerUnit = lodPixelError / pixelsPerUnit,
                .pixelsPerUnit = pixelsPerUnit};
    }

    glm::vec3 cameraPosition;
    float errorPerUnit{};
    // Levels simpler than the chosen one, never past the simplest; shadow
    // maps that see an object smaller than the camera set it to 1.
    std::size_t simplerBy{};
    // The pixels a world unit covers at one unit of distance, as above; the
    // dot threshold and width are worked out from it.
    float pixelsPerUnit{};
};

// What a view does with the instances too small to draw as a mesh — those
// whose bounding sphere covers less than four pixels. The deferred geometry
// pass draws them as dots (Dots); the shadow pass culls them to the same
// list but never draws it, so dots cast no shadows (NoShadows); the forward
// pipeline has no dots and draws them as the simplest mesh instead
// (SimplestMesh).
enum class DotMode { Dots, NoShadows, SimplestMesh };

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
    // stay on the GPU: only the draw calls are reported. `dotMode` says
    // what the view does with the instances too small for a mesh; `Dots`
    // draws them with the view-projection `viewProjection`, which the
    // other modes ignore.
    RenderStatistics RenderGroups(std::span<const InstanceGroupCommand> groups,
                                  const MeshShaderBindings& bindings,
                                  const Frustum& frustum,
                                  const LodSettings& lodSettings,
                                  Shader* passShader,
                                  Shader* partShader = nullptr,
                                  bool everyPart = false,
                                  DotMode dotMode = DotMode::SimplestMesh,
                                  const glm::mat4* viewProjection = nullptr);

private:
    struct InstanceData {
        glm::mat4 world;
        glm::mat4 normal;
    };
    // A visible command and the level it draws at.
    struct VisibleCommand {
        const MeshRenderCommand* command;
        std::size_t lod;
    };
    // Uploads poses_ and binds it, with the clips' joint matrices, for the
    // instances of one baked group.
    void BindPoses(const BakedClips& clips);
    // Culls one group for one view and copies the levels' counts into its
    // indirect commands. `dots` sends the instances too small for a mesh to
    // the dots' list; false draws them as the simplest mesh instead.
    void CullGroup(const InstanceGroup& group, const Frustum& frustum,
                   const LodSettings& lodSettings, bool dots) const;
    // Draws the group's parts this pass draws, adding their draw calls to
    // `counts`; `Dots` also draws the instances too small for a mesh, with
    // `viewProjection`.
    void DrawGroup(const InstanceGroup& group, float seconds,
                   const MeshShaderBindings& bindings, Shader* passShader,
                   Shader* partShader, bool everyPart,
                   const LodSettings& lodSettings, DotMode dotMode,
                   const glm::mat4* viewProjection,
                   RenderStatistics& counts) const;
    GLuint buffer_{};
    // Holds the poses of the instances, in the same order.
    GLuint poseBuffer_{};
    std::unique_ptr<Shader> cullShader_;
    // Draws the dots; its vertex array holds no attributes, the instances
    // coming from the group's buffers.
    std::unique_ptr<Shader> dotsShader_;
    std::unique_ptr<VertexArray> dotsVertexArray_;
    std::vector<VisibleCommand> visible_;
    std::vector<InstanceData> instances_;
    std::vector<InstancePose> poses_;
};

#endif
