#version 460 core

// Depth pass for the shadow map: only the light-space vertex position is
// written - colour and normals are not needed.
uniform mat4 gWorld;
uniform mat4 gVC; // light view-projection
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;

in vec3 s_vPosition;

#include "skinning.glsl"

void main() {
	mat4 world = instanced ? instanceWorld : gWorld;
	gl_Position = gVC * world * vec4(SkinPosition(s_vPosition), 1.0);
	// instanceRotation is unused for depth, but an attribute the linker
	// drops would disable instanced draws entirely. The branch below keeps
	// the read alive; it is unreachable for finite matrices and the bit
	// comparison is safe even for NaN/Inf.
	if (floatBitsToUint(instanceRotation[0]).x == 0xFFFFFFFFu) {
		gl_Position = vec4(0.0, 0.0, -1.0, 1.0);
	}
}
