#version 450

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aTangent;
layout(location = 3) in vec3 aBinormal;
layout(location = 4) in vec2 aUv0;
layout(location = 5) in vec2 aUv1;
layout(location = 6) in vec3 aLightDirInc;
layout(location = 7) in vec4 aColor;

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
	vec4 uCameraForward_PlanarMin;
	vec4 uSecondaryFogParams;
	vec4 uSecondaryFogColor;
} ubo;

layout(push_constant) uniform WorldPushConstants
{
	vec4 uTint;
	vec4 uDetailScales;     // xy = detail0, zw = detail1
	vec4 uBumpIllumScales;  // xy = bump, zw = illum
	vec4 uBaseUvScale;      // xy = scale, zw = offset
	vec4 uSpecColorStr;     // rgb = color, a = strength
	vec4 uEmissiveColor;    // rgb = emissive tint, a = lightmap_scale
	uint uFlags;
	uint pad0;
	uint pad1;
	uint pad2;
	int uObjLightIndex;
	uint uEnvTintPara;
	uint uEnvFresnelPacked;
	uint uExtraFlags;
} pc;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vTangent;
layout(location = 3) out vec3 vBinormal;
layout(location = 4) out vec2 vUv0;
layout(location = 5) out vec2 vUv1;
layout(location = 6) out vec3 vLightDirInc;
layout(location = 7) out vec4 vColor;

void main()
{
	vWorldPos = aPos;
	vNormal = aNormal;
	vTangent = aTangent;
	vBinormal = aBinormal;
	vUv0 = aUv0;
	vUv1 = aUv1;
	vLightDirInc = aLightDirInc;
	vColor = aColor;

	vec3 relPos = aPos - ubo.uCameraPos_FogStart.xyz;
	vec4 clip = ubo.uViewProj * vec4(relPos, 1.0);
	if ((pc.uFlags & 4u) != 0u && clip.w > 0.0)
	{
		clip.z = min(clip.z, clip.w * 0.9999);
	}
	gl_Position = clip;
}
