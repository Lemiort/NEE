#version 460 core

// Отложенный прожектор: конус света от точечного источника — фонарь или
// проектор. Стампильный проход ограничил рисование объёмом конуса, а
// внутренний и внешний конусы смягчают край пучка. Вклад только свой:
// эмиссия уже легла в целевой буфер света блитом из G-буфера.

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

// Позиция и направление прожектора (вектор «от света»), цвет и сила в
// канделах, радиус затухания и косинусы внутреннего/внешнего конуса.
uniform vec3 sLightPos;
uniform vec3 sLightDir;
uniform vec3 sLightCol;
uniform float sLightIntensity;
uniform float sLightRadius;
uniform float sLightInnerCos;
uniform float sLightOuterCos;
uniform float exposureScale;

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

    vec3 toLightVec = sLightPos - position;
    float distanceToLight = length(toLightVec);
    if (distanceToLight < 1e-6)
        discard;
    vec3 toLight = toLightVec / distanceToLight;

    // Обратный квадрат расстояния: кандалы переходят в освещённость в
    // люксах. Знаменатель зажат снизу, чтобы фрагмент у самой лампе не
    // переполнил half-float целевого буфера.
    float distanceSquared = max(distanceToLight * distanceToLight, 1e-4);
    // Smooth-окно гасит свет у границы радиуса: C1-гладко и в начале, и на
    // краю, поэтому свет не обрывается резкой кромкой внутри стампильного
    // объёма.
    float window = clamp(distanceToLight / max(sLightRadius, 1e-4), 0.0, 1.0);
    window = 1.0 - window * window * window * window;
    window *= window;

    // Сужение по углу пучка: smoothstep между внутренним и внешним конусом
    // даёт мягкий край. Ось прожектора сравнивается с направлением «от
    // света» к фрагменту; вырожденное направление гасит свет, а не даёт NaN.
    float cone = 0.0;
    float dirLength = length(sLightDir);
    if (dirLength > 1e-6) {
        float beamCos = dot(-toLight, sLightDir / dirLength);
        cone = smoothstep(sLightOuterCos, sLightInnerCos, beamCos);
    }

    // Освещённость предэкспонируется камерой, чтобы солнечные значения
    // влезали в half-float целевого буфера света.
    float illuminance =
        sLightIntensity / distanceSquared * window * cone * exposureScale;

    // Cook-Torrance из pbr.glsl: рассеянное и зеркальное отражения, умноженные
    // внутри PbrReflectance на cos между нормалью и лучом. Базовый цвет уже
    // линейный (sRGB-декод при выборке). Occlusion в .a касается только
    // фонового света неба (шаг 6), не прямого.
    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = PbrReflectance(surface, normal, toViewer, toLight) *
                    sLightCol * illuminance;

    fColor0 = vec4(radiance, 1.0);
}