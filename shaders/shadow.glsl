#ifndef SHADOW_GLSL
#define SHADOW_GLSL

// Shared shadow sampling for the light shaders. The cores below take every
// input explicitly and declare no uniforms; the wrappers at the bottom read
// the includer's uniforms. Define kShadowCoresOnly before including for the
// cores only (the forward shader folds every shadow-casting source into one
// sampler2DArray), or kShadowUseCubeMap to select the cube wrapper instead
// of the 2D one (DSPointLight.fsh).
//
// The 2D cores cast percentage-closer soft shadows: a blocker search finds
// the occluder nearest the receiver, the sun's angular size times the
// occluder's depth gap sets the penumbra's width in texels, and the PCF
// window widens to it - floored at the plain 3x3 window, capped to bound
// the taps. A core fed texelsPerDepth <= 0 keeps the fixed window with no
// search (the spot lights' maps carry no cascade scale).

// Depth bias in map units (0..1 across the light's depth range): the
// constant part fights acne, the slope part scales with (1 - N.L)/N.L,
// where one texel's depth quantum covers a large world distance on
// grazing surfaces.
const float kShadowConstantBias = 0.001;
const float kShadowSlopeBias = 0.001;
// PCF radius in texels: the fixed 3x3 window's radius, and the floor the
// penumbra's width is raised to.
const float kShadowPcfRadius = 1.0;
// The widest PCF window's radius in texels: bounds the tap count a deep
// penumbra costs.
const float kShadowMaxPcfRadius = 4.0;
// The blocker search's reach in texels around the receiver's own texel.
const int kBlockerSearchRadius = 2;

// The directional shadow splits into this many cascades; the includer
// defines kShadowCascadeCount for its layout (the default is the
// engine's four, LightShadowMatrices.hpp).
#ifndef kShadowCascadeCount
#define kShadowCascadeCount 4
#endif

// The cross-fade band around an internal cascade boundary: this fraction
// of each neighbouring cascade's span, the weight ramping 0 to 1 across
// the band toward the higher cascade.
#ifndef kShadowCascadeFadeFraction
#define kShadowCascadeFadeFraction 0.15
#endif

// Which cascades a view depth samples and how the pair mixes. `splits`
// are the kShadowCascadeCount + 1 ordered boundary depths (distance
// along the camera's forward axis); the fragment's own cascade is the
// last one whose split is at or below the depth. Around each internal
// boundary a fade band - kShadowCascadeFadeFraction of each neighbouring
// span wide - samples the pair straddling it instead, the weight ramping
// 0 to 1 across the band toward the higher cascade; outside every band
// low and high are the fragment's own cascade and the weight is unused.
void ShadowCascadeSelection(float viewDepth,
                            const float splits[kShadowCascadeCount + 1],
                            out int low, out int high, out float weight) {
    int home = 0;
    for (int i = 1; i < kShadowCascadeCount; ++i) {
        if (viewDepth >= splits[i])
            home = i;
    }
    for (int j = 1; j < kShadowCascadeCount; ++j) {
        const float lowSpan = splits[j] - splits[j - 1];
        const float highSpan = splits[j + 1] - splits[j];
        const float bandLow =
            splits[j] - kShadowCascadeFadeFraction * lowSpan;
        const float bandHigh =
            splits[j] + kShadowCascadeFadeFraction * highSpan;
        if (viewDepth >= bandLow && viewDepth <= bandHigh) {
            low = j - 1;
            high = j;
            weight = (viewDepth - bandLow) / (bandHigh - bandLow);
            return;
        }
    }
    low = home;
    high = home;
    weight = 0.0;
}

