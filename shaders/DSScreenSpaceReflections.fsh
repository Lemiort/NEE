#version 460 core

// Deferred screen-space reflections: a world-space march along the
// reflection ray takes the light accumulation target's own colour at the hit
// pixel, or the sky where the march leaves the screen. The pass renders into
// a scratch target it owns and folds it into the light target with one
// additive blend, so the march never samples a bound draw buffer.

// The fullscreen triangle passes no uv, so the shader derives it from its
// own coordinates over the target size.
uniform vec2 targetSize;

// The light passes bind the G-buffer's targets on units 4..8; this pass
// reads the first four, the depth texture on unit 8 and the light
// accumulation target on unit 9.
uniform sampler2D gSampler4;  // world position
uniform sampler2D gSampler5;  // base color (linear after sRGB decode) + occlusion in .a
uniform sampler2D gSampler6;  // world-space normal
uniform sampler2D gSampler7;  // metal in .r, roughness in .g
uniform sampler2D gDepthSampler;  // window-space depth, 0 near 1 far
uniform sampler2D gLightSampler;  // the light accumulation target, pre-exposed

uniform mat4 gViewProjection;

uniform vec3 cameraPosition;

uniform float pixelFootprint;
uniform int maxSteps = 48;
uniform float maxDistance = 10.0;
uniform float stepScale = 1.0;

// The march starts this far in front of a surface; depthBiasScale turns
// world thickness into window depth, which compresses with distance.
uniform float thickness = 0.1;
uniform float depthBiasScale = 0.1;

// Full reflection weight below roughnessStart, none by roughnessEnd.
uniform float roughnessStart = 0.45;
uniform float roughnessEnd = 0.75;

uniform float fadeStart = 0.9;  // distance fade: reflections start to fade at...
uniform float fadeEnd = 1.0;  // ...this fraction of maxDistance and are gone
uniform float screenFadeStart = 0.8;  // screen-edge fade: start at this |uv-0.5| fraction
uniform float occlusionStrength = 1.0;  // how much G-buffer occlusion darkens hits

// The camera's pre-exposure, as sky.fsh applies it.
uniform float exposureScale;
// Whether the sky is drawn at all; the fallback leaves the background black
// where PostProcess::DrawSky would.
uniform float skyStrength = 1.0;

// The sky chunk of the shared radiance model (see skyRadiance.glsl and
// PostProcess::DrawSky, which uploads the same uniforms from SkySettings).
#include "skyRadiance.glsl"

layout(location = 0) out vec4 fColor0;

// The upper bound of the march loop; maxSteps narrows it.
const int kMaxSteps = 128;
const int kRefineIterations = 6;
// Bounds the step of a ray running almost along the view.
const float kMinSinTheta = 0.1;
// Bounds how much of a surface seen edge-on a pixel may cover.
const float kMinFacing = 0.1;

// Schlick's approximation, the twin of Pbr.hpp's FresnelSchlick; SSR has no
// light direction, so the cosine is the view's against the normal.
vec3 fresnelSchlick(float vDotN, vec3 f0)
{
    const float cosine = clamp(vDotN, 0.0, 1.0);
    const float oneMinus = 1.0 - cosine;
    const float fifth = oneMinus * oneMinus * oneMinus * oneMinus * oneMinus;
    return f0 + ((vec3(1.0) - f0) * fifth);
}

// The march starts in front of the surface so its first samples do not land
// inside the very surface being shaded.
vec3 marchStart(vec3 position, vec3 normal)
{
    return position + normal * thickness;
}

float windowDepth(vec3 position)
{
    vec4 clip = gViewProjection * vec4(position, 1.0);
    if (clip.w <= 1e-6)
        return 0.0;  // behind the camera: not in front of anything
    return 0.5 * clip.z / clip.w + 0.5;
}

// The depth compare happens in window space, where perspective compresses
// depth with distance; the slack widens for the point's distance.
bool occludedByDepth(vec2 uv, vec3 position, float distance)
{
    float pointDepth = windowDepth(position);
    float storedDepth = texture(gDepthSampler, uv).r;
    float slack = thickness * depthBiasScale / max(distance * distance, 1e-6);
    return pointDepth > storedDepth + slack;
}

