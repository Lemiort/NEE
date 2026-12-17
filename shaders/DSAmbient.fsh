#version 460 core

// Отложенный фоновый свет: свет неба (или постоянный) со всех сторон, как
// девять коэффициентов сферических гармоник освещённости. Полноэкранный
// треугольник (вершинный шейдер DSDirectionalLight.vsh), каждый фрагмент
// читает материал из G-буфера; occlusion из .a базового цвета гасит его.

in vec3 fE;  // камера в мировых координатах
in vec4 screenSpacePos;  // позиция вершины в экранных координатах

#include "pbr.glsl"
#include "ambient.glsl"

uniform sampler2D gSampler4;  // мировая позиция
uniform sampler2D gSampler5;  // базовый цвет + occlusion в .a
uniform sampler2D gSampler6;  // нормаль в мировых координатах
uniform sampler2D gSampler7;  // metal в .r, roughness в .g

// Освещённость фона в люксах (SkyIrradiance), предэкспозиция камеры.
uniform vec3 skyIrradiance[kAmbientCoefficients];
uniform float exposureScale;

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = 0.5 * screenSpacePos.xy / screenSpacePos.w + 0.5;

    // Пустой пиксель (небо): нормаль нулевая.
    vec4 normalData = texture(gSampler6, uv);
    if (dot(normalData.xyz, normalData.xyz) < 1e-8)
        discard;

    vec3 position = texture(gSampler4, uv).xyz;
    vec4 base = texture(gSampler5, uv);
    vec2 metalRoughness = texture(gSampler7, uv).rg;

    vec3 normal = normalize(normalData.xyz);
    vec3 toViewerVec = fE - position;
    float viewerDistance = length(toViewerVec);
    if (viewerDistance < 1e-6)
        discard;
    vec3 toViewer = toViewerVec / viewerDistance;

    PbrSurface surface = PbrSurface(base.rgb, metalRoughness.x, metalRoughness.y);
    vec3 radiance = AmbientRadiance(surface, normal, toViewer, skyIrradiance) *
                    base.a;
    fColor0 = vec4(radiance * exposureScale, 1.0);
}
