// The instance matrices the mesh vertex shaders draw with. A group draw
// reads the visible list the culling shader wrote and builds the matrix
// from the instance; the other draws read the per-instance attributes or
// the uniform matrices.

uniform mat4 gWorld;
uniform mat4 mRotate;
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;
// Set for a group's draws: the matrices and the pose come from the group's
// instances, named by the visible list.
uniform bool grouped;

// The group's instances, eight 32-bit words each, mirroring GroupInstance
// in include/InstanceGroup.hpp: position xyz, scale, the quaternion's four
// int16 components two to a word little-endian (xyzw order, 32767 is 1),
// clip and start seconds.
layout(std430, binding = 3) readonly buffer GroupInstances {
    uint groupInstanceData[];
};

// The visible instance indices, by level, as the culling shader wrote them;
// a group draw reads the level it draws at, from gl_BaseInstance on.
layout(std430, binding = 4) readonly buffer VisibleInstances {
    uint visibleInstances[];
};

struct GroupInstance {
    vec3 position;
    float scale;
    vec4 rotation;  // unit quaternion, xyzw
    uint clip;
    float startSeconds;
};

// The instance `index` names, decoded from its words.
GroupInstance GroupInstanceAt(uint index) {
    const uint base = index * 8u;
    GroupInstance instance;
    instance.position =
        vec3(uintBitsToFloat(groupInstanceData[base]),
             uintBitsToFloat(groupInstanceData[base + 1u]),
             uintBitsToFloat(groupInstanceData[base + 2u]));
    instance.scale = uintBitsToFloat(groupInstanceData[base + 3u]);
    const uvec2 halves =
        uvec2(groupInstanceData[base + 4u], groupInstanceData[base + 5u]);
    ivec4 components = ivec4(halves.x & 0xFFFFu, halves.x >> 16u,
                             halves.y & 0xFFFFu, halves.y >> 16u);
    // The int16 halves, sign-extended.
    components = (components ^ 32768) - 32768;
    instance.rotation = normalize(vec4(components) / 32767.0);
    instance.clip = groupInstanceData[base + 6u];
    instance.startSeconds = uintBitsToFloat(groupInstanceData[base + 7u]);
    return instance;
}

// The instance the current vertex belongs to, for a group draw.
GroupInstance CurrentGroupInstance() {
    return GroupInstanceAt(visibleInstances[gl_BaseInstance + gl_InstanceID]);
}

// The instance's rotation as a matrix.
mat3 GroupRotationMatrix(const GroupInstance instance) {
    const float x = instance.rotation.x;
    const float y = instance.rotation.y;
    const float z = instance.rotation.z;
    const float w = instance.rotation.w;
    return mat3(vec3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + w * z),
                     2.0 * (x * z - w * y)),
                vec3(2.0 * (x * y - w * z), 1.0 - 2.0 * (x * x + z * z),
                     2.0 * (y * z + w * x)),
                vec3(2.0 * (x * z + w * y), 2.0 * (y * z - w * x),
                     1.0 - 2.0 * (x * x + y * y)));
}

mat4 WorldMatrix() {
    if (grouped) {
        const GroupInstance instance = CurrentGroupInstance();
        mat4 world = mat4(GroupRotationMatrix(instance) * instance.scale);
        world[3] = vec4(instance.position, 1.0);
        return world;
    }
    // The instance matrix already includes the world position; don't
    // multiply by gWorld.
    return instanced ? instanceWorld : gWorld;
}

mat4 NormalMatrix() {
    if (grouped) {
        const GroupInstance instance = CurrentGroupInstance();
        const mat3 rotation = GroupRotationMatrix(instance);
        // The columns divided by the scale, as Transform::NormalMatrix
        // does; a scale of zero keeps the rotation.
        return instance.scale != 0.0 ? mat4(rotation / instance.scale)
                                     : mat4(rotation);
    }
    return instanced ? instanceRotation : mRotate;
}
