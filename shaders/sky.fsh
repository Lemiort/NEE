#version 460 core

// The sky behind everything (see Sky.hpp). SkyRadiance in src/Sky.cpp
// computes the same colors on the CPU, step for step: keep them in step.
// Every color is luminance in nits; the sun's and moon's colors arrive
// pre-multiplied by their illuminance in lux, black meaning the body is left
// out; lengths are in kilometers.
uniform mat4 inverseViewProjection;
uniform vec3 cameraPosition;
uniform vec2 viewportSize;
uniform float pixelAngle;  // radians across one pixel, for star size

uniform int model;  // 0 gradient, 1 atmosphere
uniform vec3 zenithColor;
uniform vec3 horizonColor;
uniform vec3 groundColor;
uniform vec3 glowColor;
uniform float glowExponent;

uniform vec3 sunDirection;
uniform vec3 sunColor;
uniform float sunCosRadius;
uniform vec3 moonDirection;
uniform vec3 moonColor;
uniform float moonCosRadius;

uniform float planetRadius;
uniform float atmosphereRadius;
uniform float viewerAltitude;
uniform vec3 rayleighScattering;
uniform float rayleighScaleHeight;
uniform float mieScattering;
uniform float mieExtinction;
uniform float mieScaleHeight;
uniform float mieAnisotropy;
uniform vec3 ozoneAbsorption;
uniform float ozoneAltitude;
uniform float ozoneHalfWidth;

uniform float stars;
uniform vec3 horizonGlow;
uniform float horizonGlowHeight;
uniform vec3 cloudColor;
uniform float cloudCover;
// The camera's pre-exposure: the sky's HDR light is scaled by 2^(-EV100), the
// same factor the light and emissive shaders use, so all of it stays inside
// the half-float light target.
uniform float exposureScale;

layout(location = 0) out vec4 fColor0;

const int kViewSteps = 20;
const int kLightSteps = 8;
const float kPi = 3.14159265358979;
const float kStarCells = 180.0;
const float kStarShare = 0.015;

// The square roots below are of a discriminant clamped to 0: a compiler may
// evaluate both sides of a branch, and GLSL leaves NaN from sqrt of a negative
// undefined in comparisons. Mesa's llvmpipe then lit points in shadow.

// Where a ray from inside a sphere around the planet's center leaves it.
float LeaveSphere(vec3 origin, vec3 direction, float radius)
{
    float b = dot(origin, direction);
    float len = length(origin);
    float c = (len - radius) * (len + radius);
    float discriminant = b * b - c;
    return discriminant < 0.0 ? -1.0 : -b + sqrt(max(discriminant, 0.0));
}

// Where a ray hits the planet, or -1 when it misses.
float HitGround(vec3 origin, vec3 direction, float radius)
{
    float b = dot(origin, direction);
    float len = length(origin);
    float c = (len - radius) * (len + radius);
    float discriminant = b * b - c;
    if (discriminant < 0.0 || b > 0.0)
        return -1.0;
    float distance = -b - sqrt(max(discriminant, 0.0));
    return distance >= 0.0 ? distance : -1.0;
}

// Rayleigh, Mie and ozone density at a height.
vec3 Densities(float height)
{
    return vec3(exp(-height / rayleighScaleHeight),
                exp(-height / mieScaleHeight),
                max(0.0, 1.0 - abs(height - ozoneAltitude) / ozoneHalfWidth));
}

vec3 Extinction(vec3 depth)
{
    return rayleighScattering * depth.x + vec3(mieExtinction * depth.y) +
           ozoneAbsorption * depth.z;
}

// Optical depth from a point toward a light; false in the planet's shadow.
bool LightDepth(vec3 point, vec3 light, out vec3 depth)
{
    depth = vec3(0.0);
    if (HitGround(point, light, planetRadius) >= 0.0)
        return false;
    float step = LeaveSphere(point, light, atmosphereRadius) / float(kLightSteps);
    for (int i = 0; i < kLightSteps; ++i) {
        vec3 along = point + light * ((float(i) + 0.5) * step);
        depth += Densities(length(along) - planetRadius) * step;
    }
    return true;
}

float RayleighPhase(float mu)
{
    return 3.0 / (16.0 * kPi) * (1.0 + mu * mu);
}

