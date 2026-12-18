#version 460 core

// The shadow debug view: the scene from the camera with pure lighting -
// no material, no ambient, just which cascade covers each fragment and
// how much of the sun reaches it. Every cascade carries its own colour
// (red, green, blue, teal, nearest first); the fade bands blend the
// straddling pair by the engine's own weight; a shadowed fragment goes
// black. Fullscreen triangle (vertex shader fullscreen.vsh), which passes
// no uv, so the fragment derives it from its own coordinates over the
// target size.

// The engine's four cascades (LightShadowMatrices.hpp): shadow.glsl's
// selection helper and the arrays below share the count.
#define kShadowCascadeCount 4

// The sun and its cascades: the same uniforms and layout as the deferred
// directional light pass, so both share shadow.glsl's cores.
uniform vec3 dirLightDirection;
uniform mat4 lightVP[kShadowCascadeCount];
uniform float shadowSplits[kShadowCascadeCount + 1];
uniform vec3 cameraForward;
uniform sampler2D shadowTexSampler;  // cascade 0
uniform sampler2D cascadeShadowSampler1;
uniform sampler2D cascadeShadowSampler2;
uniform sampler2D cascadeShadowSampler3;
uniform float shadowStrength;
uniform vec3 s_vCamPos;

// The G-buffer's position and normal, on the units the light passes'
// G-buffer samplers read.
uniform sampler2D gSampler4;  // world position
uniform sampler2D gSampler6;  // world-space normal
uniform vec2 targetSize;

// Cores only: the pass samples the cascade pair itself, so the wrapper
// over the scalar lightVP would not compile.
#define kShadowCoresOnly

#include "shadow.glsl"

// One cascade's shadow attenuation. GLSL admits a sampler only as a
// uniform or a function parameter - never a return value or an unqualified
// local - so the caller names the map in an if-chain and passes it in. The
// if-chain, not a sampler-array index, because the fragment's cascade comes
// from depth-buffer data and sampler arrays demand dynamic uniformity.
float CascadeShadowAtten(int cascade, vec3 worldPos, vec3 normal,
                         vec3 toLight, sampler2D shadowMap, float strength) {
    return ShadowAtten2D(worldPos, normal, toLight, lightVP[cascade],
                         shadowMap, strength);
}

// One colour per cascade, nearest first.
vec3 CascadeColor(int cascade) {
    if (cascade == 0)
        return vec3(0.9F, 0.05F, 0.05F);
    if (cascade == 1)
        return vec3(0.05F, 0.85F, 0.1F);
    if (cascade == 2)
        return vec3(0.05F, 0.1F, 0.9F);
    return vec3(0.0F, 0.75F, 0.75F);
}

out vec4 fColor;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;

    // An empty G-buffer pixel (sky): no geometry, zero normal - nothing
    // to colour.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec3 normal = normalize(normalData.xyz);

    // A degenerate light direction would poison the bias instead of
    // yielding NaN.
    float dirLength = length(dirLightDirection);
    if (dirLength < 1e-6)
        discard;
    vec3 toLight = -dirLightDirection / dirLength;

    // View depth along the camera's forward axis picks the cascade pair;
    // the fade band around a boundary cross-fades the two maps.
    float viewDepth = dot(position - s_vCamPos, cameraForward);
    int lowCascade;
    int highCascade;
    float fadeWeight;
    ShadowCascadeSelection(viewDepth, shadowSplits, lowCascade, highCascade,
                           fadeWeight);
    float shadowLow;
    if (lowCascade == 0)
        shadowLow = CascadeShadowAtten(lowCascade, position, normal, toLight,
                                       shadowTexSampler, shadowStrength);
    else if (lowCascade == 1)
        shadowLow = CascadeShadowAtten(lowCascade, position, normal, toLight,
                                       cascadeShadowSampler1, shadowStrength);
    else if (lowCascade == 2)
        shadowLow = CascadeShadowAtten(lowCascade, position, normal, toLight,
                                       cascadeShadowSampler2, shadowStrength);
    else
        shadowLow = CascadeShadowAtten(lowCascade, position, normal, toLight,
                                       cascadeShadowSampler3, shadowStrength);
    float shadowHigh;
    if (highCascade == 0)
        shadowHigh = CascadeShadowAtten(highCascade, position, normal, toLight,
                                        shadowTexSampler, shadowStrength);
    else if (highCascade == 1)
        shadowHigh = CascadeShadowAtten(highCascade, position, normal, toLight,
                                        cascadeShadowSampler1, shadowStrength);
    else if (highCascade == 2)
        shadowHigh = CascadeShadowAtten(highCascade, position, normal, toLight,
                                        cascadeShadowSampler2, shadowStrength);
    else
        shadowHigh = CascadeShadowAtten(highCascade, position, normal, toLight,
                                        cascadeShadowSampler3, shadowStrength);

    float shadow = mix(shadowLow, shadowHigh, fadeWeight);
    vec3 band = mix(CascadeColor(lowCascade), CascadeColor(highCascade),
                    fadeWeight);
    fColor = vec4(band * shadow, 1.0);
}