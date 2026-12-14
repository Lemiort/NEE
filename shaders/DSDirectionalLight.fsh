#version 460 core

// Отложенный направленный свет: солнце или иной бесконечно далёкий источник.
// Полноэкранный треугольник покрывает весь экран, каждый фрагмент читает
// материал из G-буфера. Вклад только свой: эмиссия уже легла в целевой
// буфер света блитом из G-буфера.

in vec3 fE;  // камера в мировых координатах (из вершинного шейдера)
in vec4 screenSpacePos;  // позиция вершины в экранных координатах

#include "pbr.glsl"

// Пять целей G-буфера привязаны к единицам 4..8; шейдеру света нужны
// позиция, базовый цвет, нормаль и метал-раф. Эмиссия (единица 8) не
// нужна: она уже добавлена в целевой буфер света.
uniform sampler2D gSampler4;  // мировая позиция
uniform sampler2D gSampler5;  // базовый цвет (линейный после sRGB-декода) + occlusion в .a
uniform sampler2D gSampler6;  // нормаль в мировых координатах
uniform sampler2D gSampler7;  // metal в .r, roughness в .g

// Направление света: вектор «от света»; интенсивность — освещённость в
// люксах, цвет — оттенок.
uniform vec3 dirLightColor;
uniform float dirLightIntensity;
uniform vec3 dirLightDirection;
uniform float exposureScale;

layout(location = 0) out vec4 fColor0;

void main()
{
    // Экранные координаты пикселя в координаты текстуры G-буфера (0..1).
    vec2 uv = 0.5 * screenSpacePos.xy / screenSpacePos.w + 0.5;

    // Пустой пиксель G-буфера (небо): геометрии нет, нормаль нулевая —
    // светить нечем.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewerVec = fE - position;
    float viewerDistance = length(toViewerVec);
    // Фрагмент в точке камеры: направление взгляда вырождено.
    if (viewerDistance < 1e-6)
        discard;
    vec3 toViewer = toViewerVec / viewerDistance;

    // Направление на свет: normalize(-dirLightDirection), как в старом
    // шейдере. Вырожденное направление гасит свет, а не даёт NaN.
    float dirLength = length(dirLightDirection);
    if (dirLength < 1e-6)
        discard;
    vec3 toLight = -dirLightDirection / dirLength;

    // Освещённость в люксах предэкспонируется камерой, чтобы солнечные
    // значения влезали в half-float целевого буфера света.
    float illuminance = dirLightIntensity * exposureScale;

    // Cook-Torrance из pbr.glsl: рассеянное и зеркальное отражения, умноженные
    // внутри PbrReflectance на cos между нормалью и лучом. Базовый цвет уже
    // линейный (sRGB-декод при выборке). Occlusion в .a касается только
    // фонового света неба (шаг 6), не прямого.
    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = PbrReflectance(surface, normal, toViewer, toLight) *
                    dirLightColor * illuminance;

    fColor0 = vec4(radiance, 1.0);
}