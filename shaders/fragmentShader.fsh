#version 460 core

// Forward pass: Cook-Torrance (pbr.glsl) over every light the ForwardLights
// buffer carries; the same formulas as the deferred light shaders.

in vec3 fN;  // normal
in vec3 Tangent;  // tangent
in vec2 UV;
in vec3 fE;  // vector from the point to the camera
in vec3 fPosition;  // world-space position

#include "pbr.glsl"

// Slot caps must match ForwardPipeline's constants (kDirectionalShadowSlots
// and friends, include/ForwardPipeline.hpp): a light past the cap lights in
// full with its flag off, so the indices below never run past the arrays.
#define kForwardDirShadowSlots 2
#define kForwardSpotShadowSlots 2
#define kForwardPointShadowSlots 2
// The sun's cascades: every directional slot's map folds into this many
// array layers, and shadow.glsl's selection helper runs the same count.
// Must match LightShadowMatrices.hpp's kDirectionalShadowCascades.
#define kForwardDirShadowCascades 4

// Shadow cores without the wrappers: the forward pass folds every
// shadow-casting light's maps into one sampler2DArray (unit 3 — Material
// binds shadowTexSampler there on every draw), so neither shadowTexSampler
// nor shadowStrength is declared as a uniform here. The cube matrix array's
// length follows the forward layout: six faces per point-light slot.
#define kShadowCoresOnly
#define kShadowCubeMatrixCount (6 * kForwardPointShadowSlots)
#define kShadowCascadeCount kForwardDirShadowCascades
#include "shadow.glsl"

uniform sampler2D colTexSampler;         // 0: base color, sRGB
uniform sampler2D normTexSampler;        // 1: normal map
uniform sampler2D metalRoughTexSampler;  // 2: glTF: roughness in .g, metal in .b
uniform sampler2DArray shadowTexSampler;  // 3: the frame's shadow depth array
uniform sampler2D emissiveTexSampler;    // the last unit

uniform vec4 baseColorFactor = vec4(1.0);
uniform vec4 metallicRoughnessFactor = vec4(0.0, 0.5, 0.0, 0.0);
uniform vec3 emissiveColor;
uniform float opacity;
// Camera pre-exposure, 2^(-EV100): HDR light stays in the half-float target.
uniform float exposureScale;

// One light as ForwardLightBuffer lays it out (std430).
const int kDirectionalLight = 0;
const int kPointLight = 1;
const int kSpotLight = 2;
struct ForwardLight
{
    vec4 positionType;    // xyz position, w type
    vec4 directionRange;  // xyz unit direction light travels, w radius
    vec4 colorIntensity;  // rgb tint, a candela or lux
    vec4 cone;            // x inner-cone cos, y outer-cone cos
    vec4 shadowInfo;      // x shadow flag, y layer base, z source index,
                          // w face-matrix base (point lights)
};
layout(std430, binding = 0) readonly buffer ForwardLights
{
    ForwardLight lights[];
};
uniform int forwardLightCount;

// World-to-clip matrices of the shadow maps, laid out like shadowInfo:
// directional light i's cascades at [i * kForwardDirShadowCascades, ...),
// spot by source index z, point six faces per slot from base w. An entry
// is read only under its light's shadow flag (otherwise the slot may hold
// a zero placeholder).
uniform mat4 forwardDirLightVP[kForwardDirShadowSlots *
                               kForwardDirShadowCascades];
uniform mat4 forwardSpotLightVP[kForwardSpotShadowSlots];
uniform mat4 forwardCubeLightVP[kShadowCubeMatrixCount];
// A cube face's share of the array's cross-section: face edge / array edge
// (0.25 at a 1024-texel face in a 4096-texel array).
uniform float shadowFaceScale;

// The sun's cascade boundaries in view depth, and the camera's forward
// axis a directional fragment measures its view depth along. The camera
// position the vertex shader already carries, declared here too so the
// fragment can difference it against fPosition. The sun's angular size -
// shared across the slots like the splits - and each slot's per-cascade
// PCSS scale ride along; the cascades run contiguously per slot like the
// matrices above, so a fragment indexes them with its light's layer base.
uniform float shadowSplits[kForwardDirShadowCascades + 1];
uniform vec3 cameraForward;
uniform vec3 s_vCamPos;
uniform float sunAngularSize;
uniform float cascadeTexelsPerDepth[kForwardDirShadowSlots *
                                   kForwardDirShadowCascades];

out vec4 fColor;

vec3 CalcBumpedNormal()
{
    vec3 N = normalize(fN);
    vec3 tangent = Tangent - dot(Tangent, N) * N;
    // Without a tangent the normal map is inapplicable: keep the vertex
    // normal.
    if (dot(tangent, tangent) < 1e-12)
        return N;
    vec3 T = normalize(tangent);
    vec3 B = cross(T, N);
    vec3 bump = 2.0 * texture(normTexSampler, UV).xyz - vec3(1.0);
    return normalize(mat3(T, B, N) * bump);
}

