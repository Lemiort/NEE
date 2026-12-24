// Linear blend skinning for vertex shaders that draw meshes. The draws set
// `skinned` and bind the joint matrices (SkinPalette::kBinding or
// BakedClips::kBinding) and a pose for every instance; meshes drawn without
// a pose pass through unchanged.
in uvec4 s_vJoints;
in vec4 s_vWeights;
uniform bool skinned;
// Set for a group's draws: the pose comes from the group's instances.
uniform bool groupPosed;

#include "groupInstances.glsl"

layout(std430, binding = 1) readonly buffer SkinJoints {
    mat4 jointMatrices[];
};

struct InstancePose {
    uint firstJoint;   // where the current frame starts in jointMatrices
    uint secondJoint;  // where the next frame starts
    float blend;       // 0 shows only the current frame
    float padding;
};
layout(std430, binding = 2) readonly buffer InstancePoses {
    InstancePose instancePoses[];
};

// The group's baked clips, as uniforms: a group draw works each instance's
// pose out from its clip and start seconds plus the frame's time, so the
// animation needs no upload per frame. The arrays mirror kMaxGroupClips.
uniform uint groupJointCount;
uniform float groupSeconds;
uniform uint groupClipFirstJoint[16];
uniform uint groupClipFrameCount[16];
uniform float groupClipDuration[16];

mat4 SkinMatrix() {
    InstancePose pose;
    if (groupPosed) {
        // As BakedClips::SamplePose works the time out: the frames the
        // instance's time falls between and how far into the first.
        const GroupInstance instance = CurrentGroupInstance();
        const uint clip = instance.clip;
        uint frame = 0u;
        pose.blend = 0.0;
        if (groupClipDuration[clip] > 0.0) {
            const float frames = float(groupClipFrameCount[clip]);
            float across = (instance.startSeconds + groupSeconds) * frames /
                           groupClipDuration[clip];
            // Rounding can land mod() just outside the clip.
            across = clamp(mod(across, frames), 0.0, frames);
            frame = min(uint(across), groupClipFrameCount[clip] - 1u);
            pose.blend = across - float(frame);
        }
        pose.firstJoint = groupClipFirstJoint[clip] + frame * groupJointCount;
        pose.secondJoint = groupClipFirstJoint[clip] +
                           ((frame + 1u) % groupClipFrameCount[clip]) *
                               groupJointCount;
        // From level 4 on the mesh is small enough that the frames need
        // not blend, as BakedPoseOf does for meshes: in the group's
        // multi-draw, gl_DrawID is the level drawn.
        if (gl_DrawID >= 4) pose.blend = 0.0;
    } else {
        pose = instancePoses[gl_BaseInstance + gl_InstanceID];
    }
    mat4 skin = s_vWeights.x * jointMatrices[pose.firstJoint + s_vJoints.x] +
                s_vWeights.y * jointMatrices[pose.firstJoint + s_vJoints.y] +
                s_vWeights.z * jointMatrices[pose.firstJoint + s_vJoints.z] +
                s_vWeights.w * jointMatrices[pose.firstJoint + s_vJoints.w];
    if (pose.blend > 0.0) {
        mat4 next = s_vWeights.x * jointMatrices[pose.secondJoint + s_vJoints.x] +
                    s_vWeights.y * jointMatrices[pose.secondJoint + s_vJoints.y] +
                    s_vWeights.z * jointMatrices[pose.secondJoint + s_vJoints.z] +
                    s_vWeights.w * jointMatrices[pose.secondJoint + s_vJoints.w];
        skin = skin * (1.0 - pose.blend) + next * pose.blend;
    }
    return skin;
}

vec3 SkinPosition(vec3 position) {
    return skinned ? (SkinMatrix() * vec4(position, 1.0)).xyz : position;
}

// The normal comes back at unit length, as meshes store it: joints scale it
// differently from vertex to vertex, which would skew its interpolation.
void SkinNormalAndTangent(inout vec3 normal, inout vec3 tangent) {
    if (!skinned) {
        return;
    }
    mat3 linear = mat3(SkinMatrix());
    // The cofactor matrix: the inverse transpose up to scale, and finite even
    // for a joint scaled to zero.
    normal = mat3(cross(linear[1], linear[2]), cross(linear[2], linear[0]),
                  cross(linear[0], linear[1])) * normal;
    float size = length(normal);
    normal = size > 0.0 ? normal / size : normal;
    tangent = linear * tangent;
}
