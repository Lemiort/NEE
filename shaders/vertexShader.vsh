#version 460 core

// Forward pass: the vertex shader hands the material its base vectors,
// and the fragment shader computes light for every source from the buffer.
uniform mat4 gWorld;
uniform mat4 gVC;
uniform mat4 mRotate;
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;

in vec3 s_vPosition;
in vec4 s_vNormal;
in vec2 s_vUV;
in vec4 s_vTangent; // w: sign of the bitangent

#include "skinning.glsl"

uniform vec3 s_vCamPos;

// Material texture tiling: number of UV repeats per unit of the model.
// A vec4 because material vectors load as vec4; only .xy is used.
uniform vec4 uvScale = vec4(1.0);

out vec3 fN; // normal
out vec3 Tangent; // tangent, as in DSGeometryPass.vsh
out float BitangentSign;
out vec2 UV; // tiled UVs
out vec3 fE; // view vector
out vec3 fPosition; // position in world coordinates

void main()
{
    mat4 world;
    mat4 normalMatrix;
    if (instanced) {
        // The instance matrix already includes the world position; don't multiply by gWorld.
        world = instanceWorld;
        normalMatrix = instanceRotation;
    } else {
        world = gWorld;
        normalMatrix = mRotate;
    }

    vec3 position = SkinPosition(s_vPosition);
    vec3 normal = s_vNormal.xyz;
    vec3 tangent = s_vTangent.xyz;
    SkinNormalAndTangent(normal, tangent);

    // Normal and tangent are converted to world space so the fragment
    // shader can build a TBN for the normal map. Normalization is left to
    // the fragment shader: a zero tangent (a model without tangents)
    // would give NaN here.
    vec4 normalWorld = vec4(normal, 0.0);
    vec4 tangentWorld = vec4(tangent, 0.0);

    fN = (normalMatrix * normalWorld).xyz;
    Tangent = (normalMatrix * tangentWorld).xyz;
    BitangentSign = s_vTangent.w;
    UV = s_vUV * uvScale.xy;
    fPosition = (world * vec4(position, 1.0)).xyz;
    fE = s_vCamPos - fPosition;

    gl_Position = gVC * world * vec4(position, 1.0);
}