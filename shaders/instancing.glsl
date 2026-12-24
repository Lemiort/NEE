// The instance matrices the mesh vertex shaders draw with. A group draw
// reads the visible list the culling shader wrote and builds the matrix
// from the instance; the other draws read the per-instance attributes or
// the uniform matrices.

uniform mat4 gWorld;
uniform mat4 mRotate;
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;
// Set for a group's draws: the matrices come from the group's instances, named
// by the visible list.
uniform bool grouped;

#include "groupInstances.glsl"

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
