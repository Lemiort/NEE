#version 460 core

// Deferred screen-space reflections: a world-space march along the
// reflection ray takes the light accumulation target's own colour at the hit
// pixel, or the sky where the march leaves the screen. The pass renders into
// a scratch target it owns and folds it into the light target with one
// additive blend, so the march never samples a bound draw buffer.
// The scratch's alpha marks the reflected pixels — 1 where the march wrote
// a colour, 0 where it discarded — so the temporal blend can gate its
// output on them; the fold reads the colour alone.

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

// The temporal jitter: whether the ray jitters at all, the frame counter
// the hash mixes in, the offset's magnitude, and the camera basis the
// pixel-space offset steers the direction with. The twins of
// ScreenSpaceReflections.cpp's JitterOffset and of the pass's upload of
// the view matrix's rows.
uniform bool jitterEnabled = false;
uniform uint frameIndex = 0;
uniform float jitterScale = 1.0;
uniform vec3 cameraRight = vec3(1.0, 0.0, 0.0);
uniform vec3 cameraUp = vec3(0.0, 1.0, 0.0);

// The march starts this far in front of a surface; depthBiasScale scales
// that thickness into the world tolerance the depth compare allows.
uniform float thickness = 0.1;
uniform float depthBiasScale = 0.1;

// The camera's clip range: the slack converts its world tolerance into
// window depth through the projection's dw/dd = f*n/((f-n)*d*d) factor.
uniform float nearPlane = 0.1;
uniform float farPlane = 1000.0;

// The tolerance's widen term: it grows by this fraction of the point's
// distance, so the slack grows where the reconstruction noise does. Zero
// keeps the tolerance constant with distance.
uniform float slackWidenScale = 0.0;

// Full reflection weight below roughnessStart, none by roughnessEnd.
uniform float roughnessStart = 0.45;
uniform float roughnessEnd = 0.75;

// The hit blur kernel: a coherence filter smearing the lit hit colour by
// a couple of pixels to hide the march's hit disagreement between
// neighbouring pixels — not the prefiltered-environment blur the main
// plan's decision 5 rejected: it blurs the already-lit hit colour, not a
// BRDF lobe, and needs no prefiltered radiance. The radius in pixels is
// the roughness times hitBlurScale, stretched by the hit's fraction of
// maxDistance and clamped to hitBlurMaxRadius; roughness zero collapses
// the kernel to its centre tap, so true mirrors stay sharp.
uniform float hitBlurScale = 8.0;
uniform float hitBlurDistanceStretch = 1.0;
uniform float hitBlurMaxRadius = 3.0;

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
const int kMaxSteps = 64;
const int kRefineIterations = 6;

// The floor of the gap ratio in the depth-aware step cap: a step inside
// the band shrinks by at least this fraction of its length.
const float kMinStepScale = 0.25;

// The hit blur kernel: a fixed normalised cross of five taps, the twin of
// ScreenSpaceReflections.hpp's kHitBlurKernelOffsets and
// kHitBlurKernelWeights. The offsets are unit vectors the blur radius
// scales into pixels; the weights sum to one, so the blurred colour
// conserves the hit's energy.
const int kHitBlurTapCount = 5;
const vec2 kHitBlurOffsets[5] = vec2[5](vec2(0.0), vec2(1.0, 0.0),
                                        vec2(-1.0, 0.0), vec2(0.0, 1.0),
                                        vec2(0.0, -1.0));
const float kHitBlurWeights[5] = float[5](0.4, 0.15, 0.15, 0.15, 0.15);

// The 32-bit final mix the jitter hashes with: the twin of
// ScreenSpaceReflections.cpp's JitterHash, the same one
// particle_update.vsh seeds its randomness with.
uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// The sub-pixel jitter offset in pixels: the pixel's coordinates hashed
// mixed with the frame counter, nested so the counter decorrelates the
// coordinates, scaled by the jitter's magnitude — the twin of
// ScreenSpaceReflections.cpp's JitterOffset. Each component lands within
// half a pixel times the scale, so the direction the offset steers
// moves by at most that much angle per axis.
vec2 jitterOffset(ivec2 screenCoord, uint frame, float scale)
{
    uint hash = Hash(uint(screenCoord.x) ^
                     Hash(uint(screenCoord.y) ^ frame));
    float u = float(hash & 0xFFFFU) / 65535.0;
    float v = float(hash >> 16) / 65535.0;
    return vec2(u - 0.5, v - 0.5) * scale;
}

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

