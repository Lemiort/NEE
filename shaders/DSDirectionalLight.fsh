#version 460 core

// Deferred directional light: the sun or any infinitely distant source. A
// fullscreen triangle covers the screen; every fragment reads its material
// from the G-buffer. Only this light's own contribution: emissive already
// reached the light target via the G-buffer blit.

in vec3 fE;  // camera in world coordinates (from the vertex shader)
in vec4 screenSpacePos;  // vertex position in screen coordinates

#include "pbr.glsl"

// The G-buffer's five targets sit on units 4..8; this shader needs
// position, base color, normal and metal-rough. Emissive (unit 8) is not
// needed: it already sits in the light target.
uniform sampler2D gSampler4;  // world position
uniform sampler2D gSampler5;  // base color (linear after sRGB decode) + occlusion in .a
uniform sampler2D gSampler6;  // world-space normal
uniform sampler2D gSampler7;  // metal in .r, roughness in .g

// Light direction: the "from the light" vector; intensity is illuminance
// in lux, color the tint.
uniform vec3 dirLightColor;
uniform float dirLightIntensity;
uniform vec3 dirLightDirection;
uniform float exposureScale;

// The engine's four cascades (LightShadowMatrices.hpp): shadow.glsl's
// selection helper and the arrays below share the count.
#define kShadowCascadeCount 4

// Shadows: one world-to-light-clip matrix per cascade, the split depths
// bounding them, the camera's forward axis (view depth is measured along
// it), one depth map per cascade, the shadow strength (1 full shadow,
// 0 no light at all), the sun's angular size in radians and each cascade's
// PCSS scale (texels per depth unit). Declared here so shadow.glsl can use
// them.
uniform mat4 lightVP[kShadowCascadeCount];
uniform float shadowSplits[kShadowCascadeCount + 1];
uniform vec3 cameraForward;
uniform sampler2D shadowTexSampler;  // cascade 0
uniform sampler2D cascadeShadowSampler1;
uniform sampler2D cascadeShadowSampler2;
uniform sampler2D cascadeShadowSampler3;
uniform float shadowStrength;
uniform float sunAngularSize;
uniform float cascadeTexelsPerDepth[kShadowCascadeCount];

// Cores only: the pass samples the cascade pair itself, so the wrapper
// over the scalar lightVP would not compile.
#define kShadowCoresOnly

#include "shadow.glsl"

// The map a cascade samples through. Every index stays constant: the
// fragment's cascade comes from depth-buffer data, so it is not
// dynamically uniform, and sampler arrays demand that.
sampler2D CascadeShadowMap(int cascade) {
    if (cascade == 0)
        return shadowTexSampler;
    if (cascade == 1)
        return cascadeShadowSampler1;
    if (cascade == 2)
        return cascadeShadowSampler2;
    return cascadeShadowSampler3;
}

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = 0.5 * screenSpacePos.xy / screenSpacePos.w + 0.5;

    // An empty G-buffer pixel (sky): no geometry, zero normal — nothing
    // to light.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewerVec = fE - position;
    float viewerDistance = length(toViewerVec);
    // Fragment at the camera point: the view direction is degenerate.
    if (viewerDistance < 1e-6)
        discard;
    vec3 toViewer = toViewerVec / viewerDistance;

    // A degenerate light direction extinguishes the light instead of
    // yielding NaN.
    float dirLength = length(dirLightDirection);
    if (dirLength < 1e-6)
        discard;
    vec3 toLight = -dirLightDirection / dirLength;

    // View depth along the camera's forward axis picks the cascade pair;
    // the fade band around a boundary cross-fades the two maps.
    float viewDepth = dot(position - fE, cameraForward);
    int lowCascade;
    int highCascade;
    float fadeWeight;
    ShadowCascadeSelection(viewDepth, shadowSplits, lowCascade, highCascade,
                           fadeWeight);
    float shadowLow = ShadowAtten2D(position, normal, toLight,
                                    lightVP[lowCascade],
                                    CascadeShadowMap(lowCascade),
                                    shadowStrength, sunAngularSize,
                                    cascadeTexelsPerDepth[lowCascade]);
    float shadowHigh = ShadowAtten2D(position, normal, toLight,
                                     lightVP[highCascade],
                                     CascadeShadowMap(highCascade),
                                     shadowStrength, sunAngularSize,
                                     cascadeTexelsPerDepth[highCascade]);

    // Illuminance in lux is pre-exposed by the camera so sunlit values fit
    // the half-float light target. The shadow touches only this source's
    // direct light, not emissive and not the sky.
    float shadow = mix(shadowLow, shadowHigh, fadeWeight);
    float illuminance = dirLightIntensity * exposureScale * shadow;

    // Cook-Torrance from pbr.glsl; occlusion in .a touches only the sky's
    // ambient light, not the direct.
    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = PbrReflectance(surface, normal, toViewer, toLight) *
                    dirLightColor * illuminance;

    fColor0 = vec4(radiance, 1.0);
}
