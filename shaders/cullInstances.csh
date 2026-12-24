#version 460 core

// Culls one instance group's instances for one view: each thread decides
// for one instance whether its bounding sphere lies in the view volume, at
// which level it draws — or, too small for a mesh, whether it goes to the
// dots' list — and where in that list's part of the visible data it goes.
// A second mode copies the levels' and the dots' counts into the indirect
// draw commands, one command per thread.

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

// The visible instances: the count of each level and of the dots, then one
// list per level and the dots' list, each with room for every instance.
layout(std430, binding = 4) buffer VisibleInstances {
    uint visibleData[];
};

// The indirect draw commands, five words each: count, instanceCount,
// firstIndex, baseVertex, baseInstance. One per level and part, then the
// dots' glDrawArraysIndirect command — count, instanceCount, first,
// baseInstance — in the same stride, its fifth word unused. The group owns
// everything but the instance counts, which the GPU copies in after each
// culling.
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
// The pixels a world unit covers at one unit of distance, as LodSettings
// carries it.
uniform float pixelsPerUnit;
// The vertical extent of the group's bounds, in model units.
uniform float boundsHeight;
// Whether this view draws the dots: an instance too small for a mesh — less
// than four pixels high — goes to the dots' list when it does, and draws as
// the simplest mesh when it does not.
uniform bool dots;
// How many pixels wide a dot is, per pixel of the instance's height; the
// dots' vertex shader draws them with the same value.
uniform float dotWidthFactor;

// The count copy's shape.
uniform bool copyCounts;
uniform uint partCount;
uniform uint commandCount;

// A stable, well-distributed hash of an integer in [0, 1): the PCG family's
// multiplier and output mixing. A float hash of the index would degrade
// past a few million instances and vary across drivers.
float IntegerHash(uint value) {
    uint state = value * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277802213u;
    word = (word >> 22u) ^ word;
    return float(word) * (1.0 / 4294967296.0);
}

void main() {
    if (copyCounts) {
        const uint command = gl_GlobalInvocationID.x;
        // The mesh commands, then the dots' command.
        if (command > commandCount) return;
        // All parts of a level share its count; the dots' command takes the
        // dots' count, which the same division lands on.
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
    const float distance = max(0.0, length(center - cameraPosition) - radius);
    uint level = 0u;
    if (scale > 0.0 && distance > 0.0) {
        const float allowed = errorPerUnit * distance / scale;
        for (uint l = 0u; l + 1u < levelCount; ++l) {
            if (lodErrors[l] <= allowed) level = l + 1u;
        }
    }
    level = min(level + simplerBy, levelCount - 1u);

    // Dots: an instance less than four pixels high is too small for a mesh.
    // This view's dots draw it as a point; a view without dots draws it as
    // the simplest mesh. The height is the group's bounds extent, scaled and
    // divided by the distance to the sphere's nearest point, in pixels.
    if (radius > 0.0 && distance > 0.0) {
        const float height =
            abs(scale) * boundsHeight * pixelsPerUnit / distance;
        if (height < 4.0) {
            if (dots) {
                // The dot is `dotWidthFactor` of the height wide; below one
                // pixel wide, keep only the share of the dots that fits,
                // chosen by the instance's hash, so the crowd keeps its
                // brightness and the same dots stay visible from frame to
                // frame. The dots' vertex shader draws them a pixel wide.
                const float width = dotWidthFactor * height;
                if (width >= 1.0 ||
                    IntegerHash(instance) < width * width) {
                    const uint slot = atomicAdd(visibleData[levelCount], 1u);
                    visibleData[(levelCount + 1) +
                                levelCount * instanceCount + slot] = instance;
                }
                return;
            }
            level = levelCount - 1u;
        }
    }

    // Add the instance to its level's list, which has room for every one.
    const uint slot = atomicAdd(visibleData[level], 1u);
    visibleData[(levelCount + 1) + level * instanceCount + slot] = instance;
}