// Window depth compresses with distance as dw/dd = f*n/((f-n)*d*d): the
// factor that converts a world length at distance d into window depth. A
// degenerate projection (far <= near) has no positive factor and gives
// zero, so the window quantities derived through it fall to zero.
float windowDepthPerWorldUnit(float distance)
{
    float depthSpan = farPlane - nearPlane;
    return depthSpan > 0.0
               ? nearPlane * farPlane /
                     (depthSpan * max(distance * distance, 1e-6))
               : 0.0;
}

// The depth compare at one sample, from a single fetch of the stored
// depth: the point is occluded when its window depth runs past the stored
// surface plus the slack, and the gap is the window depth the point keeps
// in front of that surface, negative once it runs behind.
bool occludedByDepth(vec2 uv, vec3 position, float distance, out float gap)
{
    vec4 clip = gViewProjection * vec4(position, 1.0);
    if (clip.w <= 1e-6)
    {
        gap = 0.0;  // behind the camera: not in front of anything
        return false;
    }
    float pointDepth = 0.5 * clip.z / clip.w + 0.5;
    float storedDepth = texture(gDepthSampler, uv).r;
    gap = storedDepth - pointDepth;
    // A degenerate projection (far <= near) has no positive conversion
    // factor; the slack falls to zero and the compare runs strict.
    float worldTolerance =
        thickness * depthBiasScale * (1.0 + distance * slackWidenScale);
    float slack = worldTolerance * windowDepthPerWorldUnit(distance);
    return pointDepth > storedDepth + slack;
}

