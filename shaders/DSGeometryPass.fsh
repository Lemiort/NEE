#version 460 core

// Геометрический проход: записывает в G-буфер всё, что нужно шейдерам света
// для модели metallic-roughness (glTF 2.0).

in vec3 fN;  // нормаль
in vec2 UV;
in vec4 Position;  // позиция в мировых координатах
in vec3 Tangent;

// Текстуры материала, единицы закреплены в Material.
uniform sampler2D colTexSampler;         // 0: базовый цвет, sRGB
uniform sampler2D normTexSampler;        // 1: карта нормалей
uniform sampler2D metalRoughTexSampler;  // 2: glTF: roughness в .g, metal в .b
uniform sampler2D occlusionTexSampler;   // 4: ambient occlusion в .r
uniform sampler2D emissiveTexSampler;    // последняя единица

// Множители материала (glTF factors); по умолчанию белый диэлектрик.
uniform vec4 baseColorFactor = vec4(1.0);
// .x metallic, .y roughness.
uniform vec4 metallicRoughnessFactor = vec4(0.0, 0.5, 0.0, 0.0);
uniform vec3 emissiveColor;
uniform float exposureScale;  // предэкспозиция камеры, 2^(-EV100)

layout(location = 0) out vec4 fColor0;  // мировая позиция
layout(location = 1) out vec4 fColor1;  // базовый цвет + occlusion в .a (sRGB-цель)
layout(location = 2) out vec4 fColor2;  // нормаль
layout(location = 3) out vec4 fColor3;  // metal в .r, roughness в .g
layout(location = 4) out vec4 fColor4;  // эмиссия, линейная, предэкспонирована

vec3 CalcBumpedNormal()
{
    vec3 Normal = normalize(fN);
    vec3 tangent = Tangent - dot(Tangent, Normal) * Normal;
    // Без тангенса карта нормалей не применима: остаётся нормаль вершины.
    if (dot(tangent, tangent) < 1e-12)
        return Normal;
    vec3 Tangent1 = normalize(tangent);
    vec3 Bitangent = cross(Tangent1, Normal);
    vec3 BumpMapNormal = 2.0 * texture(normTexSampler, UV).xyz - vec3(1.0);
    mat3 TBN = mat3(Tangent1, Bitangent, Normal);
    return normalize(TBN * BumpMapNormal);
}

void main()
{
    fColor0 = Position;

    // Выборка из sRGB-текстуры уже линейна; цель базового цвета SRGB8_ALPHA8
    // кодирует обратно при записи (GL_FRAMEBUFFER_SRGB включён на проход).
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
