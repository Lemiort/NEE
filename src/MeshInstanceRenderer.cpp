#include "MeshInstanceRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>

#include "BakedClips.hpp"
#include "InstanceGroup.hpp"
#include "SkinPalette.hpp"
#include "VertexArray.hpp"

namespace {
// The distance from a point to the nearest point of a box; 0 when the point
// lies inside or the box is empty.
float DistanceTo(const Bounds& bounds, const glm::vec3& point) {
    if (bounds.IsEmpty()) return 0.0F;
    glm::vec3 closest;
    for (int axis = 0; axis < 3; ++axis) {
        closest[axis] =
            std::clamp(point[axis], bounds.min[axis], bounds.max[axis]);
    }
    return glm::length(point - closest);
}

// The level an object draws at: the error budget in model units, worked out
// from the screen error the pass allows, then `simplerBy` levels simpler. At
// distance 0, or without a scale to speak of, the full mesh draws.
std::size_t PickLod(const Mesh& mesh, const Bounds& worldBounds, float scale,
                    const LodSettings& settings) {
    const float distance = DistanceTo(worldBounds, settings.cameraPosition);
    if (distance <= 0.0F || scale <= 0.0F) {
        return 0;
    }
    const std::size_t lod =
        mesh.SelectLod(settings.errorPerUnit * distance / scale);
    return std::min(lod + settings.simplerBy, mesh.GetNumLods());
}

float LargestScale(const Transform& transform) {
    return std::max({std::abs(transform.scale.x), std::abs(transform.scale.y),
                     std::abs(transform.scale.z)});
}

// How many pixels wide a dot is, per pixel of the instance's height; a
// starting value, tuned until the edge between meshes and dots cannot be
// seen. The culling shader and the dots' vertex shader share it.
constexpr float kDotWidthFactor = 0.55F;

// The pose a command draws with: a skin palette, the baked clips, or none.
// Commands with different pose sources never share a draw.
const void* PoseSource(const MeshRenderCommand& command) {
    if (command.skin) return static_cast<const void*>(&command.skin->get());
    if (command.baked)
        return static_cast<const void*>(&command.baked->clips.get());
    return nullptr;
}

// The pose of one baked command: the two frames its time falls between and
// how far in. From level 2 on the mesh is small enough that the frames need
// not blend.
InstancePose BakedPoseOf(const MeshRenderCommand& command, std::size_t lod) {
    const BakedClips& clips = command.baked->clips.get();
    InstancePose pose =
        clips.SamplePose(command.baked->clip, command.baked->seconds);
    if (lod >= 2) pose.blend = 0.0F;
    return pose;
}

// Whether the group's `part` draws in this pass: every part when the pass
// has no geometry-pass-shader rule, else the parts whose material's
// geometry-pass shader is `partShader` (null, the pass's own).
bool DrawsPart(const InstanceGroup& group, std::size_t part, Shader* partShader,
               bool everyPart) {
    return everyPart ||
           group.GetPartMaterial(part).GetGeometryPassShader().get() ==
               partShader;
}

// Sets the group's clip data and the frame's time on `shader`, for the
// group pose path in shaders/skinning.glsl.
void SetGroupPoseUniforms(const Shader& shader, const InstanceGroup& group,
                          float seconds) {
    const BakedClips& clips = *group.GetClips();
    const std::size_t clipCount = clips.GetClipCount();
    const std::size_t jointCount = clips.GetJointCount();
    std::vector<GLuint> firstJoint(clipCount);
    std::vector<GLuint> frameCount(clipCount);
    std::vector<GLfloat> duration(clipCount);
    for (std::size_t clip = 0; clip < clipCount; ++clip) {
        const BakedClip& info = clips.GetClips()[clip];
        firstJoint[clip] = static_cast<GLuint>(info.firstFrame * jointCount);
        frameCount[clip] = static_cast<GLuint>(info.frameCount);
        duration[clip] = info.durationSeconds;
    }
    glUniform1ui(shader.GetUniformLocation("groupJointCount"),
                 static_cast<GLuint>(jointCount));
    glUniform1f(shader.GetUniformLocation("groupSeconds"), seconds);
    glUniform1uiv(shader.GetUniformLocation("groupClipFirstJoint[0]"),
                  static_cast<GLsizei>(clipCount), firstJoint.data());
    glUniform1uiv(shader.GetUniformLocation("groupClipFrameCount[0]"),
                  static_cast<GLsizei>(clipCount), frameCount.data());
    glUniform1fv(shader.GetUniformLocation("groupClipDuration[0]"),
                 static_cast<GLsizei>(clipCount), duration.data());
}
}  // namespace

MeshInstanceRenderer::~MeshInstanceRenderer() {
    if (buffer_ != 0) glDeleteBuffers(1, &buffer_);
    if (poseBuffer_ != 0) glDeleteBuffers(1, &poseBuffer_);
}