// Smooth window at the radius boundary, as in DSPointLight.fsh.
float RangeWindow(float distanceToLight, float radius)
{
    float w = clamp(distanceToLight / max(radius, 1e-4), 0.0, 1.0);
    w = 1.0 - w * w * w * w;
    return w * w;
}

// One light's shadow from the frame's map array: 1 when the light casts no
// shadow this frame (shadowInfo.x off — toggle off, map missing, or past
// the slot cap), the matching core's result otherwise. A directional light
// cross-fades the cascade pair its view depth selects; spot reads the 2D
// slice at layer base y with the matrix at source index z; point reads six
// faces from matrix base w at layers [y, y + 6).
float LightShadow(ForwardLight light, vec3 worldPos, vec3 normal,
                  vec3 toLight)
{
    if (light.shadowInfo.x < 0.5)
        return 1.0;
    const int layer = int(light.shadowInfo.y + 0.5);
    const int source = int(light.shadowInfo.z + 0.5);
    const int type = int(light.positionType.w + 0.5);
    if (type == kDirectionalLight) {
        // The cascades run contiguously from the light's layer base, so
        // cascade c rides layer + c in the array and in the matrix block
        // alike. The view depth along the camera's forward axis picks the
        // pair; the boundary band cross-fades the two.
        float viewDepth = dot(worldPos - s_vCamPos, cameraForward);
        int lowCascade;
        int highCascade;
        float fadeWeight;
        ShadowCascadeSelection(viewDepth, shadowSplits, lowCascade,
                               highCascade, fadeWeight);
        const int lowLayer = layer + lowCascade;
        const int highLayer = layer + highCascade;
        float shadowLow = ShadowAtten2DArray(worldPos, normal, toLight,
                                             forwardDirLightVP[lowLayer],
                                             shadowTexSampler, lowLayer, 1.0,
                                             sunAngularSize,
                                             cascadeTexelsPerDepth[lowLayer]);
        float shadowHigh = ShadowAtten2DArray(worldPos, normal, toLight,
                                              forwardDirLightVP[highLayer],
                                              shadowTexSampler, highLayer,
                                              1.0, sunAngularSize,
                                              cascadeTexelsPerDepth[highLayer]);
        return mix(shadowLow, shadowHigh, fadeWeight);
    }
    if (type == kSpotLight)
        // A spot map carries no cascade PCSS scale: the fixed window.
        return ShadowAtten2DArray(worldPos, normal, toLight,
                                  forwardSpotLightVP[source], shadowTexSampler,
                                  layer, 1.0, 0.0, 0.0);
    return ShadowAttenCubeArray(worldPos, normal, toLight, forwardCubeLightVP,
                                int(light.shadowInfo.w + 0.5), shadowTexSampler,
                                layer, light.positionType.xyz, 1.0,
                                shadowFaceScale);
}

void main()
{
    vec3 normal = CalcBumpedNormal();
    float viewerDistance = length(fE);
    vec3 toViewer = viewerDistance > 1e-6 ? fE / viewerDistance : normal;
    vec4 metalRough = texture(metalRoughTexSampler, UV);
    PbrSurface surface = PbrSurface(
        texture(colTexSampler, UV).rgb * baseColorFactor.rgb,
        clamp(metalRough.b * metallicRoughnessFactor.x, 0.0, 1.0),
        clamp(metalRough.g * metallicRoughnessFactor.y, 0.0, 1.0));

    vec3 radiance = vec3(0.0);
    for (int i = 0; i < forwardLightCount; ++i) {
        ForwardLight light = lights[i];
        int type = int(light.positionType.w + 0.5);
        vec3 tint = light.colorIntensity.rgb;
        float intensity = light.colorIntensity.a;
        vec3 toLight;
        float illuminance;
        if (type == kDirectionalLight) {
            toLight = -light.directionRange.xyz;
            illuminance = intensity;
        } else {
            vec3 toLightVec = light.positionType.xyz - fPosition;
            float distanceToLight = length(toLightVec);
            if (distanceToLight < 1e-6)
                continue;
            toLight = toLightVec / distanceToLight;
            float distanceSquared = max(distanceToLight * distanceToLight, 1e-4);
            illuminance = intensity / distanceSquared *
                          RangeWindow(distanceToLight, light.directionRange.w);
            if (type == kSpotLight) {
                float beamCos = dot(-toLight, light.directionRange.xyz);
                illuminance *= smoothstep(light.cone.y, light.cone.x, beamCos);
            }
        }
        // The shadow multiplies the illuminance like everything else: the
        // BRDF stays untouched, only the arriving light changes.
        radiance += PbrReflectance(surface, normal, toViewer, toLight) * tint *
                    illuminance * LightShadow(light, fPosition, normal, toLight);
    }
    radiance += texture(emissiveTexSampler, UV).rgb * emissiveColor;
    fColor = vec4(radiance * exposureScale, opacity);
}
