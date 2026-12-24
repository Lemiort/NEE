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
