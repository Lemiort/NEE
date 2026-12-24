// Linear blend skinning for vertex shaders that draw meshes. Mesh::Draw sets
// `skinned` and binds the joint matrices (SkinPalette::kBinding); meshes drawn
// without a SkinPalette pass through unchanged.
in uvec4 s_vJoints;
in vec4 s_vWeights;
uniform bool skinned;

layout(std430, binding = 1) readonly buffer SkinJoints {
    mat4 jointMatrices[];
};

mat4 SkinMatrix() {
    return s_vWeights.x * jointMatrices[s_vJoints.x] +
           s_vWeights.y * jointMatrices[s_vJoints.y] +
           s_vWeights.z * jointMatrices[s_vJoints.z] +
           s_vWeights.w * jointMatrices[s_vJoints.w];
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
