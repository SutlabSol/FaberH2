#version 450

layout(location = 0) in vec3 aPos;

struct DynLight
{
	vec4 pos_invRadius;
	vec4 color_type;
	vec4 dir_spotCos;
};

struct ObjLight
{
	vec4 ambient;
	vec4 keyDir;
	vec4 keyCol;
	vec4 rimDir;
	vec4 rimCol;
};

layout(set = 0, binding = 0) uniform FrameUBO
{
	mat4 uViewProj;
	vec4 uCameraPos_FogStart;
	vec4 uFogColor_FogDensity;
	vec4 uSunDir_Pad;
	vec4 uFogPlane;
	vec4 uPlanarFogColor_MaxDensity;
	vec4 uPlanarFogParams;
	vec4 uSkyFogColor;
	vec4 uLightCounts;
	DynLight uDynLights[16];
	ObjLight uObjLights[128];
	mat4 uLightViewProj;
	vec4 uShadowParams;
} ubo;

void main()
{
	gl_Position = ubo.uLightViewProj * vec4(aPos, 1.0);
}
