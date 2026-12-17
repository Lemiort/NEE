#version 460 core

// Прямой проход: Cook-Torrance (pbr.glsl) по всем источникам из буфера
// ForwardLights, те же формулы, что и в отложенных шейдерах света.

in vec3 fN;  // нормаль
in vec3 Tangent;  // тангенс
in vec2 UV;
in vec3 fE;  // вектор от точки к камере
in vec3 fPosition;  // позиция в мировых координатах

#include "pbr.glsl"
#include "ambient.glsl"

uniform sampler2D colTexSampler;         // 0: базовый цвет, sRGB
uniform sampler2D normTexSampler;        // 1: карта нормалей
uniform sampler2D metalRoughTexSampler;  // 2: glTF: roughness в .g, metal в .b
uniform sampler2D occlusionTexSampler;   // 4: ambient occlusion в .r
uniform sampler2D emissiveTexSampler;    // последняя единица

uniform vec4 baseColorFactor = vec4(1.0);
uniform vec4 metallicRoughnessFactor = vec4(0.0, 0.5, 0.0, 0.0);
uniform vec3 emissiveColor;
uniform float opacity;
// Предэкспозиция камеры, 2^(-EV100): HDR-свет остаётся в half-float цели.
uniform float exposureScale;
// Фоновый свет (небо): освещённость в люксах, SkyIrradiance.
uniform vec3 skyIrradiance[kAmbientCoefficients];

// Источник света, как его раскладывает ForwardLightBuffer (std430).
const int kDirectionalLight = 0;
const int kPointLight = 1;
const int kSpotLight = 2;
struct ForwardLight
{
    vec4 positionType;    // xyz позиция, w тип
    vec4 directionRange;  // xyz направление луча (единичное), w радиус
    vec4 colorIntensity;  // rgb оттенок, a кандалы или люксы
    vec4 cone;            // x cos внутреннего, y cos внешнего конуса
};
layout(std430, binding = 0) readonly buffer ForwardLights
{
    ForwardLight lights[];
};
uniform int forwardLightCount;

out vec4 fColor;

vec3 CalcBumpedNormal()
{
    vec3 N = normalize(fN);
    vec3 tangent = Tangent - dot(Tangent, N) * N;
    // Без тангенса карта нормалей не применима: остаётся нормаль вершины.
    if (dot(tangent, tangent) < 1e-12)
        return N;
    vec3 T = normalize(tangent);
    vec3 B = cross(T, N);
    vec3 bump = 2.0 * texture(normTexSampler, UV).xyz - vec3(1.0);
    return normalize(mat3(T, B, N) * bump);
}

// Smooth-окно у границы радиуса, как в DSPointLight.fsh.
float RangeWindow(float distanceToLight, float radius)
{
    float w = clamp(distanceToLight / max(radius, 1e-4), 0.0, 1.0);
    w = 1.0 - w * w * w * w;
    return w * w;
}

void main()
{
    vec3 normal = CalcBumpedNormal();
    float viewerDistance = length(fE);
    vec3 toViewer = viewerDistance > 1e-6 ? fE / viewerDistance : normal;
    vec4 metalRough = texture(metalRoughTexSampler, UV);
    PbrSurface surface = PbrSurface(
        texture(colTexSampler, UV).rgb * baseColorFactor.rgb,
        clamp(metalRough.b * metallicRoughnessFactor.x, 0.0, 1.0),
        clamp(metalRough.g * metallicRoughnessFactor.y, 0.0, 1.0));

    vec3 radiance = vec3(0.0);
    for (int i = 0; i < forwardLightCount; ++i) {
        ForwardLight light = lights[i];
        int type = int(light.positionType.w + 0.5);
        vec3 tint = light.colorIntensity.rgb;
        float intensity = light.colorIntensity.a;
        vec3 toLight;
        float illuminance;
        if (type == kDirectionalLight) {
            toLight = -light.directionRange.xyz;
            illuminance = intensity;
        } else {
            vec3 toLightVec = light.positionType.xyz - fPosition;
            float distanceToLight = length(toLightVec);
            if (distanceToLight < 1e-6)
                continue;
            toLight = toLightVec / distanceToLight;
            float distanceSquared = max(distanceToLight * distanceToLight, 1e-4);
            illuminance = intensity / distanceSquared *
                          RangeWindow(distanceToLight, light.directionRange.w);
            if (type == kSpotLight) {
                float beamCos = dot(-toLight, light.directionRange.xyz);
                illuminance *= smoothstep(light.cone.y, light.cone.x, beamCos);
            }
        }
        radiance += PbrReflectance(surface, normal, toViewer, toLight) * tint *
                    illuminance;
    }
    // Фоновый свет неба, приглушённый occlusion, как в DSAmbient.fsh.
    radiance += AmbientRadiance(surface, normal, toViewer, skyIrradiance) *
                texture(occlusionTexSampler, UV).r;
    radiance += texture(emissiveTexSampler, UV).rgb * emissiveColor;
    fColor = vec4(radiance * exposureScale, opacity);
}
