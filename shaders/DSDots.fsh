#version 460 core

// Dots as the last LOD: the same five G-buffer outputs as DSGeometryPass.fsh,
// so dots are lit like everything else. The colour is the group's average,
// the occlusion 1, the normal straight up, metal 0 and roughness 1, and
// nothing glows.

in vec4 Position;  // position in world coordinates

// The group's average colour, in linear light.
uniform vec3 dotColor;

layout(location = 0) out vec4 fColor0;  // world position
layout(location = 1) out vec4 fColor1;  // base color + occlusion in .a (sRGB target)
layout(location = 2) out vec4 fColor2;  // normal
layout(location = 3) out vec4 fColor3;  // metal in .r, roughness in .g
layout(location = 4) out vec4 fColor4;  // emissive, linear, pre-exposed

void main() {
    fColor0 = Position;
    fColor1 = vec4(dotColor, 1.0);
    fColor2 = vec4(0.0, 1.0, 0.0, 1.0);
    fColor3 = vec4(0.0, 1.0, 0.0, 1.0);
    fColor4 = vec4(0.0, 0.0, 0.0, 1.0);
}