bool occludedByDepth(vec2 uv, vec3 position, float distance)
{
    float gap;
    return occludedByDepth(uv, position, distance, gap);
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

// Bisect the segment between the last clear sample and the first hit.
vec3 refineHit(vec3 before, vec3 after)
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
    return (before + after) * 0.5;
}

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 normalData = texture(gSampler6, uv);
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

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

    // The jitter: each frame samples a slightly different ray, so the
    // accumulation averages the march's stepping noise. The offset is in
    // pixels; the camera basis turns it into a direction nudge scaled by
    // the pixel footprint, at most half a pixel times jitterScale of
    // angle per axis.
    if (jitterEnabled)
    {
        vec2 jitter = jitterOffset(ivec2(floor(gl_FragCoord.xy)),
                                   frameIndex, jitterScale);
        direction = normalize(direction +
                              (cameraRight * jitter.x + cameraUp * jitter.y) *
                                  pixelFootprint);
    }

    // Rough surfaces scatter too much for a mirror march; the band keeps a
    // diffuse floor matte.
    float roughness = clamp(metalRoughness.y, 0.0, 1.0);
    float roughWeight = 1.0 - smoothstep(roughnessStart, roughnessEnd, roughness);
    if (roughWeight <= 0.0)
        discard;

    // F0: the glTF dielectric-conductor mix, the twin of Pbr.hpp's
    // kDielectricReflectance.
    vec3 f0 = mix(vec3(0.04), base.rgb, metalRoughness.x);
    vec3 reflectance = fresnelSchlick(max(dot(normal, viewDir), 1e-4), f0);

    // A screen-constant step grown by the point's distance; no step shrinks
    // below a quarter of the thickness, so the march escapes its surface.
    // Steps also shrink by the depth gap's ratio when the sample they leave
    // sits inside the band above the surface, so neighbouring pixels
    // resolve a crossing at consistent depth differences instead of
    // disagreeing about where a coarse step crossed.
    vec3 point = marchStart(position, normal);
    float travelled = 0.0;
    bool hit = false;
    vec3 lastClear = point;
    // The gap ratio for the step leaving the last clear sample; the first
    // step leaves it unscaled, nothing having been sampled yet.
    float stepRatio = 1.0;

    for (int i = 0; i < kMaxSteps; ++i)
    {
        if (i >= maxSteps)
            break;
        float pointDistance = length(point - cameraPosition);
        float stepLength =
            max(max(pixelFootprint * stepScale * pointDistance,
                    thickness * 0.25) * stepRatio,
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
        float gap;
        if (occludedByDepth(sampleUv, point, pointDistance, gap))
        {
            hit = true;
            point = refineHit(lastClear, point);
            break;
        }
        // The gap at this clear sample caps the step leaving it: the band
        // is a thickness of window depth, and inside it the ratio shrinks
        // the step, floored at kMinStepScale. A degenerate projection has
        // no positive band and leaves the step unscaled.
        float band = thickness * windowDepthPerWorldUnit(pointDistance);
        stepRatio = band > 0.0 ? clamp(gap / band, kMinStepScale, 1.0) : 1.0;
    }

    if (hit)
    {
        vec2 hitUv;
        if (!screenUv(point, hitUv) ||
            hitUv.x < 0.0 || hitUv.x > 1.0 || hitUv.y < 0.0 || hitUv.y > 1.0)
            discard;
        float hitDistance = length(point - cameraPosition);
        // The hit's colour is the light target around the hit pixel: the
        // surface as rendered, not re-lit. The kernel smears it by the
        // blur radius — the roughness scaled, stretched by the hit's
        // fraction of the march's budget, clamped — so neighbouring
        // pixels' disagreeing hits land as a soft patch rather than lone
        // dots. Roughness zero gives a zero radius: the taps collapse
        // onto the hit pixel and true mirrors stay sharp.
        float blurRadius = clamp(
            roughness * hitBlurScale *
                (1.0 + hitDistance / maxDistance * hitBlurDistanceStretch),
            0.0, hitBlurMaxRadius);
        vec2 blurStep = blurRadius / targetSize;
        vec3 hitColor = vec3(0.0);
        float blurWeight = 0.0;
        for (int i = 0; i < kHitBlurTapCount; ++i)
        {
            vec2 tapUv = hitUv + kHitBlurOffsets[i] * blurStep;
            if (tapUv.x < 0.0 || tapUv.x > 1.0 || tapUv.y < 0.0 ||
                tapUv.y > 1.0)
                continue;
            hitColor += texture(gLightSampler, tapUv).rgb * kHitBlurWeights[i];
            blurWeight += kHitBlurWeights[i];
        }
        // Taps that leave the screen are dropped and the rest
        // renormalised; if every tap is dropped, the clamped centre tap
        // stands alone.
        hitColor = blurWeight > 0.0 ? hitColor / blurWeight
                                    : texture(gLightSampler, hitUv).rgb;
        float distanceFade = 1.0 - smoothstep(fadeStart * maxDistance,
                                              fadeEnd * maxDistance, hitDistance);
        vec2 edge = abs(hitUv - 0.5) * 2.0;
        float edgeFade = 1.0 - smoothstep(screenFadeStart, 1.0, max(edge.x, edge.y));
        float occlusion = mix(1.0, base.a, occlusionStrength);
        float weight = roughWeight * distanceFade * edgeFade * occlusion;
        // The alpha marks the pixel as reflected: the temporal blend gates
        // its output on it, the fold ignores it.
        fColor0 = vec4(hitColor * reflectance * weight, 1.0);
    }
    else
    {
        // A miss: take the sky the ray would have flown into.
        vec3 seen;
        bool belowHorizon;
        vec3 sky = SkyRadiance(direction, seen, belowHorizon) * exposureScale *
                   skyStrength;
        // The distance fade does not apply to the sky; the edge fade still
        // keeps border pixels from showing the march's unreliability.
        vec2 edge = abs(uv - 0.5) * 2.0;
        float edgeFade = 1.0 - smoothstep(screenFadeStart, 1.0, max(edge.x, edge.y));
        fColor0 = vec4(sky * reflectance * roughWeight * edgeFade, 1.0);
    }
}
