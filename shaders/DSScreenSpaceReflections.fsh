#version 460 core

// Deferred screen-space reflections: for every pixel with geometry, march the
// reflection ray through the G-buffer's depth and take what it hits — the
// light accumulation target's own colour at the hit pixel (the surface exactly
// as it appears on screen, sunlit, lamp-lit and emissive included), or the
// sky where the march leaves the screen. The pass renders into a scratch
// target it owns and folds it into the light target with one additive blend
// (ScreenSpaceReflections::Render), so the march never samples a bound draw
// buffer.

// The fullscreen triangle passes no uv, so the shader derives it from its own
// coordinates over the target size.
uniform vec2 targetSize;

// The light passes bind the G-buffer's five targets on units 4..8 (position,
// base color, normal, metal-rough, emissive). This pass reads the first four
// on units 4..7 — emissive is not read, it already reaches the light target
// through the G-buffer — and binds the depth texture on unit 8 and the light
// accumulation target on unit 9.
uniform sampler2D gSampler4;  // world position
uniform sampler2D gSampler5;  // base color (linear after sRGB decode) + occlusion in .a
uniform sampler2D gSampler6;  // world-space normal
uniform sampler2D gSampler7;  // metal in .r, roughness in .g
uniform sampler2D gDepthSampler;  // window-space depth, 0 near 1 far
uniform sampler2D gLightSampler;  // the light accumulation target, pre-exposed

// The view-projection of the frame that filled the G-buffer; the reprojection
// maps a march point back to the screen.
uniform mat4 gViewProjection;

uniform vec3 cameraPosition;

// The world-space size of one pixel at unit distance, and the march's budget.
uniform float pixelFootprint;
uniform int maxSteps = 48;
uniform float maxDistance = 10.0;
uniform float stepScale = 1.0;

// The thickness bias: how far in front of the surface the march starts, and
// the slack the depth compare gives. depthBiasScale turns the world thickness
// into window depth, which compresses with distance (the camera's near and
// far planes set the rate).
uniform float thickness = 0.1;
uniform float depthBiasScale = 0.1;

// The roughness band: reflections carry full weight below roughnessStart and
// fade out to none by roughnessEnd.
uniform float roughnessStart = 0.45;
uniform float roughnessEnd = 0.75;

// The fades and the occlusion attenuation of the reflection weight.
uniform float fadeStart = 0.9;  // distance fade: reflections start to fade at...
uniform float fadeEnd = 1.0;  // ...this fraction of maxDistance and are gone
uniform float screenFadeStart = 0.8;  // screen-edge fade: start at this |uv-0.5| fraction
uniform float occlusionStrength = 1.0;  // how much G-buffer occlusion darkens hits

// The sky's pre-exposure, as sky.fsh applies it: the fallback's radiance is
// HDR light like every other, so it leaves pre-exposed.
uniform float exposureScale;
// Whether the sky is drawn at all: PostProcess::DrawSky leaves the background
// black when the sky is off, and the fallback must leave it black too.
uniform float skyStrength = 1.0;

// The sky chunk of the shared radiance model (see skyRadiance.glsl and
// PostProcess::DrawSky, which uploads the same uniforms from SkySettings).
#include "skyRadiance.glsl"

layout(location = 0) out vec4 fColor0;

// The upper bound of the march loop; maxSteps narrows it.
const int kMaxSteps = 64;
// The binary refinement's bisections between the last clear sample and the
// first hit.
const int kRefineIterations = 6;

// Schlick's approximation of the Fresnel reflectance, the twin of
// PbrReflectance's in pbr.glsl and FresnelSchlick in Pbr.hpp; that chunk is
// not included here because both define kPi. SSR has no light direction, so
// the cosine is the view's against the normal rather than the half vector.
// Keep them in step.
vec3 fresnelSchlick(float vDotN, vec3 f0)
{
    const float cosine = clamp(vDotN, 0.0, 1.0);
    // The fifth power by multiplying, not by pow.
    const float oneMinus = 1.0 - cosine;
    const float fifth = oneMinus * oneMinus * oneMinus * oneMinus * oneMinus;
    return f0 + ((vec3(1.0) - f0) * fifth);
}

// Where the march starts: just in front of the surface along its normal, so
// the first samples do not land inside the very surface being shaded.
vec3 marchStart(vec3 position, vec3 normal)
{
    return position + normal * thickness;
}

// Does the point hide behind the surface at this screen position? The
// perspective divide makes window depth nonlinear, so the compare happens
// there: the point's depth against the stored one, with the thickness as
// slack, widened for the point's distance because window depth compresses
// with distance.
bool occludedByDepth(vec2 uv, vec3 position, float distance)
{
    vec4 clip = gViewProjection * vec4(position, 1.0);
    if (clip.w <= 1e-6)
        return false;  // behind the camera: not in front of anything
    float pointDepth = 0.5 * clip.z / clip.w + 0.5;
    float storedDepth = texture(gDepthSampler, uv).r;
    float slack = thickness * depthBiasScale / max(distance * distance, 1e-6);
    return pointDepth > storedDepth + slack;
}

