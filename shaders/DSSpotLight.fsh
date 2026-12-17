#version 460 core

// Deferred spot light: a cone of light from a point source — a lantern or
// projector. The stencil pass already limited drawing to the cone's
// volume; the inner and outer cones soften the beam's edge. Only this
// light's own contribution: emissive already reached the light target via
// the G-buffer blit.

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

// Spot position and direction (the "from the light" vector), color and
// strength in candela, attenuation radius and inner/outer cone cosines.
uniform vec3 sLightPos;
uniform vec3 sLightDir;
uniform vec3 sLightCol;
uniform float sLightIntensity;
uniform float sLightRadius;
uniform float sLightInnerCos;
uniform float sLightOuterCos;
uniform float exposureScale;

// Shadows: world-to-light-clip matrix, depth map and shadow strength (1
// full shadow, 0 no light at all). Declared here so shadow.glsl can use
// them.
uniform mat4 lightVP;
uniform sampler2D shadowTexSampler;
uniform float shadowStrength;

#include "shadow.glsl"

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = 0.5 * screenSpacePos.xy / screenSpacePos.w + 0.5;

    // An empty G-buffer pixel: no geometry, zero normal — nothing to
    // light, and a black surface's specular share would give a highlight
    // on the sky.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewerVec = fE - position;
    float viewerDistance = length(toViewerVec);
    // Fragment at the camera point or at the lamp itself: direction
    // degenerate.
    if (viewerDistance < 1e-6)
        discard;
    vec3 toViewer = toViewerVec / viewerDistance;

    vec3 toLightVec = sLightPos - position;
    float distanceToLight = length(toLightVec);
    if (distanceToLight < 1e-6)
        discard;
    vec3 toLight = toLightVec / distanceToLight;

    // Inverse square distance: candela becomes illuminance in lux. The
    // denominator is clamped from below so a fragment at the lamp itself
    // cannot overflow the half-float target.
    float distanceSquared = max(distanceToLight * distanceToLight, 1e-4);
    // Smooth window eases the light off at the radius boundary: C1-smooth
    // at both ends, so the light does not cut off abruptly inside the
    // stencil volume.
    float window = clamp(distanceToLight / max(sLightRadius, 1e-4), 0.0, 1.0);
    window = 1.0 - window * window * window * window;
    window *= window;

    // Beam narrowing: smoothstep between the inner and outer cone gives a
    // soft edge. A degenerate direction extinguishes the light instead of
    // yielding NaN.
    float cone = 0.0;
    float dirLength = length(sLightDir);
    if (dirLength > 1e-6) {
        float beamCos = dot(-toLight, sLightDir / dirLength);
        cone = smoothstep(sLightOuterCos, sLightInnerCos, beamCos);
    }

    // Illuminance in lux is pre-exposed by the camera so the values fit
    // the half-float light target. The shadow touches only this source's
    // direct light, not emissive and not the sky.
    float shadow = ShadowAttenuation(position, normal, toLight);
    float illuminance = sLightIntensity / distanceSquared * window * cone *
                        shadow * exposureScale;

    // Cook-Torrance from pbr.glsl; occlusion in .a touches only the sky's
    // ambient light, not the direct.
    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = PbrReflectance(surface, normal, toViewer, toLight) *
                    sLightCol * illuminance;

    fColor0 = vec4(radiance, 1.0);
}
