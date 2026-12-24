#version 460 core

// Dots as the last LOD: the same five G-buffer outputs as DSGeometryPass.fsh,
// so dots are lit like everything else.

in vec4 Position;  // position in world coordinates
flat in vec3 dotNormal;
flat in uint dotMaterial;

#include "dotMaterials.glsl"

uniform float exposureScale;  // camera pre-exposure, 2^(-EV100)

layout(location = 0) out vec4 fColor0;  // world position
layout(location = 1) out vec4 fColor1;  // base color + occlusion in .a (sRGB target)
layout(location = 2) out vec4 fColor2;  // normal
layout(location = 3) out vec4 fColor3;  // metal in .r, roughness in .g
layout(location = 4) out vec4 fColor4;  // emissive, linear, pre-exposed

void main() {
    const DotMaterial material = dotMaterials[dotMaterial];
    fColor0 = Position;
    fColor1 = vec4(material.color, material.occlusion);
    fColor2 = vec4(dotNormal, 1.0);
    fColor3 = vec4(material.metallic, material.roughness, 0.0, 1.0);
    fColor4 = vec4(material.emission * exposureScale, 1.0);
}