// Reprojection: a world-space point back to screen uv; false when the point
// is behind the camera. The caller range-checks the uv.
bool screenUv(vec3 position, out vec2 uv)
{
    vec4 clip = gViewProjection * vec4(position, 1.0);
    if (clip.w <= 1e-6)
        return false;
    uv = 0.5 * clip.xy / clip.w + 0.5;
    return true;
}

// The binary refinement between the last clear sample and the first hit: the
// crossing sits between them, so bisect the segment, keeping `before` clear
// and `after` occluded, and take the midpoint of the final bracket.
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

    // An empty G-buffer pixel: no geometry, zero normal — nothing reflects.
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewer = cameraPosition - position;
    float viewerDistance = length(toViewer);
    if (viewerDistance < 1e-6)
        discard;

    vec3 viewDir = normalize(toViewer);
    vec3 direction = reflect(-viewDir, normal);

    // Rough surfaces scatter too much for a mirror march to mean anything;
    // the band fades reflections in with roughness so a diffuse floor stays
    // matte.
    float roughness = clamp(metalRoughness.y, 0.0, 1.0);
    float roughWeight = 1.0 - smoothstep(roughnessStart, roughnessEnd, roughness);
    if (roughWeight <= 0.0)
        discard;

    // Reflectance: F0 is the glTF dielectric-conductor mix, scaled by the
    // base color for the conductor share (the twin of Pbr.hpp's
    // kDielectricReflectance); the Fresnel at the surface's own angle.
    vec3 f0 = mix(vec3(0.04), base.rgb, metalRoughness.x);
    vec3 reflectance = fresnelSchlick(max(dot(normal, viewDir), 1e-4), f0);

    // The march: a screen-constant step, its world length grown by the
    // point's distance from the camera so each step covers about the same
    // screen area, bounded by maxSteps steps and maxDistance world units. No
    // step shrinks below a quarter of the thickness, so the march always
    // escapes the surface it started from.
    vec3 point = marchStart(position, normal);
    float travelled = 0.0;
    bool hit = false;
    vec3 lastClear = point;

    for (int i = 0; i < kMaxSteps; ++i)
    {
        if (i >= maxSteps)
            break;
        float pointDistance = length(point - cameraPosition);
        float stepLength = max(pixelFootprint * stepScale * pointDistance,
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
        if (occludedByDepth(sampleUv, point, pointDistance))
        {
            hit = true;
            point = refineHit(lastClear, point);
            break;
        }
    }

    if (hit)
    {
        vec2 hitUv;
        if (!screenUv(point, hitUv) ||
            hitUv.x < 0.0 || hitUv.x > 1.0 || hitUv.y < 0.0 || hitUv.y > 1.0)
            discard;
        // The hit's colour is what the light accumulation target shows at the
        // hit pixel: the surface as rendered, not re-lit.
        vec3 hitColor = texture(gLightSampler, hitUv).rgb;
        // The fades: reflections thin out as the hit gets far, near the
        // screen edge where the march cannot resolve what lies off-frame, and
        // by the reflecting surface's own occlusion — crevices reflect less.
        float hitDistance = length(point - cameraPosition);
        float distanceFade = 1.0 - smoothstep(fadeStart * maxDistance,
                                              fadeEnd * maxDistance, hitDistance);
        vec2 edge = abs(hitUv - 0.5) * 2.0;
        float edgeFade = 1.0 - smoothstep(screenFadeStart, 1.0, max(edge.x, edge.y));
        float occlusion = mix(1.0, base.a, occlusionStrength);
        float weight = roughWeight * distanceFade * edgeFade * occlusion;
        fColor0 = vec4(hitColor * reflectance * weight, 0.0);
    }
    else
    {
        // A miss: the ray left the screen or ran out of steps, so take the
        // sky it would have flown into, pre-exposed as sky.fsh draws it, or
        // nothing at all where the sky is not drawn.
        vec3 seen;
        bool belowHorizon;
        vec3 sky = SkyRadiance(direction, seen, belowHorizon) * exposureScale *
                   skyStrength;
        // The distance fade does not apply to the sky; the screen-edge fade
        // still keeps border pixels from showing the march's unreliability.
        vec2 edge = abs(uv - 0.5) * 2.0;
        float edgeFade = 1.0 - smoothstep(screenFadeStart, 1.0, max(edge.x, edge.y));
        fColor0 = vec4(sky * reflectance * roughWeight * edgeFade, 0.0);
    }
}
