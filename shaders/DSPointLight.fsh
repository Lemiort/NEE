#version 460 core

// Отложенный точечный свет: лампа, светящая всё внутри своего радиуса.
// Стампильный проход ограничил рисование объёмом лампы, так что каждый
// фрагмент здесь — под лампой. Вклад только свой: эмиссия уже легла в
// целевой буфер света блитом из G-буфера.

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

uniform vec3 pointLightColor;  // цвет лампы (оттенок)
uniform float pointLightIntensity;  // интенсивность, кандалы
uniform vec3 s_vPointLightPos;  // позиция света
uniform float pointLightRadius;  // радиус затухания света
uniform float exposureScale;  // предэкспозиция камеры, 2^(-EV100)

layout(location = 0) out vec4 fColor0;

void main()
{
    // Экранные координаты пикселя в координаты текстуры G-буфера (0..1).
    vec2 uv = 0.5 * screenSpacePos.xy / screenSpacePos.w + 0.5;

    // Пустой пиксель G-буфера: геометрии нет, нормаль нулевая — светить
    // нечем, и зеркальная доля чёрной поверхности не дала бы блика на небе.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewerVec = fE - position;
    float viewerDistance = length(toViewerVec);
    // Фрагмент в точке камеры или в самой лампе: направление вырождено.
    if (viewerDistance < 1e-6)
        discard;
    vec3 toViewer = toViewerVec / viewerDistance;

    vec3 toLightVec = s_vPointLightPos - position;
    float distanceToLight = length(toLightVec);
    if (distanceToLight < 1e-6)
        discard;
    vec3 toLight = toLightVec / distanceToLight;

    // Обратный квадрат расстояния: кандалы переходят в освещённость в
    // люксах. Знаменатель зажат снизу, чтобы фрагмент у самой лампе не
    // переполнил half-float целевого буфера.
    float distanceSquared = max(distanceToLight * distanceToLight, 1e-4);
    // Smooth-окно гасит свет у границы радиуса: C1-гладко и в начале, и на
    // краю (производная обращается в ноль на обоих концах), поэтому свет
    // не обрывается резкой кромкой внутри стампильного объёма.
    float window = clamp(distanceToLight / max(pointLightRadius, 1e-4), 0.0, 1.0);
    window = 1.0 - window * window * window * window;
    window *= window;
    // Освещённость предэкспонируется камерой, чтобы солнечные значения
    // влезали в half-float целевого буфера света.
    float illuminance =
        pointLightIntensity / distanceSquared * window * exposureScale;

    // Cook-Torrance из pbr.glsl: рассеянное и зеркальное отражения, умноженные
    // внутри PbrReflectance на cos между нормалью и лучом. Базовый цвет уже
    // линейный (sRGB-декод при выборке). Occlusion в .a касается только
   // фонового света неба (шаг 6), не прямого.
    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = PbrReflectance(surface, normal, toViewer, toLight) *
                    pointLightColor * illuminance;

    fColor0 = vec4(radiance, 1.0);
}
