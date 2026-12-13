#ifndef PBR_HPP_INCLUDED
#define PBR_HPP_INCLUDED

#include <glm/ext/vector_float3.hpp>

// The light model of physically based materials (glTF 2.0 metallic-roughness):
// a Cook-Torrance specular lobe with the GGX distribution, height-correlated
// Smith visibility and Schlick's Fresnel, over a Lambert diffuse.
// shaders/pbr.glsl computes the same; tests compare the two.

// A surface as the metallic-roughness model describes it. baseColor is
// linear; metallic and roughness are in [0, 1], roughness as artists set it
// (its square is the GGX width).
struct PbrSurface {
    glm::vec3 baseColor{1.0F};
    float metallic{0.0F};
    float roughness{0.5F};
};

// The smallest roughness lighting uses: below it the specular highlight of a
// point light is narrower than a pixel and too bright for half floats.
inline constexpr float kMinPbrRoughness = 0.045F;
// What a dielectric reflects head-on (F0 of glass, plastic, skin: about 4%).
inline constexpr float kDielectricReflectance = 0.04F;

// The GGX (Trowbridge-Reitz) distribution of microfacet normals, for the
// cosine between the normal and the half vector and width alpha.
[[nodiscard]] float DistributionGgx(float nDotH, float alpha);
// The height-correlated Smith visibility term, G / (4 n.l n.v).
[[nodiscard]] float VisibilitySmithGgxCorrelated(float nDotV, float nDotL,
                                                 float alpha);
// Schlick's approximation of the Fresnel reflectance.
[[nodiscard]] glm::vec3 FresnelSchlick(float vDotH, const glm::vec3& f0);
// The light the surface reflects toward `toViewer` per unit of light arriving
// from `toLight`, times the cosine of the light's angle: f(v, l) (n.l). All
// three directions are unit length; light from below the surface gives 0.
[[nodiscard]] glm::vec3 PbrReflectance(const PbrSurface& surface,
                                       const glm::vec3& normal,
                                       const glm::vec3& toViewer,
                                       const glm::vec3& toLight);

#endif  // PBR_HPP_INCLUDED