// Dominant-axis face pick - the same rule hardware cube face selection
// uses (spec Table 8.19). Indices follow the cube map's face order
// (+X, -X, +Y, -Y, +Z, -Z), matching the render matrices. faceAim is the
// face's outward axis; imageRight/imageUp are its world-space image axes.
void ShadowCubeFaceBasis(vec3 dir, out int face, out vec3 faceAim,
                         out vec3 imageRight, out vec3 imageUp) {
    vec3 absDir = abs(dir);
    if (absDir.x >= absDir.y && absDir.x >= absDir.z) {
        if (dir.x > 0.0) {
            face = 0;
            faceAim = vec3(1.0, 0.0, 0.0);
            imageRight = vec3(0.0, 0.0, 1.0);
            imageUp = vec3(0.0, 1.0, 0.0);
        } else {
            face = 1;
            faceAim = vec3(-1.0, 0.0, 0.0);
            imageRight = vec3(0.0, 0.0, -1.0);
            imageUp = vec3(0.0, 1.0, 0.0);
        }
    } else if (absDir.y >= absDir.z) {
        if (dir.y > 0.0) {
            face = 2;
            faceAim = vec3(0.0, 1.0, 0.0);
            imageRight = vec3(-1.0, 0.0, 0.0);
            imageUp = vec3(0.0, 0.0, -1.0);
        } else {
            face = 3;
            faceAim = vec3(0.0, -1.0, 0.0);
            imageRight = vec3(-1.0, 0.0, 0.0);
            imageUp = vec3(0.0, 0.0, 1.0);
        }
    } else {
        if (dir.z > 0.0) {
            face = 4;
            faceAim = vec3(0.0, 0.0, 1.0);
            imageRight = vec3(-1.0, 0.0, 0.0);
            imageUp = vec3(0.0, 0.0, 1.0);
        } else {
            face = 5;
            faceAim = vec3(0.0, 0.0, -1.0);
            imageRight = vec3(1.0, 0.0, 0.0);
            imageUp = vec3(0.0, 1.0, 0.0);
        }
    }
}

// PCSS blocker search: the occluder nearest the receiver sets the
// penumbra's width, so the search walks the map's texels outward from the
// receiver's own and stops at the first ring holding one - a texel counts
// as an occluder below the same depth the PCF compares against. The
// winning ring's hit depths span the occluder; their midpoint is the
// average blocker depth. False when nothing occludes: the receiver stands
// in full sun and the search's taps were the fragment's whole shadow cost.
bool SearchBlockerDepth(sampler2D shadowMap, vec2 uv, vec2 texelSize,
                        float blockerDepthLimit, out float avgBlockerDepth) {
    // An occluder right under the receiver decides on its own.
    float centreDepth = texture(shadowMap, uv).r;
    if (centreDepth < blockerDepthLimit) {
        avgBlockerDepth = centreDepth;
        return true;
    }
    for (int ringRadius = 1; ringRadius <= kBlockerSearchRadius;
         ++ringRadius) {
        float ringMinDepth = 1.0;
        float ringMaxDepth = 0.0;
        int hits = 0;
        // Walk the ring's square perimeter once, corner to corner: each
        // of the four sides takes 2 * ringRadius steps, the step turning
        // a quarter turn per side.
        ivec2 offset = ivec2(-ringRadius, -ringRadius);
        ivec2 step = ivec2(1, 0);
        for (int side = 0; side < 4; ++side) {
            for (int walk = 0; walk < 2 * ringRadius; ++walk) {
                float depth =
                    texture(shadowMap, uv + vec2(offset) * texelSize).r;
                if (depth < blockerDepthLimit) {
                    ringMinDepth = min(ringMinDepth, depth);
                    ringMaxDepth = max(ringMaxDepth, depth);
                    hits++;
                }
                offset += step;
            }
            step = ivec2(-step.y, step.x);
        }
        if (hits > 0) {
            avgBlockerDepth = 0.5 * (ringMinDepth + ringMaxDepth);
            return true;
        }
    }
    avgBlockerDepth = 0.0;
    return false;
}

