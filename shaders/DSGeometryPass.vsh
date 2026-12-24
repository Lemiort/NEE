#version 460 core

uniform mat4 gWorld;
uniform mat4 gVC;
uniform mat4 mRotate;
in mat4 instanceWorld;
in mat4 instanceRotation;
uniform bool instanced;
// Material texture tiling: number of UV repeats per unit of the model.
// A vec4 because material vectors load as vec4; only .xy is used.
uniform vec4 uvScale = vec4(1.0);

                                                                             
in vec3 s_vPosition;
in vec4 s_vNormal;
in vec2 s_vUV;
in vec4 s_vTangent; // w: sign of the bitangent

#include "skinning.glsl"

 out vec3 Tangent;
 out float BitangentSign;
 out vec2 UV;
 out vec3 fN; // normal
 out vec4 Position;
 
void main()                                                                   
{                                                                             
	mat4 world = instanced ? instanceWorld : gWorld;
	mat4 normalMatrix = instanced ? instanceRotation : mRotate;
	vec3 position = SkinPosition(s_vPosition);
	vec3 normal = s_vNormal.xyz;
	vec3 tangent = s_vTangent.xyz;
	SkinNormalAndTangent(normal, tangent);
	gl_Position = gVC*world *vec4(position, 1.0);
	//gl_Position = gWorld *vec4(s_vPosition, 1.0);	
	fN = (normalMatrix * vec4(normal, 0.0)).xyz;
	//fL=-dLightDir;
	//fE=(gVC*gWorld*vec4(s_vCamPos,1)).xyz;
	UV=s_vUV * uvScale.xy;
	Position  = (world*vec4(position,1.0));

	/*float temp=length(-(gWorld*vec4(1,1,1,1.0)).xyz+pLightPos);
	power=pLightInt*pow(temp,-2);
	pL=(-(gWorld*vec4(1,1,1,1.0)).xyz+pLightPos);
	sR=((gWorld*vec4(1,1,1,1.0)).xyz-sLightPos);*/

	// No normalize: a zero tangent would give NaN; the fragment shader checks.
	Tangent=(normalMatrix * vec4(tangent, 0.0)).xyz;
	BitangentSign=s_vTangent.w;
}
