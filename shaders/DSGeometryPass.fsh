#version 460 core

// Geometry pass: writes into the G-buffer everything the light shaders need
// for the metallic-roughness model (glTF 2.0).

in vec3 fN;  // normal
in vec2 UV;
in vec4 Position;  // position in world coordinates
in vec3 Tangent;
in float BitangentSign;

// Material textures; units are fixed in Material.
uniform sampler2D colTexSampler;         // 0: base color, sRGB
uniform sampler2D normTexSampler;        // 1: normal map
uniform sampler2D metalRoughTexSampler;  // 2: glTF: roughness in .g, metal in .b
uniform sampler2D occlusionTexSampler;   // 4: ambient occlusion in .r
uniform sampler2D emissiveTexSampler;    // last unit

// Material multipliers (glTF factors); default is a white dielectric.
uniform vec4 baseColorFactor = vec4(1.0);
// .x metallic, .y roughness.
uniform vec4 metallicRoughnessFactor = vec4(0.0, 0.5, 0.0, 0.0);
uniform vec3 emissiveColor;
uniform float exposureScale;  // camera pre-exposure, 2^(-EV100)

layout(location = 0) out vec4 fColor0;  // world position
layout(location = 1) out vec4 fColor1;  // base color + occlusion in .a (sRGB target)
layout(location = 2) out vec4 fColor2;  // normal
layout(location = 3) out vec4 fColor3;  // metal in .r, roughness in .g
layout(location = 4) out vec4 fColor4;  // emissive, linear, pre-exposed

vec3 CalcBumpedNormal()
{
    vec3 Normal = normalize(fN);
    vec3 tangent = Tangent - dot(Tangent, Normal) * Normal;
    // Without a tangent the normal map is unusable: fall back to the vertex normal.
    if (dot(tangent, tangent) < 1e-12)
        return Normal;
    vec3 Tangent1 = normalize(tangent);
    vec3 Bitangent = cross(Normal, Tangent1) * BitangentSign;
    vec3 BumpMapNormal = 2.0 * texture(normTexSampler, UV).xyz - vec3(1.0);
    mat3 TBN = mat3(Tangent1, Bitangent, Normal);
    return normalize(TBN * BumpMapNormal);
}

void main()
{
    fColor0 = Position;

    // Sampling an sRGB texture is already linear; the base color target SRGB8_ALPHA8
    // re-encodes on write (GL_FRAMEBUFFER_SRGB is enabled for the pass).
    vec3 baseColor = texture(colTexSampler, UV).rgb * baseColorFactor.rgb;
    float occlusion = texture(occlusionTexSampler, UV).r;
    fColor1 = vec4(baseColor, occlusion);

    fColor2 = vec4(CalcBumpedNormal(), 1.0);

    vec4 metalRough = texture(metalRoughTexSampler, UV);
    float metallic = clamp(metalRough.b * metallicRoughnessFactor.x, 0.0, 1.0);
    float roughness = clamp(metalRough.g * metallicRoughnessFactor.y, 0.0, 1.0);
    fColor3 = vec4(metallic, roughness, 0.0, 1.0);

    fColor4 = vec4(texture(emissiveTexSampler, UV).rgb * emissiveColor * exposureScale, 1.0);
}