// A ray passing far behind a silhouette is occluded too; a hit has to go
// through the occluder's own surface.
bool crossesSurface(vec3 from, vec3 to, vec3 surfacePoint, vec3 surfaceNormal,
                    float pixelSize)
{
    if (dot(surfaceNormal, surfaceNormal) < 1e-8)
        return false;
    vec3 normal = normalize(surfaceNormal);
    float before = dot(from - surfacePoint, normal);
    float after = dot(to - surfacePoint, normal);
    // The depth slack reports a crossing late, the pixel grid late or early.
    bool startsInFront = before >= -(thickness + pixelSize);
    bool endsBehind = after < pixelSize && after < before;
    if (!startsInFront || !endsBehind)
        return false;
    vec3 crossing = mix(from, to, clamp(before / (before - after), 0.0, 1.0));
    float facing = dot(normalize(cameraPosition - surfacePoint), normal);
    float pixelOnSurface = pixelSize / max(facing, kMinFacing);
    return distance(crossing, surfacePoint) <=
           distance(from, to) + thickness + pixelOnSurface;
}

// false when the point is behind the camera; the caller range-checks the uv.
bool screenUv(vec3 position, out vec2 uv)
{
    vec4 clip = gViewProjection * vec4(position, 1.0);
    if (clip.w <= 1e-6)
        return false;
    uv = 0.5 * clip.xy / clip.w + 0.5;
    return true;
}

bool hitsVisibleSurface(vec3 from, vec3 to)
{
    vec2 uv;
    if (!screenUv(to, uv))
        return false;
    ivec2 texel = ivec2(uv * targetSize);
    return crossesSurface(from, to, texelFetch(gSampler4, texel, 0).xyz,
                          texelFetch(gSampler6, texel, 0).xyz,
                          pixelFootprint * length(to - cameraPosition));
}

