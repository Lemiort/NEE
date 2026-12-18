#version 460 core

// The sky behind everything (see Sky.hpp). The radiance half lives in
// skyRadiance.glsl; the stars, the clouds and the camera's pre-exposure
// stay here.
#include "skyRadiance.glsl"

uniform mat4 inverseViewProjection;
uniform vec3 cameraPosition;
uniform vec2 viewportSize;
uniform float pixelAngle;  // radians across one pixel, for star size

uniform float stars;
uniform vec3 cloudColor;
uniform float cloudCover;
// The camera's pre-exposure: the sky's HDR light is scaled by 2^(-EV100), the
// same factor the light and emissive shaders use, so all of it stays inside
// the half-float light target.
uniform float exposureScale;

layout(location = 0) out vec4 fColor0;

const float kStarCells = 180.0;
const float kStarShare = 0.015;

float Hash(vec3 cell)
{
    return fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
}

// A few cells of a grid over the directions hold a star, of random
// brightness, a little more than a pixel wide.
float Star(vec3 ray)
{
    vec3 cell = floor(ray * kStarCells);
    float chance = Hash(cell);
    if (chance < 1.0 - kStarShare)
        return 0.0;
    vec3 jitter = vec3(Hash(cell + 1.3), Hash(cell + 2.7), Hash(cell + 4.1));
    vec3 center = normalize((cell + jitter) / kStarCells);
    float radius = 1.2 * pixelAngle;
    float away = 1.0 - dot(ray, center);
    float brightness = (chance - (1.0 - kStarShare)) / kStarShare;
    return brightness * (1.0 - smoothstep(0.0, radius * radius * 0.5, away));
}

void main()
{
    // The view ray through this pixel, from the camera to the far plane.
    vec2 ndc = gl_FragCoord.xy / viewportSize * 2.0 - 1.0;
    vec4 far = inverseViewProjection * vec4(ndc, 1.0, 1.0);
    vec3 ray = normalize(far.xyz / far.w - cameraPosition);

    vec3 seen;
    bool belowHorizon;
    vec3 color = SkyRadiance(ray, seen, belowHorizon);
    float cover = clamp(cloudCover, 0.0, 1.0);
    color = mix(color, cloudColor, cover);

    // The sun, moon and stars beyond the air, hidden by the ground and
    // dimmed by clouds; stars fade where the sky is bright.
    if (!belowHorizon) {
        float clear = 1.0 - cover;
        vec3 beyond = sunColor * Disc(ray, sunDirection, sunCosRadius) +
                      moonColor * Disc(ray, moonDirection, moonCosRadius);
        float skyLight = dot(color, vec3(0.2126, 0.7152, 0.0722));
        beyond += vec3(stars * Star(ray) * clamp(1.0 - skyLight * 20.0, 0.0, 1.0));
        color += beyond * seen * clear;
    }
    fColor0 = vec4(color * exposureScale, 1.0);
}