RenderStatistics MeshInstanceRenderer::Render(
    std::span<const MeshRenderCommand> commands,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    const LodSettings& lodSettings, Shader* passShader) {
    static_assert(sizeof(InstanceData) == 2 * sizeof(glm::mat4));
    RenderStatistics counts;
    visible_.clear();
    for (const MeshRenderCommand& command : commands) {
        if (!frustum.Intersects(command.worldBounds)) {
            ++counts.meshesCulled;
            continue;
        }
        visible_.push_back(
            {&command, PickLod(command.mesh.get(), command.worldBounds,
                               LargestScale(command.transform), lodSettings)});
    }
    counts.meshesDrawn = visible_.size();
    std::ranges::stable_sort(visible_, [](const auto& a, const auto& b) {
        const auto* meshA = &a.command->mesh.get();
        const auto* meshB = &b.command->mesh.get();
        if (meshA != meshB) return std::less<const Mesh*>{}(meshA, meshB);
        const auto* materialA = a.command->material.get();
        const auto* materialB = b.command->material.get();
        if (materialA != materialB)
            return std::less<const Material*>{}(materialA, materialB);
        if (a.command->part != b.command->part)
            return a.command->part < b.command->part;
        return a.lod < b.lod;
    });
    for (std::size_t begin = 0; begin < visible_.size();) {
        std::size_t end = begin + 1;
        const VisibleCommand& first = visible_[begin];
        const MeshRenderCommand& command = *first.command;
        const void* poseSource = PoseSource(command);
        // A skin palette holds one character's matrices, so palette commands
        // draw one by one; commands with the same baked clips share a draw,
        // whatever clips and times they play.
        while (!command.skin && end < visible_.size() &&
               PoseSource(*visible_[end].command) == poseSource &&
               &visible_[end].command->mesh.get() == &command.mesh.get() &&
               visible_[end].command->material == command.material &&
               visible_[end].command->part == command.part &&
               visible_[end].lod == first.lod)
            ++end;
        // A command without a material, as the depth list's have, draws with
        // the pass's shader.
        if (command.material == nullptr) {
            passShader->Use();
        } else if (passShader != nullptr) {
            command.material->UseWithShader(*passShader, 1.0F);
        } else {
            command.material->Use(1.0F);
        }
        if (end - begin == 1 || bindings.instanceWorld < 0 ||
            bindings.instanceRotation < 0 || bindings.instanced < 0) {
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& single = *visible_[index].command;
                const bool baked = single.baked.has_value();
                if (baked) {
                    poses_.clear();
                    poses_.push_back(BakedPoseOf(single, visible_[index].lod));
                    BindPoses(single.baked->clips.get());
                }
                command.mesh.get().DrawGeometry(
                    single.world, single.normal, bindings, 0, 1, single.skin,
                    command.part, visible_[index].lod, baked);
                ++counts.drawCalls;
                counts.trianglesDrawn += command.mesh.get().GetNumFaces(
                    visible_[index].lod, command.part);
            }
        } else {
            instances_.clear();
            poses_.clear();
            const BakedClips* clips =
                command.baked ? &command.baked->clips.get() : nullptr;
            for (std::size_t index = begin; index < end; ++index) {
                const MeshRenderCommand& instance = *visible_[index].command;
                instances_.push_back({instance.world, instance.normal});
                // The poses follow the matrices, in the same order.
                if (clips != nullptr)
                    poses_.push_back(BakedPoseOf(instance, first.lod));
            }
            if (instances_.size() > static_cast<std::size_t>(
                                        std::numeric_limits<GLsizei>::max()) ||
                instances_.size() >
                    static_cast<std::size_t>(
                        std::numeric_limits<GLsizeiptr>::max()) /
                        sizeof(InstanceData))
                throw std::length_error(
                    "Mesh instance batch exceeds GPU limits");
            if (buffer_ == 0) {
                glCreateBuffers(1, &buffer_);
                if (buffer_ == 0)
                    throw std::runtime_error(
                        "Cannot create mesh instance buffer");
            }
            glNamedBufferData(buffer_,
                              static_cast<GLsizeiptr>(instances_.size() *
                                                      sizeof(InstanceData)),
                              instances_.data(), GL_STREAM_DRAW);
            if (clips != nullptr) BindPoses(*clips);
            command.mesh.get().DrawGeometry(
                command.world, command.normal, bindings, buffer_,
                static_cast<GLsizei>(instances_.size()), std::nullopt,
                command.part, first.lod, clips != nullptr);
            ++counts.drawCalls;
            counts.trianglesDrawn +=
                command.mesh.get().GetNumFaces(first.lod, command.part) *
                instances_.size();
        }
        begin = end;
    }
    return counts;
}

