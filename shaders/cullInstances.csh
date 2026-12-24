#version 460 core

// Culls one instance group's instances for one view: each thread decides
// for one instance whether its bounding sphere lies in the view volume, at
// which level it draws, and where in that level's part of the visible list
// it goes. A second mode copies the levels' counts into the indirect draw
// commands, one command per thread.

// Only 65,535 work groups are guaranteed, so with 64 the limit would be 4
// million instances; with 256 it is 16 million.
layout(local_size_x = 256) in;

// The group's instances, eight 32-bit words each, mirroring GroupInstance
// in include/InstanceGroup.hpp: position xyz, scale, the quaternion's four
// int16 components two to a word little-endian (xyzw order, 32767 is 1),
// clip and start seconds.
layout(std430, binding = 3) readonly buffer GroupInstances {
    uint groupInstanceData[];
};

// The visible instances, by level: the count of each level, then one list
// per level with room for every instance.
layout(std430, binding = 4) buffer VisibleInstances {
    uint visibleData[];
};

// The glDrawElementsIndirect commands, five words each: count,
// instanceCount, firstIndex, baseVertex, baseInstance. One per level and
// part; the group owns everything but the instance count, which the GPU
// copies in after each culling.
layout(std430, binding = 5) buffer IndirectCommands {
    uint indirectData[];
};

// The culling's view volume, the group's bounds sphere in model space, and
// the level rule: the allowed on-screen error per world unit,
// lodPixelError / pixelsPerUnit, and the levels simpler than the chosen
// one, never past the simplest.
uniform uint instanceCount;
uniform uint levelCount;
// One error per simpler level; the array mirrors kMaxGroupLods.
uniform float lodErrors[8];
// Each plane as (inward normal, distance).
uniform vec4 frustumPlanes[6];
uniform vec3 cameraPosition;
uniform vec3 sphereCenter;
uniform float sphereRadius;
uniform float errorPerUnit;
uniform uint simplerBy;

// The count copy's shape.
uniform bool copyCounts;
uniform uint partCount;
uniform uint commandCount;

void main() {
    if (copyCounts) {
        const uint command = gl_GlobalInvocationID.x;
        if (command >= commandCount) return;
        // All parts of a level share its count.
        const uint count = visibleData[command / partCount];
        indirectData[command * 5u + 1u] = count;
        return;
    }

    const uint instance = gl_GlobalInvocationID.x;
    if (instance >= instanceCount) return;
    const uint base = instance * 8u;

    // The instance's sphere in world space: the group's sphere, turned by
    // the instance's quaternion, scaled and moved.
    const vec3 position =
        vec3(uintBitsToFloat(groupInstanceData[base]),
             uintBitsToFloat(groupInstanceData[base + 1u]),
             uintBitsToFloat(groupInstanceData[base + 2u]));
    const float scale = uintBitsToFloat(groupInstanceData[base + 3u]);
    const uvec2 halves =
        uvec2(groupInstanceData[base + 4u], groupInstanceData[base + 5u]);
    ivec4 components = ivec4(halves.x & 0xFFFFu, halves.x >> 16u,
                             halves.y & 0xFFFFu, halves.y >> 16u);
    // The int16 halves, sign-extended.
    components = (components ^ 32768) - 32768;
    const vec4 rotation = normalize(vec4(components) / 32767.0);

    // The sphere centre turned by the quaternion: for the unit
    // quaternion's vector part u, v + 2w*cross(u, v) + 2*cross(u, cross(u,
    // v)).
    const vec3 u = rotation.xyz;
    const vec3 axis = cross(u, sphereCenter);
    const vec3 turned =
        sphereCenter + 2.0 * rotation.w * axis + 2.0 * cross(u, axis);
    const vec3 center = position + scale * turned;
    const float radius = abs(scale) * sphereRadius;

    // Outside one of the six planes: not visible at any level.
    for (int plane = 0; plane < 6; ++plane) {
        const vec4 frustum = frustumPlanes[plane];
        if (dot(frustum.xyz, center) + frustum.w < -radius) return;
    }

    // The level an object draws at: the error budget in model units, worked
    // out from the screen error the view allows, then `simplerBy` levels
    // simpler. At distance 0, or without a scale to speak of, the full mesh
    // draws.
    uint level = 0u;
    if (scale > 0.0) {
        const float distance =
            max(0.0, length(center - cameraPosition) - radius);
        if (distance > 0.0) {
            const float allowed = errorPerUnit * distance / scale;
            for (uint l = 0u; l + 1u < levelCount; ++l) {
                if (lodErrors[l] <= allowed) level = l + 1u;
            }
        }
    }
    level = min(level + simplerBy, levelCount - 1u);

    // Add the instance to its level's list, which has room for every one.
    const uint slot = atomicAdd(visibleData[level], 1u);
    visibleData[levelCount + level * instanceCount + slot] = instance;
}