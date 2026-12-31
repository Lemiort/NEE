#ifndef MESH_INSTANCE_RENDERER_HPP_INCLUDED
#define MESH_INSTANCE_RENDERER_HPP_INCLUDED

#include <functional>
#include <memory>
#include <span>
#include <variant>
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
// crowd of dots looks as dense and bright as the simplest mesh it replaces;
// it fits people, not boxy shapes, which cover more of their height.
inline constexpr float kDotWidthFactor = 0.24F;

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

// What a view does with the instances too small to draw as a mesh, those less
// than four pixels high: draws the simplest mesh anyway, leaves them out, or
// draws each as a dot.
struct DrawSimplestMesh {};
struct DrawNothing {};
struct DrawDots {
    glm::mat4 viewProjection;
    float exposureScale;  // of the light they give off
};
using SmallInstances = std::variant<DrawSimplestMesh, DrawNothing, DrawDots>;

// The shader a pass draws a group's part with, and its bindings.
struct GroupShader {
    std::reference_wrapper<Shader> shader;
    MeshShaderBindings bindings;
};
// Picks it by the part's material.
using GroupShaderOf = std::function<GroupShader(const Material&)>;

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
    // Draws the instance groups for one view: culls each group once, then
    // draws its parts. Parts whose shader does not read the instances are left
    // out. The counts stay on the GPU: only the draw calls are reported.
    RenderStatistics RenderGroups(std::span<const InstanceGroupCommand> groups,
                                  const Frustum& frustum,
                                  const LodSettings& lodSettings,
                                  const GroupShaderOf& shaderOf,
                                  const SmallInstances& small = {});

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
    // Culls the groups, each named once, for one view and copies the levels'
    // counts into their indirect commands. `dots` sends the instances too
    // small for a mesh to the dots' list; false draws them as the simplest
    // mesh instead.
    void CullGroups(
        std::span<const std::reference_wrapper<const InstanceGroup>> groups,
        const Frustum& frustum, const LodSettings& lodSettings,
        bool dots) const;
    // The clips, by their buffer, and the time a shader, by its program, was
    // last given in a pass.
    struct GivenPose {
        GLuint program{};
        GLuint clips{};
        float seconds{};
    };
    // Sets the clips and the time on `shader` unless the pass's last group to
    // draw with it left the same ones there.
    void GivePose(const Shader& shader, const BakedClips& clips, float seconds);
    // Draws the group's parts, adding their draw calls to `counts`, and the
    // dots when `small` asks for them.
    void DrawGroup(const InstanceGroup& group, float seconds,
                   const GroupShaderOf& shaderOf,
                   const LodSettings& lodSettings, const SmallInstances& small,
                   RenderStatistics& counts);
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
    // RenderGroups fills these anew for each view; kept for their memory. The
    // first two borrow from the queue and mean nothing between calls.
    std::vector<std::reference_wrapper<const InstanceGroupCommand>> drawn_;
    std::vector<std::reference_wrapper<const InstanceGroup>> culled_;
    std::vector<GivenPose> givenPoses_;
};

#endif
