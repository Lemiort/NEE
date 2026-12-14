// The light that reaches a surface from all around: the sky's, or a
// constant, as nine spherical-harmonic coefficients of irradiance (lux).
// include/SkyLighting.hpp and src/SkyLighting.cpp compute the same in C++,
// step for step, and tests compare the two: change both together.
// #include "pbr.glsl" before this file.

const int kAmbientCoefficients = 9;

// The irradiance on a surface facing `normal` (unit length), never negative.
vec3 IrradianceAt(vec3 coefficients[kAmbientCoefficients], vec3 normal)
{
    const vec3 d = normal;
    vec3 sum = coefficients[0] * 0.282095;
    sum += coefficients[1] * (0.488603 * d.y);
    sum += coefficients[2] * (0.488603 * d.z);
    sum += coefficients[3] * (0.488603 * d.x);
    sum += coefficients[4] * (1.092548 * d.x * d.y);
    sum += coefficients[5] * (1.092548 * d.y * d.z);
    sum += coefficients[6] * (0.315392 * (3.0 * d.z * d.z - 1.0));
    sum += coefficients[7] * (1.092548 * d.x * d.z);
    sum += coefficients[8] * (0.546274 * (d.x * d.x - d.y * d.y));
    return max(sum, vec3(0.0));
}

// Karis' analytic fit of the split-sum environment BRDF: scale and bias of
// F0.
vec2 EnvironmentBrdf(float roughness, float nDotV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    const vec4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// The light (nits) the surface reflects toward the viewer from the ambient
// light, before occlusion and exposure.
vec3 AmbientRadiance(PbrSurface surface, vec3 normal, vec3 toViewer,
                     vec3 coefficients[kAmbientCoefficients])
{
    const float nDotV = max(dot(normal, toViewer), kMinViewCosine);
    const float roughness =
        clamp(surface.roughness, kMinPbrRoughness, kMaxRoughness);
    const vec3 f0 =
        mix(vec3(kDielectricReflectance), surface.baseColor, surface.metallic);
    const vec2 brdf = EnvironmentBrdf(roughness, nDotV);
    // The fit's bias dips just below zero for dark F0; reflectance cannot.
    const vec3 specular = max(f0 * brdf.x + vec3(brdf.y), vec3(0.0));
    // Rough surfaces gather their reflection from around the normal, smooth
    // ones from the mirror direction.
    const vec3 mirror = reflect(-toViewer, normal);
    const vec3 reflected =
        normalize(mix(mirror, normal, roughness * roughness));
    const vec3 diffuse =
        surface.baseColor * (1.0 - surface.metallic) * (vec3(1.0) - specular);
    return (diffuse * IrradianceAt(coefficients, normal) +
            specular * IrradianceAt(coefficients, reflected)) / kPi;
}