// The array map's blocker search: the same rings over one layer of a
// GL_TEXTURE_2D_ARRAY.
bool SearchBlockerDepth(sampler2DArray shadowMaps, vec2 uv, vec2 texelSize,
                        float blockerDepthLimit, int layer,
                        out float avgBlockerDepth) {
    float centreDepth =
        texture(shadowMaps, vec3(uv, float(layer))).r;
    if (centreDepth < blockerDepthLimit) {
        avgBlockerDepth = centreDepth;
        return true;
    }
    for (int ringRadius = 1; ringRadius <= kBlockerSearchRadius;
         ++ringRadius) {
        float ringMinDepth = 1.0;
        float ringMaxDepth = 0.0;
        int hits = 0;
        ivec2 offset = ivec2(-ringRadius, -ringRadius);
        ivec2 step = ivec2(1, 0);
        for (int side = 0; side < 4; ++side) {
            for (int walk = 0; walk < 2 * ringRadius; ++walk) {
                float depth = texture(shadowMaps,
                                      vec3(uv + vec2(offset) * texelSize,
                                           float(layer)))
                                  .r;
                if (depth < blockerDepthLimit) {
                    ringMinDepth = min(ringMinDepth, depth);
                    ringMaxDepth = max(ringMaxDepth, depth);
                    hits++;
                }
                offset += step;
            }
            step = ivec2(-step.y, step.x);
        }
        if (hits > 0) {
            avgBlockerDepth = 0.5 * (ringMinDepth + ringMaxDepth);
            return true;
        }
    }
    avgBlockerDepth = 0.0;
    return false;
}

// Fragment shadowing from a 2D light depth map: 1 = full light, 0 = fully
// occluded. Outside the map or beyond the light's near/far planes there is
// no shadow data, so the fragment counts as fully lit. The PCSS scale
// texelsPerDepth converts a depth gap to texels on this map (zero or
// negative keeps the fixed window); sunAngularSize is the sun's angular
// radius in radians.
float ShadowAtten2D(vec3 worldPos, vec3 normal, vec3 toLight,
                    mat4 lightVP, sampler2D shadowMap, float strength,
                    float sunAngularSize, float texelsPerDepth) {
    if (strength <= 0.0)
        return 1.0;

    vec4 clip = lightVP * vec4(worldPos, 1.0);
    if (clip.w <= 0.0)  // behind the light camera
        return 1.0;

    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    float depth = ndc.z * 0.5 + 0.5;

    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ||
        depth <= 0.0 || depth >= 1.0)
        return 1.0;

    float ndl = clamp(dot(normal, toLight), 0.0, 1.0);
    float bias = kShadowConstantBias +
                 kShadowSlopeBias * (1.0 - ndl) / max(ndl, 1e-4);

    vec2 texel = vec2(1.0) / vec2(textureSize(shadowMap, 0));

    // The window's radius in texels: the fixed window without a PCSS
    // scale, otherwise the penumbra's width - the sun's angular size
    // times the occluder's depth gap times the map's scale - floored at
    // the fixed window and capped to bound the taps.
    int radius = int(kShadowPcfRadius);
    if (texelsPerDepth > 0.0) {
        float blockerDepth;
        if (!SearchBlockerDepth(shadowMap, uv, texel, depth - bias,
                                blockerDepth))
            return 1.0;  // no occluder near the receiver: full sun
        const float penumbraTexels = sunAngularSize *
                                     (depth - blockerDepth) * texelsPerDepth;
        radius = int(min(max(penumbraTexels, kShadowPcfRadius),
                         kShadowMaxPcfRadius));
    }

    // PCF over the window's texels (NEAREST filtering: interpolation
    // would blur the per-texel depth comparison).
    float lit = 0.0;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            vec2 tapUv = uv + vec2(x, y) * texel;
            float stored = texture(shadowMap, tapUv).r;
            lit += stored >= depth - bias ? 1.0 : 0.0;
        }
    }
    const float tapCount = float((2 * radius + 1) * (2 * radius + 1));
    float pcf = lit / tapCount;

    return mix(1.0, pcf, strength);
}

