// What the dots of a group look like, one entry per part of its mesh.
// Mirrors DotMaterial in src/InstanceGroup.cpp.
struct DotMaterial {
    vec3 color;  // linear
    float occlusion;
    vec3 emission;  // in nits
    float metallic;
    float roughness;
    float shareEnd;
};
layout(std430, binding = 6) readonly buffer DotMaterials {
    DotMaterial dotMaterials[];
};