void MeshInstanceRenderer::BindPoses(const BakedClips& clips) {
    clips.Bind();
    if (poseBuffer_ == 0) {
        glCreateBuffers(1, &poseBuffer_);
        if (poseBuffer_ == 0)
            throw std::runtime_error("Cannot create mesh pose buffer");
    }
    glNamedBufferData(
        poseBuffer_,
        static_cast<GLsizeiptr>(poses_.size() * sizeof(InstancePose)),
        poses_.data(), GL_STREAM_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kPoseBinding, poseBuffer_);
}

RenderStatistics MeshInstanceRenderer::RenderBatches(
    std::span<const std::reference_wrapper<const MeshBatch>> batches,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    const LodSettings& lodSettings, Shader* passShader) {
    RenderStatistics counts;
    for (const MeshBatch& batch : batches) {
        if (batch.GetCount() == 0) continue;
        if (!frustum.Intersects(batch.GetBounds())) {
            ++counts.batchesCulled;
            continue;
        }
        // One level for the whole batch: the nearest point of its bounds,
        // and the largest scale its instances carry.
        const std::size_t lod = PickLod(batch.GetMesh(), batch.GetBounds(),
                                        batch.GetLargestScale(), lodSettings);
        if (!batch.Draw(bindings, passShader, lod)) continue;
        ++counts.batchesDrawn;
        counts.batchInstancesDrawn += batch.GetCount();
        ++counts.drawCalls;
        counts.trianglesDrawn +=
            batch.GetMesh().GetNumFaces(lod) * batch.GetCount();
    }
    return counts;
}

RenderStatistics MeshInstanceRenderer::RenderGroups(
    std::span<const InstanceGroupCommand> groups,
    const MeshShaderBindings& bindings, const Frustum& frustum,
    const LodSettings& lodSettings, Shader* passShader, Shader* partShader,
    bool everyPart, DotMode dotMode, const glm::mat4* viewProjection) {
    RenderStatistics counts;
    if (groups.empty()) return counts;
    if (cullShader_ == nullptr) {
        cullShader_ = std::make_unique<Shader>();
        cullShader_->AddShader(ReadShaderSource("shaders/cullInstances.csh"),
                               ShaderType::Compute);
        cullShader_->Link();
    }
    if (dotMode == DotMode::Dots && dotsShader_ == nullptr) {
        dotsShader_ = std::make_unique<Shader>();
        dotsShader_->AddShader(ReadShaderSource("shaders/DSDots.vsh"),
                               ShaderType::Vertex);
        dotsShader_->AddShader(ReadShaderSource("shaders/DSDots.fsh"),
                               ShaderType::Fragment);
        dotsShader_->Link();
        dotsVertexArray_ = std::make_unique<VertexArray>();
    }
    for (const InstanceGroupCommand& command : groups) {
        const InstanceGroup& group = command.group.get();
        bool anyPart = false;
        for (std::size_t part = 0; part < group.GetPartCount(); ++part) {
            anyPart |= DrawsPart(group, part, partShader, everyPart);
        }
        // Culling a group no part of this pass draws would be wasted work.
        if (!anyPart) continue;
        CullGroup(group, frustum, lodSettings,
                  dotMode != DotMode::SimplestMesh);
        DrawGroup(group, command.seconds, bindings, passShader, partShader,
                  everyPart, lodSettings, dotMode, viewProjection, counts);
    }
    return counts;
}