float MiePhase(float mu, float g)
{
    float g2 = g * g;
    float denominator = pow(max(1.0 + g2 - 2.0 * g * mu, 1.0e-4), 1.5);
    return 3.0 / (8.0 * kPi) * ((1.0 - g2) * (1.0 + mu * mu)) /
           ((2.0 + g2) * denominator);
}

vec3 Unit(vec3 v)
{
    float len = length(v);
    return len > 0.0 ? v / len : vec3(0.0);
}

vec3 Viewer()
{
    return vec3(0.0, planetRadius + max(viewerAltitude, 0.001), 0.0);
}

// Light scattered toward the viewer along a ray, plus the ground seen
// through the air where the ray hits it; also the ray's transmittance.
vec3 Scatter(vec3 ray, out vec3 transmittance, out bool hitsGround)
{
    vec3 origin = Viewer();
    float ground = HitGround(origin, ray, planetRadius);
    hitsGround = ground >= 0.0;
    float far = hitsGround ? ground : LeaveSphere(origin, ray, atmosphereRadius);
    float step = far / float(kViewSteps);
    vec3 directions[2] = vec3[2](Unit(sunDirection), Unit(moonDirection));
    vec3 colors[2] = vec3[2](sunColor, moonColor);
    vec3 rayleigh[2] = vec3[2](vec3(0.0), vec3(0.0));
    vec3 mie[2] = vec3[2](vec3(0.0), vec3(0.0));
    vec3 depth = vec3(0.0);
    for (int i = 0; i < kViewSteps; ++i) {
        vec3 point = origin + ray * ((float(i) + 0.5) * step);
        vec3 density = Densities(length(point) - planetRadius) * step;
        depth += density * 0.5;
        for (int body = 0; body < 2; ++body) {
            if (colors[body] == vec3(0.0))
                continue;
            vec3 lightDepth;
            if (!LightDepth(point, directions[body], lightDepth))
                continue;
            vec3 through = exp(-Extinction(depth + lightDepth));
            rayleigh[body] += through * density.x;
            mie[body] += through * density.y;
        }
        depth += density * 0.5;
    }
    transmittance = exp(-Extinction(depth));
    vec3 light = vec3(0.0);
    for (int body = 0; body < 2; ++body) {
        float mu = dot(ray, directions[body]);
        light += colors[body] *
                 (rayleighScattering * RayleighPhase(mu) * rayleigh[body] +
                  mieScattering * MiePhase(mu, mieAnisotropy) * mie[body]);
    }
    if (hitsGround) {
        // The ground reflects the sunlight and moonlight that reach it.
        vec3 lit = vec3(0.0);
        for (int body = 0; body < 2; ++body) {
            vec3 lightDepth;
            if (colors[body] != vec3(0.0) &&
                LightDepth(origin, directions[body], lightDepth))
                lit += colors[body] * exp(-Extinction(lightDepth)) *
                       max(directions[body].y, 0.0);
        }
        light += groundColor * lit / kPi * transmittance;
    }
    return light;
}

vec3 Gradient(vec3 ray)
{
    float up = ray.y;
    vec3 color = up >= 0.0
        ? mix(horizonColor, zenithColor, sqrt(up))
        : mix(horizonColor, groundColor, smoothstep(0.0, 0.1, -up));
    if (sunDirection != vec3(0.0)) {
        float facing = dot(ray, Unit(sunDirection));
        color += glowColor * pow(max(facing, 0.0), glowExponent);
    }
    return color;
}

// A disc with a soft edge a fifth of its width.
float Disc(vec3 ray, vec3 direction, float cosRadius)
{
    if (direction == vec3(0.0))
        return 0.0;
    float facing = dot(ray, Unit(direction));
    float edge = max((1.0 - cosRadius) * 0.2, 1.0e-7);
    return smoothstep(cosRadius - edge, cosRadius + edge, facing);
}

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

    vec3 color;
    vec3 seen = vec3(1.0);  // how much of what lies beyond the air shows
    bool belowHorizon;
    if (model == 1) {
        color = Scatter(ray, seen, belowHorizon);
    } else {
        color = Gradient(ray);
        belowHorizon = ray.y < 0.0;
    }
    color += horizonGlow * exp(-abs(ray.y) / max(horizonGlowHeight, 1.0e-4));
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
