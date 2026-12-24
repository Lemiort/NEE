// Linear blend skinning for vertex shaders that draw meshes. The draws set
// `skinned` and bind the joint matrices (SkinPalette::kBinding or
// BakedClips::kBinding) and a pose for every instance; meshes drawn without
// a pose pass through unchanged.
in uvec4 s_vJoints;
in vec4 s_vWeights;
uniform bool skinned;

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

mat4 SkinMatrix() {
    const InstancePose pose = instancePoses[gl_BaseInstance + gl_InstanceID];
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
