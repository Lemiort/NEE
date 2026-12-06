#version 460 core

// The sky behind everything: a gradient from the horizon to the zenith,
// the ground below the horizon, a glow around the sun and its disc. Every
// color is HDR light (see SkySettings).
uniform mat4 inverseViewProjection;
uniform vec3 cameraPosition;
uniform vec2 viewportSize;
uniform vec3 zenithColor;
uniform vec3 horizonColor;
uniform vec3 groundColor;
uniform vec3 sunDirection;
uniform vec3 sunColor;
uniform float sunCosRadius;
uniform vec3 glowColor;
uniform float glowExponent;

layout(location = 0) out vec4 fColor0;

void main()
{
    // The view ray through this pixel, from the camera to the far plane.
    vec2 ndc = gl_FragCoord.xy / viewportSize * 2.0 - 1.0;
    vec4 far = inverseViewProjection * vec4(ndc, 1.0, 1.0);
    vec3 ray = normalize(far.xyz / far.w - cameraPosition);
    float up = ray.y;
    vec3 color = up >= 0.0
        ? mix(horizonColor, zenithColor, sqrt(up))
        : mix(horizonColor, groundColor, smoothstep(0.0, 0.1, -up));
    float sunLength = length(sunDirection);
    if (sunLength > 0.0) {
        float facing = dot(ray, sunDirection / sunLength);
        color += glowColor * pow(max(facing, 0.0), glowExponent);
        // A soft edge a fifth of the disc wide; the ground hides the disc.
        float edge = (1.0 - sunCosRadius) * 0.2;
        float disc = smoothstep(sunCosRadius - edge, sunCosRadius + edge, facing);
        color += sunColor * disc * smoothstep(-0.01, 0.0, up);
    }
    fColor0 = vec4(color, 1.0);
}