// Bisect the segment between a clear sample and an occluded one.
void refineSegment(inout vec3 before, inout vec3 after)
{
    for (int i = 0; i < kRefineIterations; ++i)
    {
        vec3 mid = (before + after) * 0.5;
        vec2 uv;
        if (!screenUv(mid, uv) || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
            break;
        if (occludedByDepth(uv, mid, length(mid - cameraPosition)))
            after = mid;
        else
            before = mid;
    }
}

vec3 mirrorReflectance(vec2 uv, float vDotN)
{
    vec3 baseColor = texture(gSampler5, uv).rgb;
    vec2 metalRoughness = texture(gSampler7, uv).rg;
    // Rough surfaces scatter too much for a mirror march; the band keeps a
    // diffuse floor matte.
    float roughness = clamp(metalRoughness.y, 0.0, 1.0);
    float roughWeight = 1.0 - smoothstep(roughnessStart, roughnessEnd, roughness);
    // F0: the glTF dielectric-conductor mix, the twin of Pbr.hpp's
    // kDielectricReflectance.
    vec3 f0 = mix(vec3(0.04), baseColor, metalRoughness.x);
    return fresnelSchlick(vDotN, f0) * roughWeight;
}

vec3 skyAlong(vec3 direction)
{
    vec3 seen;
    bool belowHorizon;
    return SkyRadiance(direction, seen, belowHorizon) * exposureScale * skyStrength;
}

// A step can go behind a surface and leave past its edge, both ends clear.
// Searches for the edge and moves `to` to an occluded point before it.
bool occludedBeforeEdge(vec3 from, inout vec3 to)
{
    vec2 fromUv;
    vec2 toUv;
    if (!screenUv(from, fromUv) || !screenUv(to, toUv))
        return false;
    float surfaceDepth = texture(gDepthSampler, fromUv).r;
    float beyondDepth = texture(gDepthSampler, toUv).r;
    if (windowDepth(to) <= surfaceDepth || beyondDepth <= surfaceDepth)
        return false;
    float edgeDepth = (surfaceDepth + beyondDepth) * 0.5;
    vec3 onSurface = from;
    vec3 beyond = to;
    for (int i = 0; i < kRefineIterations; ++i)
    {
        vec3 mid = (onSurface + beyond) * 0.5;
        vec2 uv;
        if (!screenUv(mid, uv))
            return false;
        if (occludedByDepth(uv, mid, length(mid - cameraPosition)))
        {
            to = mid;
            return true;
        }
        if (texture(gDepthSampler, uv).r > edgeDepth)
            beyond = mid;
        else
            onSurface = mid;
    }
    return false;
}

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 normalData = texture(gSampler6, uv);

    // An empty G-buffer pixel: nothing reflects.
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewer = cameraPosition - position;
    float viewerDistance = length(toViewer);
    if (viewerDistance < 1e-6)
        discard;

    vec3 viewDir = normalize(toViewer);
    vec3 direction = reflect(-viewDir, normal);

    vec3 reflectance = mirrorReflectance(uv, max(dot(normal, viewDir), 1e-4));
    if (reflectance == vec3(0.0))
        discard;

    // A screen-constant step grown by the point's distance and by how closely
    // the ray follows the view; no step shrinks below a quarter of the
    // thickness, so the march escapes its surface.
    vec3 point = marchStart(position, normal);
    float travelled = 0.0;
    bool hit = false;
    vec3 lastClear = point;

    for (int i = 0; i < kMaxSteps; ++i)
    {
        if (i >= maxSteps)
            break;
        float pointDistance = length(point - cameraPosition);
        float sinTheta = length(cross(direction, point - cameraPosition)) / pointDistance;
        float stepLength = max(pixelFootprint * stepScale * pointDistance /
                                   max(sinTheta, kMinSinTheta),
                               thickness * 0.25);
        lastClear = point;
        point += direction * stepLength;
        travelled += stepLength;
        if (travelled > maxDistance)
            break;

        vec2 sampleUv;
        if (!screenUv(point, sampleUv) ||
            sampleUv.x < 0.0 || sampleUv.x > 1.0 ||
            sampleUv.y < 0.0 || sampleUv.y > 1.0)
            break;  // the ray left the screen: the sky takes it

        pointDistance = length(point - cameraPosition);
        vec3 before = lastClear;
        vec3 after = point;
        if (occludedByDepth(sampleUv, point, pointDistance) ||
            occludedBeforeEdge(before, after))
        {
            refineSegment(before, after);
            // Not the whole step: it can end where a curved surface has
            // already turned away.
            hit = hitsVisibleSurface(before, after);
            if (hit)
            {
                point = (before + after) * 0.5;
                break;
            }
        }
    }

    vec3 reflected = skyAlong(direction);
    if (hit)
    {
        vec2 hitUv;
        if (!screenUv(point, hitUv) ||
            hitUv.x < 0.0 || hitUv.x > 1.0 || hitUv.y < 0.0 || hitUv.y > 1.0)
            discard;
        // The hit's colour is the light target at the hit pixel: the surface
        // as rendered, not re-lit.
        vec3 hitColor = texture(gLightSampler, hitUv).rgb;
        // The light target holds no reflections yet, so a mirror would show
        // up black; the sky stands in for whatever it reflects.
        vec3 hitNormal = texture(gSampler6, hitUv).xyz;
        if (dot(hitNormal, hitNormal) > 1e-8)
        {
            hitNormal = normalize(hitNormal);
            hitColor += skyAlong(reflect(direction, hitNormal)) *
                        mirrorReflectance(hitUv, max(-dot(direction, hitNormal), 1e-4));
        }
        float distanceFade = 1.0 - smoothstep(fadeStart * maxDistance,
                                              fadeEnd * maxDistance, travelled);
        vec2 edge = abs(hitUv - 0.5) * 2.0;
        float edgeFade = 1.0 - smoothstep(screenFadeStart, 1.0, max(edge.x, edge.y));
        float occlusion = mix(1.0, texture(gSampler5, uv).a, occlusionStrength);
        reflected = mix(reflected, hitColor * occlusion, distanceFade * edgeFade);
    }
    fColor0 = vec4(reflected * reflectance, 0.0);
}
