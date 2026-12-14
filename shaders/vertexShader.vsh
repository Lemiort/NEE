#version 460 core

// Прямой проход: вершинный шейдер передаёт материалу базовые векторы,
// а фрагментный шейдер сам считает свет для всех источников из буфера.
uniform mat4 gWorld;
uniform mat4 gVC;
uniform mat4 mRotate;
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;

in vec3 s_vPosition;
in vec4 s_vNormal;
in vec2 s_vUV;
in vec3 s_vTangent;
uniform vec3 s_vCamPos;

// Тайлинг текстур материала: число повторов UV на единицу модели.
// vec4, потому что векторы материала загружаются как vec4; используется .xy.
uniform vec4 uvScale = vec4(1.0);

out vec3 fN; //нормаль
out vec3 Tangent; //тангенс, как в DSGeometryPass.vsh
out vec2 UV; //тайловые UV
out vec3 fE; //вектор взгляда
out vec3 fPosition; //позиция в мировых координатах

void main()
{
    mat4 world;
    mat4 normalMatrix;
    if (instanced) {
        // Instance-матрица уже включает мировое положение, gWorld не умножаем.
        world = instanceWorld;
        normalMatrix = instanceRotation;
    } else {
        world = gWorld;
        normalMatrix = mRotate;
    }

    // Нормаль и тангенс переводятся в мировое пространство,
    // чтобы фрагментный шейдер мог построить TBN для нормал-мэпа.
    // Нормализует фрагментный шейдер: нулевой тангенс (модель без тангенсов)
    // здесь дал бы NaN.
    vec4 normalWorld = vec4(s_vNormal.xyz, 0.0);
    vec4 tangentWorld = vec4(s_vTangent, 0.0);

    fN = (normalMatrix * normalWorld).xyz;
    Tangent = (normalMatrix * tangentWorld).xyz;
    UV = s_vUV * uvScale.xy;
    fPosition = (world * vec4(s_vPosition, 1.0)).xyz;
    fE = s_vCamPos - fPosition;

    gl_Position = gVC * world * vec4(s_vPosition, 1.0);
}