// Same shadowing as ShadowAtten2D, but the map is layer baseLayer of a
// GL_TEXTURE_2D_ARRAY: the forward pass folds every shadow-casting source's
// map into one array so a single sampler type can live on one texture unit.
float ShadowAtten2DArray(vec3 worldPos, vec3 normal, vec3 toLight,
                         mat4 lightVP, sampler2DArray shadowMaps,
                         int baseLayer, float strength,
                         float sunAngularSize, float texelsPerDepth) {
    if (strength <= 0.0)
        return 1.0;

    vec4 clip = lightVP * vec4(worldPos, 1.0);
    if (clip.w <= 0.0)
        return 1.0;

    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    float depth = ndc.z * 0.5 + 0.5;

    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ||
        depth <= 0.0 || depth >= 1.0)
        return 1.0;

    float ndl = clamp(dot(normal, toLight), 0.0, 1.0);
    float bias = kShadowConstantBias +
                 kShadowSlopeBias * (1.0 - ndl) / max(ndl, 1e-4);

    vec2 texel = vec2(1.0) / vec2(textureSize(shadowMaps, 0).xy);

    int radius = int(kShadowPcfRadius);
    if (texelsPerDepth > 0.0) {
        float blockerDepth;
        if (!SearchBlockerDepth(shadowMaps, uv, texel, depth - bias,
                                baseLayer, blockerDepth))
            return 1.0;
        const float penumbraTexels = sunAngularSize *
                                     (depth - blockerDepth) * texelsPerDepth;
        radius = int(min(max(penumbraTexels, kShadowPcfRadius),
                         kShadowMaxPcfRadius));
    }

    float lit = 0.0;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            vec2 tapUv = uv + vec2(x, y) * texel;
            float stored =
                texture(shadowMaps, vec3(tapUv, float(baseLayer))).r;
            lit += stored >= depth - bias ? 1.0 : 0.0;
        }
    }
    const float tapCount = float((2 * radius + 1) * (2 * radius + 1));
    float pcf = lit / tapCount;

    return mix(1.0, pcf, strength);
}

// Cube shadowing for point lights: faceMatrices[6] are world-to-clip
// matrices in +X, -X, +Y, -Y, +Z, -Z order. Beyond the light's range the
// fragment counts as fully lit.
//
// Query directions are built by hand: the face matrices use a lookAt
// basis, while hardware cube parameterization (spec Table 8.19) rotates
// each face's image 180 degrees against it. imageUv is therefore computed
// in the render basis, and every PCF tap rebuilds the hardware-basis
// direction
//     q = aim - (2u-1)*imageRight - (2v-1)*imageUp,
// which hardware maps to exactly that face's (u, v).
float ShadowAttenCube(vec3 worldPos, vec3 normal, vec3 toLight,
                      const mat4 faceMatrices[6], samplerCube cubeMap,
                      vec3 lightPos, float strength) {
    if (strength <= 0.0)
        return 1.0;

    vec3 fromLight = worldPos - lightPos;
    float lightDistance = length(fromLight);
    if (lightDistance < 1e-6)  // at the lamp: degenerate direction
        return 1.0;
    vec3 dir = fromLight / lightDistance;

    int face;
    vec3 faceAim;
    vec3 imageRight;
    vec3 imageUp;
    ShadowCubeFaceBasis(dir, face, faceAim, imageRight, imageUp);

    vec4 clip = faceMatrices[face] * vec4(worldPos, 1.0);
    if (clip.w <= 0.0)
        return 1.0;

    vec3 ndc = clip.xyz / clip.w;
    float depth = ndc.z * 0.5 + 0.5;
    if (depth <= 0.0 || depth >= 1.0)
        return 1.0;

    float ndl = clamp(dot(normal, toLight), 0.0, 1.0);
    float bias = kShadowConstantBias +
                 kShadowSlopeBias * (1.0 - ndl) / max(ndl, 1e-4);

    // Face-image coordinates: tangential projection of dir (the faces are
    // 90-degree perspectives).
    vec2 imageUv = vec2(dot(imageRight, dir), dot(imageUp, dir)) /
                   max(dot(faceAim, dir), 1e-4) * 0.5 + 0.5;

    // 3x3 PCF over the face image. Taps past the edge clamp to it: a
    // neighbouring face covers different world directions, so borrowing
    // its depth would be worse than clamping.
    ivec2 faceSize = textureSize(cubeMap, 0);
    vec2 texel = 1.0 / vec2(faceSize);
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 tapUv = imageUv + vec2(x, y) * kShadowPcfRadius * texel;
            vec2 tangent = tapUv * 2.0 - 1.0;
            vec3 queryDir = faceAim - tangent.x * imageRight -
                            tangent.y * imageUp;
            float stored = texture(cubeMap, queryDir).r;
            lit += stored >= depth - bias ? 1.0 : 0.0;
        }
    }
    float pcf = lit / 9.0;

    return mix(1.0, pcf, strength);
}

