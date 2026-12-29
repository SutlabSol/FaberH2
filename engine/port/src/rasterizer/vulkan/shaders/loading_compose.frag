#version 450

layout(set = 0, binding = 0) uniform sampler2D uBg;
layout(set = 0, binding = 1) uniform sampler2D uSpin0;
layout(set = 0, binding = 2) uniform sampler2D uSpin1;
layout(set = 0, binding = 3) uniform sampler2D uSweep;
layout(set = 0, binding = 4) uniform sampler2D uPrevAccum;

layout(push_constant) uniform LoadingComposePC
{
	vec4 uParams0;     // x=progress, y=fadeOutAlpha, z=blueBoost, w=finalScale
	vec4 uUvScales;    // x=bgU1, y=bgV1, z=sweepU0, w=sweepDU
	vec4 uSpinAnglesF; // xyz=forward angles si=0..2, w=accumDecay
	vec4 uSpinAnglesR; // xyz=reverse angles si=0..2, w=spinSizeX (spW/640)
	vec4 uSpinScales;  // xyz=spinner_scale si=0..2, w=spinSizeY (spH/480)
	vec4 uMisc;        // x=zoomStrength (0.05), y=aspectFix, z=freshWeight, w=hasBg
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

vec2 rot2d(vec2 p, float ang)
{
	float c = cos(ang);
	float s = sin(ang);
	return vec2(p.x * c - p.y * s, p.x * s + p.y * c);
}

void main()
{
	// Base background: active top-left 640x480 subrect of Halo 2's 1024x512 DXT1 bitmap
	vec3 col = (pc.uMisc.w > 0.5) ? texture(uBg, vUv * pc.uUvScales.xy).rgb : vec3(0.0);

	float fadeOutAlpha = pc.uParams0.y;
	float fwdAlpha = (52.0 / 255.0) * fadeOutAlpha;
	float revAlpha = (68.0 / 255.0) * fadeOutAlpha;

	vec2 centered = vUv - vec2(0.5);
	centered.x *= pc.uMisc.y;
	vec2 halfSpinSize = vec2(pc.uSpinAnglesR.w, pc.uSpinScales.w) * 0.5;

	float af[3] = float[3](pc.uSpinAnglesF.x, pc.uSpinAnglesF.y, pc.uSpinAnglesF.z);
	float ar[3] = float[3](pc.uSpinAnglesR.x, pc.uSpinAnglesR.y, pc.uSpinAnglesR.z);
	float sc[3] = float[3](pc.uSpinScales.x, pc.uSpinScales.y, pc.uSpinScales.z);

	for (int si = 0; si < 3; si++)
	{
		vec2 p = centered / max(sc[si] * halfSpinSize, vec2(1e-4));
		vec2 uvF = rot2d(p, af[si]) * 0.5 + 0.5;
		if (uvF.x >= 0.0 && uvF.x <= 1.0 && uvF.y >= 0.0 && uvF.y <= 1.0)
		{
			col += texture(uSpin0, uvF).rgb * fwdAlpha;
		}
		vec2 uvR = rot2d(p, ar[si]) * 0.5 + 0.5;
		if (uvR.x >= 0.0 && uvR.x <= 1.0 && uvR.y >= 0.0 && uvR.y <= 1.0)
		{
			col += texture(uSpin1, uvR).rgb * revAlpha;
		}
	}

	// Exact Xbox NV2A loading_screen_sweep multiply pass (rasterizer_xbox_fog.cpp:1780-1792)
	float sweepU = pc.uUvScales.z + vUv.x * pc.uUvScales.w;
	float sweepY = texture(uSweep, vec2(sweepU, 0.5)).r;
	vec3 sweepMul = clamp(vec3(sweepY) + vec3(0.0, 0.0, pc.uParams0.z), 0.0, 1.0) * pc.uParams0.w;
	vec3 fresh = col * sweepMul;

	// Exact Xbox 4-tap radial outward zoom-blur temporal accumulation
	vec3 accum = fresh * pc.uMisc.z;
	if (pc.uSpinAnglesF.w > 0.001)
	{
		float zs = pc.uMisc.x * 2.0;
		vec3 zSum = vec3(0.0);
		for (int k = 0; k < 4; k++)
		{
			float off = 1.0 - float(k) * 0.25;
			float invS = 1.0 / (1.0 + zs * off);
			vec2 zUv = clamp((vUv - vec2(0.5)) * invS + vec2(0.5), vec2(0.0), vec2(1.0));
			zSum += texture(uPrevAccum, zUv).rgb;
		}
		accum += (zSum * 0.25) * pc.uSpinAnglesF.w;
	}

	outColor = vec4(clamp(accum, 0.0, 1.0), 1.0);
}
