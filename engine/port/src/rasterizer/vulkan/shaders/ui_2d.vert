#version 450

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv0;
layout(location = 2) in vec2 inUv1;
layout(location = 3) in vec4 inColor;

layout(push_constant) uniform PushConstants
{
	vec4 viewportScaleOffset; // xy = 2/vw, 2/vh ; zw = -1, -1
	vec4 tint0;
	vec4 tint1;
	uint flags; // bit0=hasTex0, bit1=hasTex1, bits2..4=secondaryBlend(0=add,1=mul,2=sub,3=mul2x)
	uint pad0;
	uint pad1;
	uint pad2;
} pc;

layout(location = 0) out vec2 vUv0;
layout(location = 1) out vec2 vUv1;
layout(location = 2) out vec4 vColor;

void main()
{
	vec2 ndc = inPos * pc.viewportScaleOffset.xy + pc.viewportScaleOffset.zw;
	gl_Position = vec4(ndc.x, ndc.y, 0.0, 1.0);
	vUv0 = inUv0;
	vUv1 = inUv1;
	vColor = inColor;
}