// Cube shadowing packed into a texture array: one point light's six faces
// occupy layers [baseLayer, baseLayer + 6) of a GL_TEXTURE_2D_ARRAY (the
// forward pass needs a single sampler type that survives Material's
// per-draw rebinding). A face is a faceResolution square in the corner of
// an arrayResolution layer; faceScale = faceResolution / arrayResolution.
// One face texel equals one layer texel, so the PCF step is the layer
// texel step; taps past the face read the layers' pre-filled depth 1.0.
//
// OpenGL requires constant-length array parameters, so the includer
// defines kShadowCubeMatrixCount for its layout (the default is the
// forward pass's two point slots: twelve faces).
#ifndef kShadowCubeMatrixCount
#define kShadowCubeMatrixCount 12
#endif

float ShadowAttenCubeArray(vec3 worldPos, vec3 normal, vec3 toLight,
                           const mat4 faceMatrices[kShadowCubeMatrixCount],
                           int matrixBase,
                           sampler2DArray shadowMaps, int baseLayer,
                           vec3 lightPos, float strength, float faceScale) {
    if (strength <= 0.0)
        return 1.0;

    vec3 fromLight = worldPos - lightPos;
    float lightDistance = length(fromLight);
    if (lightDistance < 1e-6)
        return 1.0;
    vec3 dir = fromLight / lightDistance;

    int face;
    vec3 faceAim;
    vec3 imageRight;
    vec3 imageUp;
    ShadowCubeFaceBasis(dir, face, faceAim, imageRight, imageUp);

    vec4 clip =
        faceMatrices[matrixBase + face] * vec4(worldPos, 1.0);
    if (clip.w <= 0.0)
        return 1.0;

    vec3 ndc = clip.xyz / clip.w;
    float depth = ndc.z * 0.5 + 0.5;
    if (depth <= 0.0 || depth >= 1.0)
        return 1.0;

    float ndl = clamp(dot(normal, toLight), 0.0, 1.0);
    float bias = kShadowConstantBias +
                 kShadowSlopeBias * (1.0 - ndl) / max(ndl, 1e-4);

    vec2 imageUv = vec2(dot(imageRight, dir), dot(imageUp, dir)) /
                   max(dot(faceAim, dir), 1e-4) * 0.5 + 0.5;

    // The face image occupies [0, faceScale]^2 of the layer.
    vec2 layerUv = imageUv * faceScale;
    vec2 texel = vec2(1.0) / vec2(textureSize(shadowMaps, 0).xy);
    const int layer = baseLayer + face;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 tapUv = layerUv + vec2(x, y) * kShadowPcfRadius * texel;
            float stored =
                texture(shadowMaps, vec3(tapUv, float(layer))).r;
            lit += stored >= depth - bias ? 1.0 : 0.0;
        }
    }
    float pcf = lit / 9.0;

    return mix(1.0, pcf, strength);
}

#ifndef kShadowCoresOnly
// Wrappers over the includer's uniforms (see the file header).
#ifndef kShadowUseCubeMap
// The wrapper's light casts no soft shadows: no sun angular size or PCSS
// scale rides the includer's uniforms, so the core keeps its fixed window.
float ShadowAttenuation(vec3 worldPos, vec3 normal, vec3 toLight) {
    return ShadowAtten2D(worldPos, normal, toLight, lightVP,
                         shadowTexSampler, shadowStrength, 0.0, 0.0);
}
#else
float CubeShadowAttenuation(vec3 worldPos, vec3 normal, vec3 toLight) {
    return ShadowAttenCube(worldPos, normal, toLight, cubeLightVP,
                           cubeShadowMap, s_vPointLightPos, shadowStrength);
}
#endif
#endif

#endif  // SHADOW_GLSL
