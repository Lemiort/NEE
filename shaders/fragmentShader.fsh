#version 460 core


in vec3 fN;//направление нормали
in vec3 fL;//направление направленного света
in vec3 fE;//направление взгляда
in vec2 UV;

 in vec3 pL;//направление точечного света
 in float power;//сила точечного света
 in vec3 sR;//направление прожектора
 //in vec3 sLD;

 in vec3 Tangent;
// текстура
uniform sampler2D colTexSampler;
uniform sampler2D normTexSampler;
uniform sampler2D specTexSampler;
uniform vec3 dLightCol;
uniform vec3 pLightCol;
uniform vec3 sLightCol;
uniform vec3 sLightDir;

uniform float dLightInt;
uniform float sLightInt;
uniform float sLightCutoff;
uniform float opacity;
// The camera's pre-exposure: every light and emissive term below is scaled by
// 2^(-EV100) so the frame's HDR light stays inside the half-float target.
uniform float exposureScale;
uniform sampler2D emissiveTexSampler;
uniform vec3 emissiveColor;

out vec4 fColor;

// normalize() of a zero vector is NaN; a zero direction lights nothing.
vec3 SafeNormalize(vec3 v)
{
	float len = length(v);
	return len > 1e-6 ? v / len : vec3(0.0);
}

vec4 CalcBaseLight(vec3 dir,vec3 Normal, vec3 color)
{
	vec3 N=(Normal);
	vec3 L=SafeNormalize(dir);
	vec3 E=SafeNormalize(-fE);
	vec3 H=SafeNormalize(E+L);
	float diffuse_intensity=max(dot(N,L),0.0);
	float spec_intensity=pow(max(dot(N,H),0.0),300);
	vec4 result=vec4(color, 0.0)*(diffuse_intensity*texture(colTexSampler, UV)+spec_intensity*texture(specTexSampler, UV));
	
	return result;
}

vec4 CalcSpotLight(vec3 dir,vec3 Normal, vec3 color)
{
	if(length(dir) <= 1e-6 || length(sR) <= 1e-6)
		return vec4(0.0);
	vec3 N=(Normal);
	vec3 R=normalize(sR);
	vec3 L=-R;
	vec3 E=SafeNormalize(-fE);
	vec3 H=SafeNormalize(E+L);
	float diffuse_intensity=max(dot(N,L),0.0);
	float spec_intensity=pow(max(dot(N,H),0.0),300);
	float SpotFactor=dot(R,normalize(dir));
	if(SpotFactor <= sLightCutoff)
		return vec4(0.0);
	vec4 result=vec4(sLightInt*color, 0.0)*(diffuse_intensity*texture(colTexSampler, UV)+spec_intensity*texture(specTexSampler, UV));
	return result*(1.0 - (1.0 - SpotFactor) * 1.0/(1.0 - sLightCutoff));
}

vec3 CalcBumpedNormal()
{
	vec3 Normal = normalize(fN);
	vec3 Tangent1 = normalize(Tangent);
	Tangent1 = normalize(Tangent1 - dot(Tangent1, Normal) * Normal);
	vec3 Bitangent = cross(Tangent1, Normal);
	vec3 BumpMapNormal = texture(normTexSampler, UV).xyz;
	BumpMapNormal = 2.0 * BumpMapNormal - vec3(1.0, 1.0, 1.0);
	vec3 NewNormal;
	mat3 TBN = mat3(Tangent1, Bitangent, Normal);
	NewNormal = TBN * BumpMapNormal;
	NewNormal = normalize(NewNormal);
	return NewNormal;
}


void main()
{
	vec3 Normal=CalcBumpedNormal();
	//vec3 Normal=normalize(fN);
	//направленный свет
	vec4 dirLightColor=CalcBaseLight(fL,Normal,dLightCol)*dLightInt;
	//точечный свет
	vec4 pointLightColor=CalcBaseLight(pL,Normal,pLightCol)*power;
	//свет прожектора
	vec4 spotLightColor=CalcSpotLight(sLightDir,Normal,sLightCol);
	fColor=pointLightColor+dirLightColor+spotLightColor;
	fColor.rgb+=texture(emissiveTexSampler, UV).rgb*emissiveColor;
	fColor.rgb*=exposureScale;
	fColor.a=opacity;
	//fColor=vec4(Tangent,1.0);
	/*if(fColor.x==0 && fColor.y==0 && fColor.z==0) 
	{
		fColor=vec4(1.0,0.01,0.01,0.5);
	}*/
}
