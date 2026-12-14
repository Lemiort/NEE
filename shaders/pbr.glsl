// The light model of physically based materials (glTF 2.0 metallic-roughness),
// for shaders to #include. include/Pbr.hpp and src/Pbr.cpp compute the same in
// C++, step for step, and tests compare the two: change both together.

// A surface as the metallic-roughness model describes it. baseColor is
// linear; metallic and roughness are in [0, 1], roughness as artists set it
// (its square is the GGX width).
struct PbrSurface
{
    vec3 baseColor;
    float metallic;
    float roughness;
};

const float kPi = 3.14159265358979;
// The smallest roughness lighting uses: below it the specular highlight of a
// point light is narrower than a pixel and too bright for half floats.
const float kMinPbrRoughness = 0.045;
// What a dielectric reflects head-on (F0 of glass, plastic, skin: about 4%).
const float kDielectricReflectance = 0.04;
// The floor of the viewer's cosine: a viewer at the horizon would divide by
// zero.
const float kMinViewCosine = 1e-4;
// The largest roughness: the GGX width alpha is the square of roughness.
const float kMaxRoughness = 1.0;

// The GGX (Trowbridge-Reitz) distribution of microfacet normals, for the
// cosine between the normal and the half vector and width alpha.
float DistributionGgx(float nDotH, float alpha)
{
    const float a2 = alpha * alpha;
    const float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d);
}

// The height-correlated Smith visibility term, G / (4 n.l n.v).
float VisibilitySmithGgxCorrelated(float nDotV, float nDotL, float alpha)
{
    const float a2 = alpha * alpha;
    const float gv = nDotL * sqrt(max(nDotV * nDotV * (1.0 - a2) + a2, 0.0));
    const float gl = nDotV * sqrt(max(nDotL * nDotL * (1.0 - a2) + a2, 0.0));
    return 0.5 / (gv + gl);
}

// Schlick's approximation of the Fresnel reflectance.
vec3 FresnelSchlick(float vDotH, vec3 f0)
{
    const float cosine = clamp(vDotH, 0.0, 1.0);
    // The fifth power by multiplying, not by pow.
    const float oneMinus = 1.0 - cosine;
    const float fifth = oneMinus * oneMinus * oneMinus * oneMinus * oneMinus;
    return f0 + ((vec3(1.0) - f0) * fifth);
}

// The light the surface reflects toward `toViewer` per unit of light arriving
// from `toLight`, times the cosine of the light's angle: f(v, l) (n.l). All
// three directions are unit length; light from below the surface gives 0.
vec3 PbrReflectance(PbrSurface surface, vec3 normal, vec3 toViewer,
                    vec3 toLight)
{
    const float nDotL = dot(normal, toLight);
    if (nDotL <= 0.0) {
        return vec3(0.0);
    }
    // The viewer at the horizon would divide by zero.
    const float nDotV = max(dot(normal, toViewer), kMinViewCosine);
    const vec3 h = normalize(toViewer + toLight);
    const float nDotH = clamp(dot(normal, h), 0.0, 1.0);
    const float vDotH = clamp(dot(toViewer, h), 0.0, 1.0);
    const float roughness =
        clamp(surface.roughness, kMinPbrRoughness, kMaxRoughness);
    const float alpha = roughness * roughness;
    const vec3 f0 =
        mix(vec3(kDielectricReflectance), surface.baseColor, surface.metallic);
    const vec3 fresnel = FresnelSchlick(vDotH, f0);
    const vec3 specular =
        fresnel * (DistributionGgx(nDotH, alpha) *
                   VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha));
    const vec3 diffuse =
        (vec3(1.0) - fresnel) * (1.0 - surface.metallic) *
        surface.baseColor / kPi;
    return (diffuse + specular) * nDotL;
}