void MeshInstanceRenderer::CullGroup(const InstanceGroup& group,
                                     const Frustum& frustum,
                                     const LodSettings& lodSettings,
                                     bool dots) const {
    const std::size_t count = group.GetInstanceCount();
    const std::size_t levelCount = group.GetLevelCount();
    const std::size_t partCount = group.GetPartCount();
    group.Bind();
    group.ResetCounts();
    cullShader_->Use();
    const auto location = [this](const std::string& name) {
        return cullShader_->GetUniformLocation(name);
    };
    glUniform1i(location("copyCounts"), 0);
    glUniform1ui(location("instanceCount"), static_cast<GLuint>(count));
    glUniform1ui(location("levelCount"), static_cast<GLuint>(levelCount));
    const std::span<const float> errors = group.GetLodErrors();
    glUniform1fv(location("lodErrors[0]"), static_cast<GLsizei>(errors.size()),
                 errors.data());
    glUniform4fv(location("frustumPlanes[0]"), 6,
                 glm::value_ptr(frustum.GetPlanes()[0]));
    const glm::vec3& center = group.GetSphereCenter();
    glUniform3f(location("sphereCenter"), center.x, center.y, center.z);
    glUniform1f(location("sphereRadius"), group.GetSphereRadius());
    const glm::vec3& camera = lodSettings.cameraPosition;
    glUniform3f(location("cameraPosition"), camera.x, camera.y, camera.z);
    glUniform1f(location("errorPerUnit"), lodSettings.errorPerUnit);
    glUniform1ui(location("simplerBy"),
                 static_cast<GLuint>(lodSettings.simplerBy));
    glUniform1f(location("pixelsPerUnit"), lodSettings.pixelsPerUnit);
    glUniform1i(location("dots"), dots ? 1 : 0);
    glUniform1f(location("dotWidthFactor"), kDotWidthFactor);
    if (count > 0) {
        // The shader's local_size_x is 256.
        glDispatchCompute(static_cast<GLuint>((count + 255) / 256), 1, 1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    }
    // Copy the levels' and the dots' counts into their indirect commands.
    const std::size_t commandCount = levelCount * partCount;
    glUniform1i(location("copyCounts"), 1);
    glUniform1ui(location("partCount"), static_cast<GLuint>(partCount));
    glUniform1ui(location("commandCount"), static_cast<GLuint>(commandCount));
    // One thread per mesh command and one for the dots' command.
    glDispatchCompute(static_cast<GLuint>((commandCount + 1 + 255) / 256), 1,
                      1);
    glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
}

void MeshInstanceRenderer::DrawGroup(
    const InstanceGroup& group, float seconds,
    const MeshShaderBindings& bindings, Shader* passShader, Shader* partShader,
    bool everyPart, const LodSettings& lodSettings, DotMode dotMode,
    const glm::mat4* viewProjection, RenderStatistics& counts) const {
    group.Bind();
    const Mesh& mesh = group.GetMesh();
    const BakedClips* clips = group.GetClips();
    // The group's joint matrices; the grouped pose path in
    // shaders/skinning.glsl reads the instances, not the pose buffer.
    if (clips != nullptr) clips->Bind();
    const std::size_t partCount = group.GetPartCount();
    // One command per level for the part; the glDrawElementsIndirect
    // command is five words, and the commands run `partCount` apart.
    constexpr std::size_t commandWords = 5 * sizeof(std::uint32_t);
    for (std::size_t part = 0; part < partCount; ++part) {
        if (!DrawsPart(group, part, partShader, everyPart)) continue;
        const Material& material = group.GetPartMaterial(part);
        // A pass shader overrides the material's shader while the material
        // keeps its textures, as Render does.
        if (passShader != nullptr) {
            material.UseWithShader(*passShader, 1.0F);
        } else {
            material.Use(1.0F);
        }
        if (clips != nullptr) {
            SetGroupPoseUniforms(
                passShader != nullptr ? *passShader : *material.GetShader(),
                group, seconds);
        }
        const IndirectDraw draw{
            .offset = static_cast<GLintptr>(part * commandWords),
            .drawCount = static_cast<GLsizei>(group.GetLevelCount()),
            .stride = static_cast<GLintptr>(partCount * commandWords)};
        mesh.DrawGeometry(glm::mat4(1.0F), glm::mat4(1.0F), bindings, 0, 1,
                          std::nullopt, std::nullopt, 0, clips != nullptr,
                          &draw);
        ++counts.drawCalls;
    }
    // Dots: the instances too small for a mesh draw as one point each at
    // the centre the culling put them, lit like everything else by the
    // geometry pass's five outputs.
    if (dotMode == DotMode::Dots && viewProjection != nullptr) {
        group.Bind();
        dotsVertexArray_->Bind();
        dotsShader_->Use();
        const auto location = [this](const std::string& name) {
            return dotsShader_->GetUniformLocation(name);
        };
        glUniformMatrix4fv(location("gVC"), 1, GL_FALSE,
                           glm::value_ptr(*viewProjection));
        const glm::vec3& center = group.GetSphereCenter();
        glUniform3f(location("sphereCenter"), center.x, center.y, center.z);
        glUniform1f(location("sphereRadius"), group.GetSphereRadius());
        const glm::vec3& camera = lodSettings.cameraPosition;
        glUniform3f(location("cameraPosition"), camera.x, camera.y, camera.z);
        glUniform1f(location("pixelsPerUnit"), lodSettings.pixelsPerUnit);
        glUniform1f(location("dotWidthFactor"), kDotWidthFactor);
        const glm::vec3 color = group.GetAverageColor();
        glUniform3f(location("dotColor"), color.x, color.y, color.z);
        // The dot's width comes from the shader, for this draw only.
        glEnable(GL_PROGRAM_POINT_SIZE);
        // The dots' command sits after the mesh commands in the same
        // stride.
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        glDrawArraysIndirect(
            GL_POINTS,
            reinterpret_cast<const void*>(
                static_cast<GLintptr>(group.GetLevelCount() * partCount) *
                commandWords));
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        glDisable(GL_PROGRAM_POINT_SIZE);
        ++counts.drawCalls;
    }
}
