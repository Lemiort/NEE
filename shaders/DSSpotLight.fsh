#version 460 core



in vec3 fN;//нормалька
in vec2 UV;//координаты текстуры
in vec3 fE;//направление взгляда

in vec3 Tangent;//тангент для нормали

in vec4 screenSpacePos;//позиция точки в экранных координатах
//in vec4 pointLightPos;//позиция света в мировых координата


uniform vec3 sLightCol;//цвет
uniform float sLightIntensity;//интенсивность, кандалы
uniform vec3 sLightPos;//позиция света
uniform vec3 sLightDir;//направление света
uniform float sLightCutoff; //cutoff
uniform float exposureScale;//предэкспозиция камеры, 2^(-EV100)


// текстура
uniform sampler2D colTexSampler;
uniform sampler2D normTexSampler;
uniform sampler2D specTexSampler;

uniform sampler2D gSampler4; //world pos
uniform sampler2D gSampler5; //diffuse
uniform sampler2D gSampler6; //normal
uniform sampler2D gSampler7; //uv
uniform sampler2D gSampler8; //specular




layout(location = 0) out vec4 fColor0;



vec2 CalcTexCoord()//считаем позицию света на текустуре
{
	//vec3 ProjCoords = position.xyz / position.w;
	vec3 ProjCoords = screenSpacePos.xyz/screenSpacePos.w;
    vec2 UVCoords;
    //UVCoords.x = 0.5 * ProjCoords.x + 0.5;
    //UVCoords.y = 0.5 * ProjCoords.y + 0.5;
	UVCoords.x = 0.5 * ProjCoords.x + 0.5;
    UVCoords.y = 0.5 * ProjCoords.y + 0.5;
	return UVCoords;
}

/*
vec4 CalcPointLight(mat4 lightColor)
{

	vec2 screenPosUV = CalcTexCoord();
	vec4 screenPos= texture(gSampler4, screenPosUV);//позиция точки на экране
	if(screenPos  == vec4 (0.0,0.0,0.0,0.0))
		return vec4(0.0);
	else
	{
		
		float distance = distance(screenPos.xyz,s_vPointLightPos.xyz);
		
		vec3 N = texture(gSampler6, screenPosUV).xyz;//нормаль
		vec3 L = normalize(-(screenPos.xyz - s_vPointLightPos.xyz));//направление света
		vec3 E = normalize(-fE);//направление взгляда
		vec3 H = normalize(E+L);
		
		float diffuse_intensity=max(dot(N,L),0.0);
		float spec_intensity=pow(max(dot(N,H),0.0),1);
		
		float attenuation = distance * distance;
		//attenuation = max(1.0, attenuation);
		
		//vec4 result =texture(gSampler8, screenPosUV);
		vec4 result;
		result=pointLightIntensity*lightColor*(diffuse_intensity*texture(gSampler5, screenPosUV)+spec_intensity*texture(gSampler8, screenPosUV));

		return result / attenuation;
	}
}*/

vec4 CalcSpotLight(vec3 color)
{

	vec2 screenPosUV = CalcTexCoord();
	vec4 screenPos= texture(gSampler4, screenPosUV);//позиция точки на экране в мировых координатах
	if(screenPos  == vec4 (0.0,0.0,0.0,0.0))
		return vec4(0.0);
	else
	{
		vec3 N = texture(gSampler6, screenPosUV).xyz;//нормаль
		vec3 R=normalize(screenPos.xyz - sLightPos);//направление света прожектора в данной точке
		vec3 L=-R;
		vec3 E=normalize(fE-screenPos.xyz);
		vec3 H=normalize(E+L);
		float diffuse_intensity=max(dot(N,L),0.0);
		float spec_intensity=pow(max(dot(N,H),0.0),300);
		float SpotFactor=dot(R,normalize(sLightDir));
		
		if(SpotFactor > sLightCutoff)
		{
			vec4 result=vec4(sLightIntensity*color, 0.0)*(diffuse_intensity*texture(gSampler5, screenPosUV)+spec_intensity*texture(gSampler8, screenPosUV));
			return result*exposureScale*(1.0 - (1.0 - SpotFactor) * 1.0/(1.0 - sLightCutoff));
		}
		else
		{
			return vec4(0.0,0.0,0.0,0.0);
		}
	}
}

void main()
{
	
	//fColor0= CalcBaseLight(normalize(pointLightPos-gl_FragCoord).xyz, fN, pointLightColor);
	fColor0 = CalcSpotLight(sLightCol);
	
	/*vec2 screenPosUV = CalcTexCoord();
	vec4 screenPos= texture(gSampler4, screenPosUV);//позиция точки на экране
	fColor0 = vec4(normalize(screenPos.xyz - sLightPos),1.0);*/
	fColor0.a = 1.0;

}
