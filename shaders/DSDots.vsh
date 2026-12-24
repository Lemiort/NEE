#version 460 core

// Dots as the last LOD: an instance too small to draw as a mesh draws as a
// single point at the centre the culling shader put it, as wide as the mesh
// it replaces.

uniform mat4 gVC;
// The group's bounds sphere in model space, the camera, and the view's
// pixels per world unit, as the culling shader gets them.
uniform vec3 sphereCenter;
uniform float sphereRadius;
uniform vec3 cameraPosition;
uniform float pixelsPerUnit;
// The vertical extent of the group's bounds, in model units.
uniform float boundsHeight;
// How many pixels wide a dot is, per pixel of the instance's height.
uniform float dotWidthFactor;

#include "hash.glsl"
#include "instancing.glsl"

out vec4 Position;  // position in world coordinates
flat out vec3 dotNormal;

// The normal of a random visible point on a ball, so dots are on average lit
// like the bodies they stand for. Each instance keeps its own.
vec3 NormalFacing(vec3 toCamera, uint index) {
    const float r = sqrt(IntegerHash(2u * index + 1u));
    const float angle = 6.2831853 * IntegerHash(~index);
    const vec3 side = normalize(abs(toCamera.y) < 0.9
                                    ? cross(toCamera, vec3(0.0, 1.0, 0.0))
                                    : cross(toCamera, vec3(1.0, 0.0, 0.0)));
    return r * cos(angle) * side + r * sin(angle) * cross(side, toCamera) +
           sqrt(1.0 - r * r) * toCamera;
}

void main() {
    const GroupInstance instance = CurrentGroupInstance();
    // The sphere centre the culling shader drew the instance at: the
    // group's centre turned by the instance's quaternion, scaled and moved.
    const vec3 u = instance.rotation.xyz;
    const vec3 axis = cross(u, sphereCenter);
    const vec3 turned =
        sphereCenter + 2.0 * instance.rotation.w * axis + 2.0 * cross(u, axis);
    const vec3 center = instance.position + instance.scale * turned;

    // The instance's height on screen, as the culling shader measures it:
    // the group's bounds extent, scaled and divided by the distance to the
    // sphere's nearest point, in pixels. The dot is `dotWidthFactor` of it
    // wide, and never less than a pixel.
    const float radius = abs(instance.scale) * sphereRadius;
    const float distance = max(0.0, length(center - cameraPosition) - radius);
    float width = 1.0;
    if (distance > 0.0 && radius > 0.0) {
        const float height =
            abs(instance.scale) * boundsHeight * pixelsPerUnit / distance;
        width = max(1.0, dotWidthFactor * height);
    }
    gl_PointSize = width;
    gl_Position = gVC * vec4(center, 1.0);
    Position = vec4(center, 1.0);
    dotNormal = NormalFacing(normalize(cameraPosition - center),
                             visibleInstances[gl_BaseInstance + gl_InstanceID]);
}
