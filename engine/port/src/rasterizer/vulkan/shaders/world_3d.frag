#version 450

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
	vec4 uPlanarFogParams; // x=planar_max_depth, y=planar_max_distance, z=sky_fog_alpha, w=atmo_max_density
	vec4 uSkyFogColor;     // rgb=sky_fog_color_adjusted
	vec4 uLightCounts;     // x=dyn_light_count, y=obj_light_count
	DynLight uDynLights[16];
	ObjLight uObjLights[128];
	mat4 uLightViewProj;
	vec4 uShadowParams; // x=enabled, y=texelSize(1/1024), z=darkening, w=bias
	vec4 uCameraForward_PlanarMin; // xyz=camera forward, w=planar_min_distance
	vec4 uSecondaryFogParams;      // x=sec_min, y=sec_max, z=sec_max_density, w=planar_eye_depth_f
	vec4 uSecondaryFogColor;       // rgb=sec_color, w=fog_mode
} ubo;

layout(set = 0, binding = 1) uniform sampler2DShadow uShadowMap;
layout(set = 0, binding = 2) uniform sampler2D uSceneRefractTex;

layout(set = 1, binding = 0) uniform sampler2D uDiffuseTex;
layout(set = 1, binding = 1) uniform sampler2D uLightmapTex;
layout(set = 1, binding = 2) uniform sampler2D uBumpTex;
layout(set = 1, binding = 3) uniform sampler2D uDetail0Tex;
layout(set = 1, binding = 4) uniform sampler2D uDetail1Tex;
layout(set = 1, binding = 5) uniform sampler2D uIllumTex;
layout(set = 1, binding = 6) uniform samplerCube uEnvMapTex;

layout(push_constant) uniform WorldPushConstants
{
	vec4 uTint;
	vec4 uDetailScales;     // xy = detail0, zw = detail1
	vec4 uBumpIllumScales;  // xy = bump, zw = illum
	vec4 uBaseUvScale;      // xy = scale, zw = offset
	vec4 uSpecColorStr;     // rgb = color, a = strength
	vec4 uEmissiveColor;    // rgb = emissive tint, a = lightmap_scale
	uint uFlags;
	// bit0=hasDiffuse, bit1=hasLightmap2D, bit2=isSky, bit3=alphaTest,
	// bit4=isAdditive, bit5=useVertexLight, bit6=hasBump, bit7=hasDetail0,
	// bit8=hasDetailBlend, bit9=hasIllum, bit10=hasSpecMaskInAlpha, bit11=hasIncidentDir,
	// bit12=addOneOne, bit13=hasEnvMap, bit14=unlit, bit15=lumaAlpha, bit16=multiLayerTrans
	// bit17=hasChangeColor, bit18=isEmblemOverlay, bit19=highEnvReflect, bit20=hasCubeMap, bit21=isDecalMul
	// bit22=isDecalDoubleMul, bit23=isDecalMax, bit24=emblemAltOff, bit25=activeCamo
	uint uChangeColor0;
	uint uChangeColor1;
	uint uChangeColor2;
	int uObjLightIndex;
	uint uEnvTintPara;
	uint uEnvFresnelPacked;
	uint uExtraFlags;
} pc;

vec3 unpackRgb24(uint c)
{
	return vec3(
		float((c >> 16) & 0xFFu) / 255.0,
		float((c >> 8) & 0xFFu) / 255.0,
		float(c & 0xFFu) / 255.0);
}

vec3 evalIllum3Channel(vec3 maskRgb)
{
	return maskRgb.r * pc.uEmissiveColor.rgb
		+ maskRgb.g * unpackRgb24(pc.uChangeColor0)
		+ maskRgb.b * unpackRgb24(pc.uChangeColor1);
}

float sampleShieldNoise3D(vec3 p, float depth, float cols, float rows, float sliceSize)
{
	vec3 pw = fract(p);
	float z = pw.z * depth;
	float z0 = floor(z);
	float z1 = mod(z0 + 1.0, depth);
	float fz = fract(z);

	float cellSize = sliceSize + 2.0;
	vec2 invAtlas = vec2(1.0 / (cols * cellSize), 1.0 / (rows * cellSize));

	float col0 = mod(z0, cols);
	float row0 = floor(z0 / cols);
	vec2 uv0 = (vec2(col0, row0) * cellSize + pw.xy * sliceSize + 1.0) * invAtlas;

	float col1 = mod(z1, cols);
	float row1 = floor(z1 / cols);
	vec2 uv1 = (vec2(col1, row1) * cellSize + pw.xy * sliceSize + 1.0) * invAtlas;

	return mix(texture(uDiffuseTex, uv0).a, texture(uDiffuseTex, uv1).a, fz);
}

float sampleShieldNoiseTriplanar(vec3 p, vec3 nrm)
{
	vec3 w = abs(nrm);
	w = w / max(w.x + w.y + w.z, 0.001);
	float nx = texture(uDiffuseTex, p.yz).a;
	float ny = texture(uDiffuseTex, p.xz).a;
	float nz = texture(uDiffuseTex, p.xy).a;
	return nx * w.x + ny * w.y + nz * w.z;
}

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vTangent;
layout(location = 3) in vec3 vBinormal;
layout(location = 4) in vec2 vUv0;
layout(location = 5) in vec2 vUv1;
layout(location = 6) in vec3 vLightDirInc;
layout(location = 7) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main()
{
	vec2 baseUv = vUv0 * pc.uBaseUvScale.xy + pc.uBaseUvScale.zw;
	vec4 base = ((pc.uFlags & 1u) != 0u) ? texture(uDiffuseTex, baseUv) : vec4(1.0);

	// Particle animated sprite-sheet crossfade (VK_WFLAG_PARTICLE_CROSSFADE = 1u << 30)
	if ((pc.uFlags & 1073741824u) != 0u && (pc.uFlags & 1u) != 0u)
	{
		float pf = clamp(vLightDirInc.x, 0.0, 1.0);
		if (pf > 0.001)
		{
			base = mix(base, texture(uDiffuseTex, vUv1), pf);
		}
		if (base.a <= 0.004) discard;
	}

	// DX6 EMBM distortion particles (distortion_ring / distortion_ripple: VK_WEXTRA_PARTICLE_DISTORTION = 1u << 11)
	if ((pc.uExtraFlags & 2048u) != 0u)
	{
		vec2 dudv = (base.rg * 255.0 - 128.0) / 127.0;
		float strength = clamp(vColor.a * pc.uTint.a, 0.0, 1.0);
		float mag = length(dudv) * strength;
		if (mag < 0.008) discard;

		vec2 screenUv = clamp(gl_FragCoord.xy * ubo.uLightCounts.zw, vec2(0.001), vec2(0.999));
		vec3 camR = vec3(ubo.uViewProj[0][0], ubo.uViewProj[1][0], ubo.uViewProj[2][0]);
		vec3 camU = vec3(ubo.uViewProj[0][1], ubo.uViewProj[1][1], ubo.uViewProj[2][1]);
		camR = (length(camR) > 0.0001) ? normalize(camR) : vec3(1.0, 0.0, 0.0);
		camU = (length(camU) > 0.0001) ? normalize(camU) : vec3(0.0, 1.0, 0.0);
		vec3 worldOff = vTangent * dudv.x + vBinormal * dudv.y;
		vec2 screenOff = vec2(dot(worldOff, camR), -dot(worldOff, camU)) * (0.045 * strength);
		vec3 refr = vec3(
			texture(uSceneRefractTex, clamp(screenUv + screenOff * 1.06, vec2(0.002), vec2(0.998))).r,
			texture(uSceneRefractTex, clamp(screenUv + screenOff, vec2(0.002), vec2(0.998))).g,
			texture(uSceneRefractTex, clamp(screenUv + screenOff * 0.94, vec2(0.002), vec2(0.998))).b
		);
		refr += vec3(0.05, 0.05, 0.06) * clamp(mag, 0.0, 1.0) * vColor.rgb;
		outColor = vec4(refr, clamp(mag * 1.40, 0.0, 0.92));
		return;
	}

	// Sniper Rifle first-person back LCD scope display (VK_WEXTRA_FP_SCOPE_LCD = 1u << 14)
	if ((pc.uExtraFlags & 16384u) != 0u)
	{
		vec2 lcdUv = clamp(vUv0, vec2(0.0), vec2(1.0));
		vec2 sceneUv = mix(vec2(0.36, 0.36), vec2(0.64, 0.64), lcdUv);
		vec2 px = max(ubo.uLightCounts.zw * 1.5, vec2(0.0012));
		float lumTL = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2(-px.x, -px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumT  = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2(  0.0, -px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumTR = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2( px.x, -px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumL  = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2(-px.x,   0.0), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumC  = dot(texture(uSceneRefractTex, clamp(sceneUv,                      vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumR  = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2( px.x,   0.0), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumBL = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2(-px.x,  px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumB  = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2(  0.0,  px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float lumBR = dot(texture(uSceneRefractTex, clamp(sceneUv + vec2( px.x,  px.y), vec2(0.002), vec2(0.998))).rgb, vec3(0.299, 0.587, 0.114));
		float gx = -lumTL - 2.0 * lumL - lumBL + lumTR + 2.0 * lumR + lumBR;
		float gy = -lumTL - 2.0 * lumT - lumTR + lumBL + 2.0 * lumB + lumBR;
		float edge = clamp(sqrt(gx * gx + gy * gy) * 2.6, 0.0, 1.0);
		float scan = 0.88 + 0.12 * sin(lcdUv.y * 96.0);
		vec3 bgCol = mix(vec3(0.02, 0.09, 0.10), vec3(0.08, 0.34, 0.32), clamp(lumC * 1.15, 0.0, 1.0));
		vec3 edgeCol = vec3(0.26, 0.98, 0.80);
		vec3 lcdCol = mix(bgCol, edgeCol, edge) * scan;
		// Subtle center crosshair ticks inside the Sniper LCD
		vec2 d = abs(lcdUv - vec2(0.5));
		float ret = max(
			step(d.y, 0.012) * step(0.03, d.x) * step(d.x, 0.16),
			step(d.x, 0.012) * step(0.03, d.y) * step(d.y, 0.16));
		lcdCol = mix(lcdCol, vec3(0.75, 1.0, 0.92), ret * 0.65);
		outColor = vec4(lcdCol, 1.0);
		return;
	}

	// Volumetric sun rays (one_add_illum_detail: VK_WEXTRA_SUN_VOLUME = 1u << 12)
	if ((pc.uExtraFlags & 4096u) != 0u)
	{
		vec4 maskS = ((pc.uFlags & 1u) != 0u) ? base : vec4(1.0);
		vec2 beamUv = vUv0 * pc.uDetailScales.xy + vec2(ubo.uSunDir_Pad.w * 0.014, -ubo.uSunDir_Pad.w * 0.008);
		vec4 beamS = ((pc.uFlags & 128u) != 0u) ? texture(uDetail0Tex, beamUv) : vec4(1.0);
		bool maskLuma = (pc.uFlags & 32768u) != 0u;
		bool beamLuma = (pc.uFlags & 134217728u) != 0u;
		float maskVal = maskLuma ? (maskS.r * maskS.a) : (dot(maskS.rgb, vec3(0.3333)) * maskS.a);
		float beamVal = beamLuma ? (beamS.r * beamS.a) : (dot(beamS.rgb, vec3(0.3333)) * beamS.a);
		vec3 rayCol = (maskLuma || beamLuma)
			? vec3(maskVal * beamVal)
			: (maskS.rgb * beamS.rgb * (maskS.a * beamS.a));
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float edgeFade = smoothstep(0.06, 0.50, clamp(abs(dot(N, V)), 0.0, 1.0));
		// Apply vColor.a so vertex-alpha falloff fades shaft endpoints smoothly to zero.
		vec3 finalSun = rayCol * pc.uTint.rgb * pc.uTint.a * vColor.rgb * clamp(vColor.a, 0.0, 1.0) * edgeFade;
		if (pc.uTint.a <= 0.22)
		{
			finalSun *= 0.72;
		}
		outColor = vec4(finalSun, 1.0);
		return;
	}

	// Alpha test ONLY on real alpha-test shaders (supports separate 3rd alphatest map in uIllumTex or P8_BUMP alphatest map)
	if ((pc.uFlags & 8u) != 0u)
	{
		float atAlpha = ((pc.uExtraFlags & 16u) != 0u)
			? texture(uIllumTex, baseUv).a
			: (((pc.uFlags & 268435456u) != 0u)
				? texture(uBumpTex, vUv0 * pc.uBumpIllumScales.xy).a
				: base.a);
		if (atAlpha < 0.5)
		{
			discard;
		}
	}

	// Depth-only z_prepass (VK_WEXTRA_Z_PREPASS = 1u << 3)
	if ((pc.uExtraFlags & 8u) != 0u)
	{
		outColor = vec4(0.0);
		return;
	}

	// Per-material additive bloom-alpha pass (VK_WEXTRA_BLOOM_ALPHA = 1u << 6)
	if ((pc.uExtraFlags & 64u) != 0u)
	{
		float bVal = 0.0;
		if ((pc.uExtraFlags & 512u) != 0u)
		{
			vec3 ill3 = ((pc.uFlags & 1u) != 0u) ? evalIllum3Channel(base.rgb) : pc.uEmissiveColor.rgb;
			bVal = dot(ill3, vec3(0.299, 0.587, 0.114)) * pc.uTint.a;
		}
		else if ((pc.uExtraFlags & 1024u) != 0u)
		{
			vec4 pMask = ((pc.uFlags & 512u) != 0u) ? texture(uIllumTex, vUv0) : vec4(1.0, 1.0, 1.0, 0.0);
			vec3 pCol = mix(pc.uEmissiveColor.rgb, pc.uTint.rgb, 0.65) * max(pMask.r, 1.0 - pMask.a);
			bVal = dot(pCol, vec3(0.299, 0.587, 0.114)) * pc.uTint.a * 1.15;
		}
		else
		{
			vec3 bTex = ((pc.uFlags & 1u) != 0u) ? (((pc.uExtraFlags & 256u) != 0u) ? vec3(max(base.g, base.b)) : base.rgb) : vec3(1.0);
			bVal = dot(bTex * pc.uEmissiveColor.rgb, vec3(0.299, 0.587, 0.114)) * pc.uTint.a;
		}
		outColor = vec4(0.0, 0.0, 0.0, clamp(bVal, 0.0, 1.0));
		return;
	}

	// Hologram / Cortana premultiplied Fresnel base pass (VK_WEXTRA_HOLO_BASE_FRESNEL = 1u << 0)
	// Halo 2 Fresnel convention: perpendicular = facing camera (ndv = 1), parallel = grazing rim (ndv = 0).
	// Preserve chromatic Fresnel tint and soft rim luminosity without double-darkening translucent texels.
	if ((pc.uExtraFlags & 1u) != 0u)
	{
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float ndv = clamp(abs(dot(N, V)), 0.0, 1.0);
		float rim = pow(1.0 - ndv, 1.35);
		vec3 perpCol = pc.uTint.rgb;
		vec3 paraCol = pc.uEmissiveColor.rgb;
		float perpA = pc.uSpecColorStr.x;
		float paraA = pc.uSpecColorStr.y;
		vec3 fresCol = mix(perpCol, paraCol, rim);
		float fresA = mix(perpA, paraA, rim);
		float texA = ((pc.uFlags & 1u) != 0u) ? mix(base.a, 1.0, 0.15) : 1.0;
		float outA = clamp(texA * fresA * pc.uTint.a, 0.0, 1.0);
		vec3 texRgb = ((pc.uFlags & 1u) != 0u) ? base.rgb : vec3(1.0);
		vec3 bodyCol = fresCol * mix(vec3(1.0), texRgb * 1.25, 0.72);
		vec3 rimGlow = paraCol * (rim * 0.25);
		vec3 premultRgb = (bodyCol + rimGlow) * outA;
		outColor = vec4(premultRgb, outA);
		return;
	}

	// Authentic Xbox NV2A 3-stage hologram_simple screen-space overlay pass (VK_WEXTRA_HOLOGRAM_OVERLAY = 1u << 16)
	// Reads clean background from uSceneRefractTex and DXT1 blue channels from T1/T2/T3 animated in screen space.
	if ((pc.uExtraFlags & 65536u) != 0u)
	{
		vec2 screenUv = clamp(gl_FragCoord.xy * ubo.uLightCounts.zw, vec2(0.001), vec2(0.999));
		vec3 bg = texture(uSceneRefractTex, screenUv).rgb;
		float t1 = ((pc.uFlags & 1u) != 0u)   ? texture(uDiffuseTex, screenUv * pc.uBaseUvScale.xy + pc.uBaseUvScale.zw).b : 0.5;
		float t2 = ((pc.uFlags & 128u) != 0u) ? texture(uDetail0Tex, screenUv * pc.uDetailScales.xy + pc.uDetailScales.zw).b : 0.5;
		float t3 = ((pc.uFlags & 256u) != 0u) ? texture(uDetail1Tex, screenUv * pc.uBumpIllumScales.xy + pc.uBumpIllumScales.zw).b : 0.25;
		float c0a = clamp(pc.uSpecColorStr.x, 0.0, 1.0);
		float c1a = clamp(pc.uSpecColorStr.y, 0.0, 1.0);
		// Stage 0: r0 = lerp(bg, 1 - bg, c0a); r1.a = sat(t1 * t2 + t3)
		vec3 r0 = mix(bg, vec3(1.0) - bg, c0a);
		float r1a = clamp(t1 * t2 + t3, 0.0, 1.0);
		// Stage 1: r0 = sat(r0 * (2 * c1a))
		r0 = clamp(r0 * (2.0 * c1a), 0.0, 1.0);
		// Stage 2: r0 = sat(r0 * (2 * tint.rgb)); r1.a = sat(r1.a * (2 * tint.a))
		r0 = clamp(r0 * (2.0 * pc.uTint.rgb), 0.0, 1.0);
		r1a = clamp(mix(0.36, 1.0, r1a) * (2.0 * pc.uTint.a), 0.34, 0.90);
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float rim = pow(1.0 - clamp(abs(dot(N, V)), 0.0, 1.0), 2.2);
		r0 = clamp(r0 + pc.uTint.rgb * (rim * 0.22), 0.0, 1.0);
		outColor = vec4(r0, r1a);
		return;
	}

	// NV2A 7-stage 2D iso-contour additive pass (plasma_alpha: VK_WEXTRA_PLASMA_ISO_CONTOUR = 1u << 1)
	if ((pc.uExtraFlags & 2u) != 0u)
	{
		float t1 = ((pc.uFlags & 1u) != 0u) ? base.r : 0.5;
		float t2 = ((pc.uFlags & 128u) != 0u) ? texture(uDetail0Tex, vUv0 * pc.uDetailScales.xy + pc.uDetailScales.zw).r : 0.5;
		float maskA = ((pc.uFlags & 512u) != 0u) ? texture(uIllumTex, vUv0 * pc.uBumpIllumScales.zw).a : 1.0;
		float u = clamp(1.0 - 2.0 * abs(t1 - t2), 0.0, 1.0);
		float band = u * u;
		float b2 = clamp(2.0 * band - 1.0, 0.0, 1.0);
		float band2 = b2 * b2;
		float b3 = clamp(2.0 * band2 - 1.0, 0.0, 1.0);
		float band3 = b3 * b3;
		float b4 = clamp(2.0 * band3 - 1.0, 0.0, 1.0);
		float core = b4 * b4;
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float ndv = clamp(abs(dot(N, V)), 0.0, 1.0);
		float fres = mix(ndv, 1.0 - pow(1.0 - ndv, 4.0), clamp(pc.uSpecColorStr.a, 0.0, 1.0));
		vec3 r1 = mix(pc.uEmissiveColor.rgb, pc.uTint.rgb, band2);
		vec3 col = (fres * maskA * pc.uTint.a) * (r1 * band + core * pc.uSpecColorStr.rgb);
		outColor = vec4(col, 1.0);
		return;
	}

	// Energy Sword / plasma_mask_offset NV2A Stages 0-6 (VK_WEXTRA_PLASMA_MASK_OFFSET = 1u << 10)
	if ((pc.uExtraFlags & 1024u) != 0u)
	{
		float n0 = ((pc.uFlags & 1u) != 0u) ? base.r : 0.5;
		float n1 = ((pc.uFlags & 128u) != 0u) ? texture(uDetail0Tex, vUv0 * pc.uDetailScales.xy + pc.uDetailScales.zw).r : 0.5;
		float off = ((pc.uFlags & 256u) != 0u) ? texture(uDetail1Tex, vUv0).a : 0.0;
		vec4 tMask = ((pc.uFlags & 512u) != 0u) ? texture(uIllumTex, vUv0) : vec4(1.0, 1.0, 1.0, 0.0);
		float n1s = n1 * max(pc.uSpecColorStr.x, 0.25);
		float mixAmt = clamp(pc.uSpecColorStr.y, 0.0, 1.0);
		float d = abs(mix(n0, n1, mixAmt) - (n1s + off * 0.35));
		float band = pow(clamp(1.0 - 2.2 * d, 0.0, 1.0), 2.0);
		float core = pow(clamp(1.0 - 4.0 * d, 0.0, 1.0), 3.0);
		float maskLum = max(tMask.r, max(tMask.g, tMask.b));
		float edgeGlow = clamp(1.0 - tMask.a, 0.0, 1.0);
		vec3 arcCol = pc.uTint.rgb * (0.42 + 0.95 * band) + mix(pc.uTint.rgb, vec3(1.0), 0.72) * (core * 0.90);
		vec3 baseFill = pc.uEmissiveColor.rgb * 1.15 + pc.uTint.rgb * 0.28;
		vec3 col = (arcCol * tMask.rgb + baseFill * edgeGlow * (0.55 + 0.45 * maskLum)) * pc.uTint.a;
		outColor = vec4(col, 1.0);
		return;
	}

	// NV2A 4-stage bumped cubemap additive pass (bumped_environment_additive: VK_WEXTRA_BUMPED_ENV_ADD = 1u << 2)
	if ((pc.uExtraFlags & 4u) != 0u)
	{
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 Nb = N;
		if ((pc.uFlags & 64u) != 0u && length(vTangent) > 0.001 && length(vBinormal) > 0.001)
		{
			vec3 mapN = texture(uBumpTex, vUv0 * pc.uBumpIllumScales.xy).xyz * 2.0 - 1.0;
			Nb = normalize(normalize(vTangent) * mapN.x + normalize(vBinormal) * mapN.y + N * max(mapN.z, 0.05));
		}
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		vec3 R = reflect(-V, Nb);
		float ndv = clamp(abs(dot(Nb, V)), 0.0, 1.0);
		vec3 envCol = ((pc.uFlags & 1048576u) != 0u) ? texture(uEnvMapTex, R).rgb : vec3(0.25);
		vec3 col = envCol * mix(pc.uEmissiveColor.rgb, pc.uTint.rgb, ndv) * mix(pc.uSpecColorStr.y, pc.uSpecColorStr.x, ndv) * pc.uTint.a;
		outColor = vec4(col, 1.0);
		return;
	}

	// Active camouflage / cloaked unit true screen-space refraction + Fresnel rim shimmer
	if ((pc.uFlags & 33554432u) != 0u)
	{
		vec2 screenUv = clamp(gl_FragCoord.xy * ubo.uLightCounts.zw, vec2(0.001), vec2(0.999));
		vec3 Ncamo = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		if ((pc.uFlags & 64u) != 0u && length(vTangent) > 0.001 && length(vBinormal) > 0.001)
		{
			vec3 mapN = texture(uBumpTex, vUv0 * pc.uBumpIllumScales.xy).xyz * 2.0 - 1.0;
			Ncamo = normalize(normalize(vTangent) * mapN.x + normalize(vBinormal) * mapN.y + Ncamo * max(mapN.z, 0.1));
		}
		vec3 Vcamo = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float ndv = clamp(abs(dot(Ncamo, Vcamo)), 0.0, 1.0);
		vec3 camR = vec3(ubo.uViewProj[0][0], ubo.uViewProj[1][0], ubo.uViewProj[2][0]);
		vec3 camU = vec3(ubo.uViewProj[0][1], ubo.uViewProj[1][1], ubo.uViewProj[2][1]);
		camR = (length(camR) > 0.0001) ? normalize(camR) : vec3(1.0, 0.0, 0.0);
		camU = (length(camU) > 0.0001) ? normalize(camU) : vec3(0.0, 1.0, 0.0);
		float fresnel = pow(1.0 - ndv, 2.5);
		vec2 refractOff = vec2(dot(Ncamo, camR), -dot(Ncamo, camU)) * (0.032 + 0.038 * (1.0 - ndv)) * clamp(pc.uTint.a, 0.25, 1.0);
		vec3 refracted = vec3(
			texture(uSceneRefractTex, clamp(screenUv + refractOff * 1.08, vec2(0.002), vec2(0.998))).r,
			texture(uSceneRefractTex, clamp(screenUv + refractOff, vec2(0.002), vec2(0.998))).g,
			texture(uSceneRefractTex, clamp(screenUv + refractOff * 0.92, vec2(0.002), vec2(0.998))).b
		);
		refracted += fresnel * vec3(0.18, 0.26, 0.34);
		float camoAlpha = clamp(0.82 * pc.uTint.a + 0.15, 0.35, 0.96);
		outColor = vec4(refracted, camoAlpha);
		return;
	}

	// DX6 EMBM water refraction + dual-scrolling signed bumps + Fresnel LUT/cubemap/sky reflection
	// (VK_WEXTRA_WATER_REFRACT = 1u << 5, VK_WEXTRA_WATER_OCEAN = 1u << 13)
	if ((pc.uExtraFlags & 32u) != 0u)
	{
		bool isOcean = (pc.uExtraFlags & 8192u) != 0u;
		vec2 screenUv = clamp(gl_FragCoord.xy * ubo.uLightCounts.zw, vec2(0.001), vec2(0.999));
		float renderTime = ubo.uSunDir_Pad.w;
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 T = (length(vTangent) > 0.001) ? normalize(vTangent) : vec3(1.0, 0.0, 0.0);
		vec3 B = (length(vBinormal) > 0.001) ? normalize(vBinormal) : normalize(cross(N, T));

		vec2 embmRot = (length(pc.uDetailScales.xy) > 0.001) ? pc.uDetailScales.xy : vec2(1.0, 0.0);
		float reflBumpScale = (pc.uDetailScales.z > 0.001) ? pc.uDetailScales.z : 0.25;
		float refrBumpScale = (pc.uDetailScales.w > 0.001) ? pc.uDetailScales.w : 0.08;
		float fresnelScale = (pc.uEmissiveColor.a > 0.001) ? pc.uEmissiveColor.a : 0.25;
		vec3 reflTint = (dot(pc.uEmissiveColor.rgb, vec3(1.0)) > 0.01) ? pc.uEmissiveColor.rgb : vec3(1.0);
		vec3 refrTint = (dot(pc.uTint.rgb, vec3(1.0)) > 0.01) ? pc.uTint.rgb : vec3(0.18, 0.34, 0.44);
		vec3 sunSpotCol = (dot(pc.uSpecColorStr.rgb, vec3(1.0)) > 0.01) ? pc.uSpecColorStr.rgb : vec3(1.0, 0.96, 0.88);
		float sunSpecPow = (pc.uSpecColorStr.a > 1.0) ? pc.uSpecColorStr.a : 32.0;
		uint wModeBits = pc.uEnvFresnelPacked & 0xFFu;
		vec3 horizCol = ((wModeBits & 8u) != 0u) ? unpackRgb24(pc.uEnvTintPara) : ubo.uFogColor_FogDensity.rgb;

		vec2 bumpScale = (abs(pc.uBumpIllumScales.x) > 0.001 || abs(pc.uBumpIllumScales.y) > 0.001)
			? pc.uBumpIllumScales.xy : vec2(1.0, 1.0);
		vec2 uvA = vUv0 * bumpScale + vec2(renderTime * 0.045, renderTime * 0.028);
		vec2 uvB = vUv0 * bumpScale * 1.47 + vec2(-renderTime * 0.032, renderTime * 0.021);
		vec2 dudv;
		if ((pc.uFlags & 64u) != 0u)
		{
			vec2 dA = isOcean
				? (texture(uBumpTex, uvA, -1.0).rg * 255.0 - 128.0) / 127.0
				: (texture(uBumpTex, uvA).rg * 255.0 - 128.0) / 127.0;
			vec2 dB = isOcean
				? (texture(uBumpTex, uvB, -1.0).rg * 255.0 - 128.0) / 127.0
				: (texture(uBumpTex, uvB).rg * 255.0 - 128.0) / 127.0;
			dudv = dA * 0.65 + dB * 0.45;
			if (isOcean)
			{
				// Preserve fine wave crests at long draw distances where mips flatten normal deviation.
				dudv += vec2(
					sin(uvA.x * 19.0 + uvA.y * 11.0) * 0.08 + sin(uvB.x * 27.0 - uvB.y * 15.0) * 0.05,
					cos(uvA.y * 21.0 - uvA.x * 9.0) * 0.08 + cos(uvB.y * 23.0 + uvB.x * 13.0) * 0.05
				);
			}
		}
		else
		{
			dudv = vec2(
				sin(uvA.x * 12.0 + uvA.y * 5.0) * 0.14 + sin(uvB.x * 17.0 - uvB.y * 9.0) * 0.10,
				cos(uvA.y * 13.0 - uvA.x * 4.0) * 0.14 + cos(uvB.y * 15.0 + uvB.x * 8.0) * 0.10
			);
		}
		// Halo 2 camera-yaw rotated 2x2 EMBM matrix (render_water.cpp:582-600)
		mat2 embmMat = mat2(embmRot.x, embmRot.y, -embmRot.y, embmRot.x);
		vec2 embm = embmMat * dudv;

		vec3 Nw = normalize(N + (T * dudv.x + B * dudv.y) * clamp(reflBumpScale * 2.2, 0.25, 1.35));
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float ndv = clamp(abs(dot(Nw, V)), 0.0, 1.0);

		// Stage 2: Refraction (-m_mat_bump * refraction_bump_scale)
		vec2 refractUv = clamp(screenUv - embm * clamp(refrBumpScale * 0.40, 0.008, 0.065), vec2(0.002), vec2(0.998));
		vec3 underCol = texture(uSceneRefractTex, refractUv).rgb;
		vec3 deepCol;
		if ((wModeBits & 2u) != 0u)
		{
			vec3 planeCol = texture(uDiffuseTex, vUv0 * pc.uBaseUvScale.xy + embm * refrBumpScale * 0.12).rgb;
			deepCol = mix(underCol * 0.55 + planeCol * 0.45, refrTint * (0.55 + 0.45 * planeCol), 0.45);
		}
		else
		{
			deepCol = mix(underCol, underCol * 0.65 + refrTint * 0.45, isOcean ? 0.52 : 0.36);
		}

		// Stage 1: Reflection (+m_mat_bump * reflection_bump_scale)
		vec3 R = reflect(-V, Nw);
		vec3 reflCol;
		if ((pc.uFlags & 1048576u) != 0u)
		{
			reflCol = texture(uEnvMapTex, R).rgb * reflTint;
		}
		else if ((wModeBits & 1u) != 0u)
		{
			vec2 skyUv = vec2(atan(R.y, R.x) / 6.2831853 + 0.5, clamp(1.0 - max(R.z, 0.0) * 1.15, 0.02, 0.98));
			skyUv += embm * reflBumpScale * 0.25;
			reflCol = texture(uDiffuseTex, skyUv).rgb * reflTint;
		}
		else
		{
			float envH = 0.5 + 0.5 * R.z;
			vec3 skyBase = (dot(ubo.uSkyFogColor.rgb, vec3(0.299, 0.587, 0.114)) > 0.02)
				? ubo.uSkyFogColor.rgb
				: ((dot(horizCol, vec3(0.299, 0.587, 0.114)) > 0.02)
					? horizCol
					: vec3(0.45, 0.58, 0.72));
			reflCol = mix(skyBase * 0.45, skyBase * 1.15 + vec3(0.12, 0.16, 0.22), envH) * reflTint;
		}

		// Stage 3: Fresnel (+m_mat_bump * fresnel_scale)
		float F_schlick = mix(0.08, 0.90, pow(1.0 - ndv, 3.2));
		float F = F_schlick;
		if ((wModeBits & 4u) != 0u)
		{
			vec2 fUv = clamp(vec2(ndv + embm.x * fresnelScale * 0.22, 0.5 + embm.y * fresnelScale * 0.22), vec2(0.02), vec2(0.98));
			vec4 fTex = texture(uDetail0Tex, fUv);
			float F_lut = clamp(max(fTex.a, dot(fTex.rgb, vec3(0.3333))), 0.06, 0.92);
			F = mix(F_schlick, F_lut, 0.55);
		}

		// Sun specular spot
		vec3 L;
		if (isOcean && length(pc.uBaseUvScale.zw) > 0.001)
		{
			float lxy2 = clamp(dot(pc.uBaseUvScale.zw, pc.uBaseUvScale.zw), 0.0, 1.0);
			L = normalize(vec3(pc.uBaseUvScale.zw, sqrt(max(1.0 - lxy2, 0.0))));
		}
		else
		{
			L = (length(ubo.uSunDir_Pad.xyz) > 0.001) ? normalize(ubo.uSunDir_Pad.xyz) : normalize(vec3(0.35, 0.45, 0.82));
		}
		float ndr = max(dot(R, L), 0.0);
		float sunGlint = pow(ndr, sunSpecPow) * 0.90;
		if (isOcean)
		{
			sunGlint += pow(ndr, max(sunSpecPow * 0.55, 18.0)) * 0.35;
		}
		vec3 waterCol = mix(deepCol, reflCol, F);

		vec3 relPos = vWorldPos - ubo.uCameraPos_FogStart.xyz;
		float fwdLen = length(ubo.uCameraForward_PlanarMin.xyz);
		float viewZ = (fwdLen > 0.001) ? dot(relPos, ubo.uCameraForward_PlanarMin.xyz / fwdLen) : length(relPos);
		float horizonBlend = 0.0;
		if (isOcean && pc.uBumpIllumScales.z > 10.0)
		{
			float farZ = pc.uBumpIllumScales.z;
			horizonBlend = smoothstep(max(farZ * 0.35, 45.0), farZ, viewZ);
			waterCol = mix(waterCol, horizCol, horizonBlend * 0.90);
		}
		// Add sun glints after horizon fade so distant ocean waves retain sparkle parity.
		waterCol += sunSpotCol * sunGlint * (isOcean ? (1.0 - horizonBlend * 0.45) : 1.0);
		if (ubo.uFogColor_FogDensity.w > 0.0)
		{
			float maxD = (ubo.uPlanarFogParams.w > 0.001) ? clamp(ubo.uPlanarFogParams.w, 0.0, 1.0) : 1.0;
			float fogF = clamp((viewZ - ubo.uCameraPos_FogStart.w) * ubo.uFogColor_FogDensity.w, 0.0, maxD);
			waterCol = mix(waterCol, ubo.uFogColor_FogDensity.rgb, fogF);
		}
		float wAlpha = isOcean
			? clamp(max(mix(0.76, 0.98, F), horizonBlend), 0.72, 1.0)
			: clamp(mix(0.60, 0.94, F) * pc.uTint.a, 0.45, 0.96);
		outColor = vec4(waterCol, wAlpha);
		return;
	}

	// Plasma shield / overshield additive 3D iso-contour electric arcs (Xbox NV2A combiner parity)
	if ((pc.uFlags & 536870912u) != 0u)
	{
		vec3 Nsh = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 Vsh = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		float ndv = clamp(abs(dot(Nsh, Vsh)), 0.0, 1.0);
		float rim = pow(1.0 - ndv, max(pc.uSpecColorStr.a, 0.5));

		vec3 localPos = vWorldPos - pc.uBumpIllumScales.xyz;
		float t = pc.uBumpIllumScales.w;
		vec3 p0 = localPos * pc.uBaseUvScale.x + vec3(t * 0.42, -t * 0.28, t * 0.55);
		vec3 p1 = localPos * pc.uBaseUvScale.y + vec3(-t * 0.34, t * 0.46, -t * 0.38);

		float n0 = 0.5;
		float n1 = 0.5;
		if ((pc.uFlags & 1u) != 0u)
		{
			float depth = pc.uBaseUvScale.z;
			if (depth >= 1.5)
			{
				float cols = pc.uBaseUvScale.w;
				float sliceSize = pc.uDetailScales.x;
				float rows = pc.uDetailScales.y;
				n0 = sampleShieldNoise3D(p0, depth, cols, rows, sliceSize);
				n1 = sampleShieldNoise3D(p1, depth, cols, rows, sliceSize);
			}
			else
			{
				n0 = sampleShieldNoiseTriplanar(p0, Nsh);
				n1 = sampleShieldNoiseTriplanar(p1, Nsh);
			}
		}

		float d = abs(n0 - n1);
		float outerE = clamp(1.0 - d * 3.6, 0.0, 1.0);
		outerE *= outerE;
		float innerE = clamp(1.0 - d * 6.5, 0.0, 1.0);
		innerE *= innerE;
		float coreE = pow(clamp(1.0 - d * 11.0, 0.0, 1.0), 3.0);

		float viewW = mix(0.22 * clamp(pc.uTint.a, 0.0, 1.0), 1.0, rim);
		vec3 col = pc.uTint.rgb * (outerE * 0.95 + rim * 0.50)
			+ pc.uEmissiveColor.rgb * (innerE * 1.20)
			+ pc.uSpecColorStr.rgb * (coreE * pc.uEmissiveColor.a * (0.55 + 0.65 * rim));
		outColor = vec4(col * (pc.uTint.a * viewW), 1.0);
		return;
	}

	// Emblem overlay pass (tints foreground emblem RG primary / BA secondary channels over armor)
	if ((pc.uFlags & 262144u) != 0u)
	{
		float fgPrim = base.r;
		float fgSec = ((pc.uFlags & 16777216u) != 0u) ? 0.0 : base.b;
		float embA = clamp(max(fgPrim, fgSec) * pc.uTint.a, 0.0, 1.0);
		if (embA < 0.05) discard;
		vec3 ecPrim = unpackRgb24(pc.uChangeColor0);
		vec3 ecSec  = unpackRgb24(pc.uChangeColor1);
		vec3 embCol = (fgPrim >= fgSec) ? ecPrim : ecSec;
		if (fgPrim > 0.01 && fgSec > 0.01)
		{
			embCol = mix(ecSec, ecPrim, clamp(fgPrim / max(fgPrim + fgSec, 0.001), 0.0, 1.0));
		}
		outColor = vec4(embCol, embA);
		return;
	}

	// Detail map composition (Halo 2 multiplies detail * 2.0) for lit/opaque surfaces
	vec3 albedo = base.rgb;
	if ((pc.uFlags & (4u | 16384u)) == 0u)
	{
		if ((pc.uFlags & 256u) != 0u)
		{
			vec3 d0 = texture(uDetail0Tex, vUv0 * pc.uDetailScales.xy).rgb;
			vec3 d1 = texture(uDetail1Tex, vUv0 * pc.uDetailScales.zw).rgb;
			vec3 det = mix(d0, d1, base.a);
			albedo = base.rgb * (det * 2.0);
		}
		else if ((pc.uFlags & 128u) != 0u)
		{
			vec3 d0 = texture(uDetail0Tex, vUv0 * pc.uDetailScales.xy).rgb;
			albedo = base.rgb * (d0 * 2.0);
		}

		// Armor / object change-color mask (uDetail1Tex holds mask for 1-, 2-, or 3/4-channel tint)
		if ((pc.uFlags & 131072u) != 0u)
		{
			vec3 ccM = texture(uDetail1Tex, baseUv).rgb;
			vec3 cc0 = unpackRgb24(pc.uChangeColor0);
			vec3 cc1 = unpackRgb24(pc.uChangeColor1);
			vec3 cc2 = unpackRgb24(pc.uChangeColor2);
			vec3 ccTint;
			if ((pc.uExtraFlags & 131072u) != 0u) // VK_WEXTRA_ONE_CHANGE_COLOR
			{
				ccTint = mix(vec3(1.0), cc0, ccM.r);
			}
			else if ((pc.uExtraFlags & 262144u) != 0u) // VK_WEXTRA_TWO_CHANGE_COLOR
			{
				float unmasked2 = clamp(1.0 - (ccM.r + ccM.g), 0.0, 1.0);
				ccTint = vec3(unmasked2) + ccM.r * cc0 + ccM.g * cc1;
			}
			else
			{
				float unmasked = clamp(1.0 - (ccM.r + ccM.g + ccM.b), 0.0, 1.0);
				ccTint = vec3(unmasked) + ccM.r * cc0 + ccM.g * cc1 + ccM.b * cc2;
			}
			albedo *= ccTint;
		}
	}

	vec3 col;
	float outAlpha = 1.0;
	float bloomMask = 0.0;

	if ((pc.uFlags & (4u | 16384u)) != 0u)
	{
		bool lumaOnly = (pc.uFlags & 32768u) != 0u;
		bool multiLayer = (pc.uFlags & 65536u) != 0u;

		if ((pc.uExtraFlags & 512u) != 0u)
		{
			vec3 maskRgb = ((pc.uFlags & 512u) != 0u)
				? texture(uIllumTex, vUv0 * pc.uBumpIllumScales.zw).rgb
				: base.rgb;
			col = evalIllum3Channel(maskRgb) * vColor.rgb;
			if ((pc.uExtraFlags & 128u) != 0u)
			{
				bloomMask = clamp(dot(col, vec3(0.299, 0.587, 0.114)) * pc.uEmissiveColor.a, 0.0, 1.0);
				outAlpha = bloomMask;
			}
			else
			{
				outAlpha = clamp(max(max(col.r, col.g), col.b) * vColor.a * pc.uTint.a, 0.0, 1.0);
			}
		}
		else if (multiLayer)
		{
			vec4 t0 = base;
			vec4 t1 = ((pc.uFlags & 128u) != 0u)
				? texture(uDetail0Tex, vUv0 * pc.uDetailScales.xy + pc.uDetailScales.zw)
				: vec4(1.0);
			if ((pc.uFlags & 512u) != 0u)
			{
				// 3-layer plasma_alpha (e.g. water_02 + water_03 + gradiant_1 mask)
				vec4 tMask = texture(uIllumTex, vUv0 * pc.uBumpIllumScales.zw);
				float wave = clamp(t0.r * 0.6 + t1.r * 0.6, 0.0, 1.0);
				float mask = tMask.r * tMask.a;
				col = mix(pc.uTint.rgb, pc.uEmissiveColor.rgb, wave) * (0.9 + 0.7 * wave) * vColor.rgb;
				outAlpha = clamp(mask * (0.35 + 0.65 * wave) * pc.uTint.a * vColor.a, 0.0, 1.0);
			}
			else
			{
				// 2-layer transparent/cloud mask (e.g. sky_two_alpha_clouds, two_add_clouds, two_alpha_clouds)
				bool det0Luma = (pc.uFlags & 134217728u) != 0u; // VK_WFLAG_DETAIL0_LUMA_ALPHA
				float a0 = lumaOnly ? (t0.r * t0.a) : t0.a;
				float a1 = det0Luma ? (t1.r * t1.a) : t1.a;
				vec3 rgb0 = lumaOnly ? vec3(t0.r) : t0.rgb;
				vec3 rgb1 = det0Luma ? vec3(t1.r) : t1.rgb;
				vec3 mod1 = ((pc.uFlags & 128u) != 0u)
					? (det0Luma ? (0.45 + 0.55 * rgb1) : (0.45 + 0.85 * rgb1))
					: vec3(1.0);
				col = rgb0 * mod1 * vColor.rgb * pc.uTint.rgb;
				outAlpha = clamp(a0 * a1 * vColor.a * pc.uTint.a, 0.0, 1.0);
			}
		}
		else if (lumaOnly)
		{
			float luma = base.r * base.a;
			col = pc.uTint.rgb * vColor.rgb * luma;
			outAlpha = clamp(luma * vColor.a * pc.uTint.a, 0.0, 1.0);
		}
		else
		{
			col = albedo * vColor.rgb * pc.uTint.rgb;
			outAlpha = ((pc.uFlags & 4096u) != 0u)
				? clamp(vColor.a * pc.uTint.a, 0.0, 1.0)
				: clamp(base.a * vColor.a * pc.uTint.a, 0.0, 1.0);
		}

		// Premultiply RGB by alpha when using ONE / ONE_MINUS_SRC_ALPHA (e.g. sky_one_alpha_env moon/ring/fogband)
		if ((pc.uFlags & 67108864u) != 0u) // VK_WFLAG_PREMULT_ALPHA
		{
			col *= outAlpha;
		}

		// Subtle horizon sky fog on non-additive sky geometry.
		// Scale fog contribution by outAlpha so transparent/premultiplied sky layers (e.g. moon, ring)
		// never turn zero-alpha pixels into opaque glowing fog.
		if ((pc.uFlags & 4u) != 0u && (pc.uFlags & 16u) == 0u && ubo.uPlanarFogParams.z > 0.001)
		{
			vec3 viewDir = normalize(vWorldPos - ubo.uCameraPos_FogStart.xyz);
			float horiz = pow(1.0 - clamp(abs(viewDir.z), 0.0, 1.0), 3.0);
			float fogF = clamp(horiz * ubo.uPlanarFogParams.z * 0.55, 0.0, 0.65);
			col = mix(col, ubo.uSkyFogColor.rgb * outAlpha, fogF);
		}

		// Double-multiply decals (bullet holes, blast scorches, plasma burns): 2 * src * dst, neutral = 0.5
		if ((pc.uFlags & 4194304u) != 0u)
		{
			float a = clamp(base.a * vColor.a * pc.uTint.a, 0.0, 1.0);
			col = mix(vec3(0.5), base.rgb, a);
			outAlpha = 1.0;
		}
		// Single-multiply decals (blood splatters): src * dst, neutral = 1.0
		// Matches Xbox rasterizer_xbox_decals.cpp:405-417 (R0.a = T0.a * V0.a; R0.rgb = lerp(1, T0.rgb, R0.a); V0.rgb unused)
		else if ((pc.uFlags & 2097152u) != 0u)
		{
			float a = clamp(base.a * vColor.a * pc.uTint.a, 0.0, 1.0);
			col = mix(vec3(1.0), base.rgb, a);
			outAlpha = 1.0;
		}
		// Max-blend decals (plasma inner glow, alien blood): max(src * alpha, dst)
		else if ((pc.uFlags & 8388608u) != 0u)
		{
			float a = clamp(base.a * vColor.a * pc.uTint.a, 0.0, 1.0);
			col = base.rgb * vColor.rgb * pc.uTint.rgb * a;
			outAlpha = 1.0;
		}
		else if ((pc.uExtraFlags & 128u) != 0u)
		{
			// Opaque unlit self-illumination (e.g. illum_bloom_opaque, illum): feed bloom intensity into scene_image.a
			bloomMask = clamp(dot(col, vec3(0.299, 0.587, 0.114)) * pc.uEmissiveColor.a, 0.0, 1.0);
			outAlpha = bloomMask;
		}
	}
	else
	{
		vec3 N = (length(vNormal) > 0.001) ? normalize(vNormal) : vec3(0.0, 0.0, 1.0);
		vec3 Nb = N;

		if ((pc.uFlags & 64u) != 0u)
		{
			float tlen = length(vTangent);
			float blen = length(vBinormal);
			if (tlen > 0.001 && blen > 0.001)
			{
				vec3 T = vTangent / tlen;
				vec3 B = vBinormal / blen;
				vec3 bmp = texture(uBumpTex, vUv0 * pc.uBumpIllumScales.xy).rgb;
				vec3 tsN = vec3(bmp.rg * 2.0 - 1.0, max(bmp.b * 2.0 - 1.0, 0.1));
				float nlen = length(tsN);
				if (nlen > 0.001)
				{
					tsN /= nlen;
					vec3 cand = T * tsN.x + B * tsN.y + N * tsN.z;
					if (length(cand) > 0.001)
					{
						Nb = normalize(cand);
					}
				}
			}
		}

		vec3 L;
		if ((pc.uFlags & 2048u) != 0u && length(vLightDirInc) > 0.05)
		{
			L = normalize(vLightDirInc);
		}
		else if (length(ubo.uSunDir_Pad.xyz) > 0.001)
		{
			L = normalize(ubo.uSunDir_Pad.xyz);
		}
		else
		{
			L = normalize(vec3(0.35, 0.45, 0.82));
		}

		float lmScale = (pc.uEmissiveColor.w > 0.01) ? pc.uEmissiveColor.w : 1.35;
		bool isLm2d = (pc.uFlags & 2u) != 0u;
		bool isVtxLit = (pc.uFlags & 32u) != 0u;
		bool useObjLight = (pc.uObjLightIndex >= 0 && pc.uObjLightIndex < int(ubo.uLightCounts.y + 0.5) && pc.uObjLightIndex < 128);
		vec3 lm;
		vec3 rimLightDir = vec3(0.0, 0.0, 1.0);
		vec3 rimLightCol = vec3(0.0);

		if (useObjLight)
		{
			ObjLight ol = ubo.uObjLights[pc.uObjLightIndex];
			vec3 L0 = (length(ol.keyDir.xyz) > 0.001) ? normalize(ol.keyDir.xyz) : L;
			vec3 L1 = (length(ol.rimDir.xyz) > 0.001) ? normalize(ol.rimDir.xyz) : -L0;
			L = L0;
			rimLightDir = L1;
			rimLightCol = ol.rimCol.rgb * 1.45;
			float ndl0 = max(dot(Nb, L0), 0.0);
			float wrap0 = clamp((dot(Nb, L0) + 0.40) / 1.40, 0.0, 1.0);
			float ndl1 = max(dot(Nb, L1), 0.0);
			vec3 ambHemi = max(ol.ambient.rgb * 1.34, vec3(0.035, 0.035, 0.038)) * (0.82 + 0.18 * Nb.z);
			lm = ambHemi + ol.keyCol.rgb * 1.38 * mix(ndl0, wrap0, 0.50) + ol.rimCol.rgb * 1.10 * (0.20 + 0.80 * ndl1);
		}
		else if (isLm2d)
		{
			lm = texture(uLightmapTex, vUv1).rgb * lmScale;
			float lmLum = dot(lm, vec3(0.299, 0.587, 0.114));
			lm += vec3(0.006, 0.006, 0.007) * clamp(1.0 - lmLum * 2.5, 0.0, 1.0);
		}
		else if (isVtxLit)
		{
			vec3 probeBase = max(vColor.rgb * min(lmScale, 1.55), vec3(0.24, 0.25, 0.28));
			float wrapNdl = clamp((dot(Nb, L) + 0.35) / 1.35, 0.0, 1.0);
			float hemi = 0.5 + 0.5 * Nb.z;
			vec3 hemiTint = mix(vec3(0.84, 0.86, 0.90), vec3(1.08, 1.08, 1.06), hemi);
			lm = probeBase * hemiTint * (0.80 + 0.28 * wrapNdl);
		}
		else
		{
			float hemi = 0.5 + 0.5 * Nb.z;
			float ndl = max(dot(Nb, L), 0.0);
			vec3 skyAmb = mix(vec3(0.18, 0.20, 0.24), vec3(0.42, 0.46, 0.52), hemi);
			lm = skyAmb + vec3(0.45, 0.43, 0.40) * ndl;
		}

		// Directional bump relief on lightmapped surfaces (ObjLight already evaluates Nb directly)
		if (!useObjLight && (pc.uFlags & 64u) != 0u && (isLm2d || isVtxLit))
		{
			float ndlG = max(dot(N, L), 0.20);
			float ndlB = max(dot(Nb, L), 0.0);
			float bumpMod = mix(1.0, clamp(ndlB / ndlG, 0.62, 1.32), 0.48);
			lm *= bumpMod;
		}

		// 2048x2048 hardware sampler2DShadow + 16-tap wide rotated Vogel/Poisson PCF soft shadows
		if (ubo.uShadowParams.x > 0.5 && !(isVtxLit && !useObjLight && pc.uEmissiveColor.w < 1.4))
		{
			vec3 rawLsh = -vec3(ubo.uLightViewProj[0][2], ubo.uLightViewProj[1][2], ubo.uLightViewProj[2][2]);
			vec3 Lsh = (length(rawLsh) > 1e-5) ? normalize(rawLsh) : L;
			float ndlShRaw = dot(N, Lsh);
			float backFade = smoothstep(0.06, 0.28, ndlShRaw);
			float ndlSh = max(ndlShRaw, 0.0);
			float nrmOff = 0.045 + 0.085 * (1.0 - ndlSh);
			vec3 shadowWorldPos = vWorldPos + N * nrmOff;
			vec4 lp = ubo.uLightViewProj * vec4(shadowWorldPos, 1.0);
			vec2 suv = lp.xy * 0.5 + 0.5;
			float sz = lp.z;
			if (backFade > 0.001 && suv.x > 0.01 && suv.x < 0.99 && suv.y > 0.01 && suv.y < 0.99 && sz > 0.0 && sz < 1.0)
			{
				float bias = ubo.uShadowParams.w * (1.0 + (1.0 - ndlSh) * 2.0);
				float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
				float angle = ign * 6.2831853;
				float sa = sin(angle);
				float ca = cos(angle);
				mat2 rot = mat2(ca, -sa, sa, ca);
				float filterRad = ubo.uShadowParams.y * 2.6;
				float vis = 0.0;
				const vec2 kPoisson[16] = vec2[16](
					vec2(-0.94201624, -0.39906216), vec2( 0.94558609, -0.76890725),
					vec2(-0.09418410, -0.92938870), vec2( 0.34495938,  0.29387760),
					vec2(-0.91588581,  0.45771432), vec2(-0.81544232, -0.87912464),
					vec2(-0.38277543,  0.27676845), vec2( 0.97484398,  0.75648379),
					vec2( 0.44323325, -0.97511554), vec2( 0.53742981, -0.47373420),
					vec2(-0.26496911, -0.41893023), vec2( 0.79197514,  0.19090188),
					vec2(-0.24188840,  0.99706507), vec2(-0.81409955,  0.91437590),
					vec2( 0.19984126,  0.78641367), vec2( 0.14383161, -0.14100790)
				);
				for (int si = 0; si < 16; si++)
				{
					vec2 off = (rot * kPoisson[si]) * filterRad;
					vis += texture(uShadowMap, vec3(suv + off, sz - bias));
				}
				float occ = (1.0 - vis * (1.0 / 16.0)) * backFade;
				float edge = smoothstep(0.01, 0.10, min(min(suv.x, 1.0 - suv.x), min(suv.y, 1.0 - suv.y)));
				vec3 shadowed = lm * (1.0 - occ * edge * ubo.uShadowParams.z);
				if (useObjLight)
				{
					vec3 floorAmb = max(ubo.uObjLights[pc.uObjLightIndex].ambient.rgb * 0.90, vec3(0.08));
					lm = max(shadowed, min(lm, floorAmb));
				}
				else
				{
					lm = max(shadowed, lm * 0.62);
				}
			}
		}

		col = albedo * lm * pc.uTint.rgb;

		// Specular highlight & subtle hemisphere environment sheen for metal/glossy/reflective surfaces
		vec3 V = normalize(ubo.uCameraPos_FogStart.xyz - vWorldPos);
		bool hasSpec = ((pc.uFlags & (1024u | 8192u | 524288u)) != 0u || pc.uSpecColorStr.a > 0.01);
		if (hasSpec)
		{
			bool hasEnv = (pc.uFlags & 8192u) != 0u;
			bool highEnv = (pc.uFlags & 524288u) != 0u;
			float specMask = ((pc.uFlags & 1024u) != 0u) ? base.a : (hasEnv ? 0.45 : 0.25);
			float specStr = (pc.uSpecColorStr.a > 0.01) ? pc.uSpecColorStr.a : 0.35;
			vec3 H = normalize(L + V);
			float spec = pow(max(dot(Nb, H), 0.0), highEnv ? 36.0 : 24.0) * specMask * specStr;
			float lmLum = dot(lm, vec3(0.299, 0.587, 0.114));
			vec3 keySpecCol = pc.uSpecColorStr.rgb;
			if ((pc.uFlags & 131072u) != 0u)
			{
				keySpecCol *= mix(vec3(1.0), unpackRgb24(pc.uChangeColor0) * 1.35 + vec3(0.18), 0.45);
			}
			vec3 keySpecGain = useObjLight
				? max(ubo.uObjLights[pc.uObjLightIndex].keyCol.rgb * 1.45, vec3(clamp(lmLum * 1.4, 0.16, 1.6)))
				: vec3(clamp(lmLum * 1.4, 0.16, 1.6));
			col += keySpecCol * spec * keySpecGain;

			if (useObjLight && (rimLightCol.r + rimLightCol.g + rimLightCol.b) > 0.02)
			{
				vec3 H1 = normalize(rimLightDir + V);
				float spec1 = pow(max(dot(Nb, H1), 0.0), 20.0) * specMask * specStr * 0.55;
				col += rimLightCol * spec1;
			}

			vec3 R = reflect(-V, Nb);
			float fresnel = pow(1.0 - max(dot(Nb, V), 0.0), 3.0);
			if ((pc.uFlags & 1048576u) != 0u)
			{
				// Real Vulkan cubemap reflection with Halo 2 perpendicular/parallel Fresnel constants
				float perpA = float(pc.uEnvFresnelPacked & 0xFFu) / 255.0;
				float paraA = float((pc.uEnvFresnelPacked >> 8) & 0xFFu) / 255.0;
				vec3 envCol = texture(uEnvMapTex, R).rgb;
				if ((pc.uFlags & 131072u) == 0u && pc.uChangeColor2 != 0u)
				{
					vec3 tPerp = unpackRgb24(pc.uChangeColor2);
					vec3 tPara = (pc.uEnvTintPara != 0u) ? unpackRgb24(pc.uEnvTintPara) : mix(tPerp, vec3(1.0), 0.35);
					envCol *= mix(tPerp, tPara, fresnel);
				}
				float fWeight = (perpA > 0.01 || paraA > 0.01) ? mix(perpA, paraA, fresnel) : mix(0.28, 0.72, fresnel);
				if (highEnv)
				{
					float keyGlint = pow(max(dot(R, normalize(L + vec3(0.0, 0.0, 0.6))), 0.0), 8.0);
					envCol *= (1.0 + 0.40 * keyGlint);
					col += envCol * specMask * clamp(fWeight * 1.25, 0.38, 1.15) * clamp(lmLum + 0.72, 0.72, 1.35);
				}
				else if ((pc.uFlags & 131072u) != 0u)
				{
					vec3 ccEnvTint = mix(vec3(1.0), unpackRgb24(pc.uChangeColor0) * 1.35 + vec3(0.16), 0.62);
					col += envCol * ccEnvTint * specMask * clamp(fWeight * 0.95, 0.24, 0.86) * clamp(lmLum * 1.05 + 0.52, 0.52, 1.35);
				}
				else
				{
					col += envCol * specMask * clamp(fWeight * 0.90, 0.20, 0.82) * clamp(lmLum + 0.44, 0.44, 1.20);
				}
				if (highEnv || (pc.uFlags & 131072u) != 0u)
				{
					float hiLum = max(col.r, max(col.g, col.b));
					bloomMask = max(bloomMask, clamp((hiLum - 0.80) * 1.35, 0.0, 0.72));
				}
			}
			else
			{
				float envH = 0.5 + 0.5 * R.z;
				vec3 envLow = vec3(0.16, 0.17, 0.20);
				vec3 envHigh = vec3(0.48, 0.56, 0.68);
				float fogLum = dot(ubo.uFogColor_FogDensity.rgb, vec3(0.299, 0.587, 0.114));
				if (hasEnv && fogLum > 0.02)
				{
					envLow = mix(envLow, ubo.uFogColor_FogDensity.rgb * 0.55, 0.65);
					envHigh = mix(envHigh, ubo.uFogColor_FogDensity.rgb * 1.15 + vec3(0.12, 0.16, 0.22), 0.65);
				}
				vec3 envCol = mix(envLow, envHigh, envH);
				float envGain = hasEnv
					? (((pc.uFlags & 131072u) != 0u) ? (0.12 + 0.28 * fresnel) : (0.28 + 0.48 * fresnel))
					: (0.12 + 0.22 * fresnel);
				if (hasEnv && (pc.uFlags & 131072u) == 0u && pc.uChangeColor2 != 0u)
				{
					envCol = mix(envCol, unpackRgb24(pc.uChangeColor2) * (0.45 + 0.75 * envH), 0.78);
					envGain *= clamp(specStr * 1.45, 0.55, 1.50);
				}
				if (highEnv)
				{
					float keyGlint = pow(max(dot(R, normalize(L + vec3(0.0, 0.0, 0.6))), 0.0), 6.0);
					envCol += envCol * (0.45 + 0.90 * keyGlint);
					envGain = (0.48 + 0.65 * fresnel) * clamp(specStr * 1.35, 0.85, 1.65);
					col += envCol * specMask * envGain * clamp(lmLum + 0.52, 0.52, 1.40);
				}
				else
				{
					col += envCol * specMask * envGain * clamp(lmLum + 0.28, 0.25, 1.25);
				}
			}
		}

		// Active dynamic world lights (flashlights, muzzle flashes, explosions, cinematic lights)
		int nDyn = int(ubo.uLightCounts.x + 0.5);
		for (int li = 0; li < 16; li++)
		{
			if (li >= nDyn) break;
			DynLight dl = ubo.uDynLights[li];
			vec3 toL = dl.pos_invRadius.xyz - vWorldPos;
			float d = length(toL);
			float linAtt = clamp(1.0 - d * dl.pos_invRadius.w, 0.0, 1.0);
			float att = mix(linAtt, linAtt * linAtt, 0.45);
			if (att <= 0.001) continue;
			vec3 lDir = toL / max(d, 0.001);
			if (dl.color_type.w > 0.5)
			{
				float cone = dot(-lDir, dl.dir_spotCos.xyz);
				att *= smoothstep(dl.dir_spotCos.w, min(dl.dir_spotCos.w + 0.16, 0.99), cone);
				if (att <= 0.001) continue;
			}
			float ndl = max(dot(Nb, lDir), 0.0);
			col += albedo * dl.color_type.rgb * (ndl * att * 1.15);
			if (hasSpec && ndl > 0.0)
			{
				vec3 Hd = normalize(lDir + V);
				float dSpecMask = ((pc.uFlags & 1024u) != 0u) ? base.a : 0.65;
				float ds = pow(max(dot(Nb, Hd), 0.0), 24.0) * att * 0.62 * dSpecMask;
				col += dl.color_type.rgb * ds;
			}
		}

		// Self-illumination (skip when uIllumTex holds a 3rd-bitmap alpha-test mask: VK_WEXTRA_ALPHA_TEST_IN_ILLUM = 16u)
		if ((pc.uFlags & 512u) != 0u && (pc.uExtraFlags & 16u) == 0u)
		{
			vec4 texIll = texture(uIllumTex, vUv0 * pc.uBumpIllumScales.zw);
			vec3 ill = ((pc.uExtraFlags & 512u) != 0u)
				? evalIllum3Channel(texIll.rgb)
				: ((((pc.uExtraFlags & 256u) != 0u) ? vec3(max(texIll.g, texIll.b)) : texIll.rgb) * pc.uEmissiveColor.rgb);
			col += ill;
			bloomMask = max(bloomMask, clamp(dot(ill, vec3(0.299, 0.587, 0.114)) * 1.15, 0.0, 1.0));
		}

		// Smooth filmic shoulder preserving full midtone brightness [0..1]
		col = col / (1.0 + max(col - vec3(1.0), vec3(0.0)) * 0.45);

		// Xbox view-Z projection for atmospheric, secondary, and planar/immersed fog
		// Matches versions/02.09.27.09809/source/rasterizer/xbox/rasterizer_xbox_fog.cpp:193-260
		float fwdLen = length(ubo.uCameraForward_PlanarMin.xyz);
		vec3 relPos = vWorldPos - ubo.uCameraPos_FogStart.xyz;
		float viewZ = (fwdLen > 0.001)
			? dot(relPos, ubo.uCameraForward_PlanarMin.xyz / fwdLen)
			: length(relPos);

		// Primary atmospheric fog
		if (ubo.uFogColor_FogDensity.w > 0.0 && (pc.uFlags & 16u) == 0u)
		{
			float maxD = (ubo.uPlanarFogParams.w > 0.001) ? clamp(ubo.uPlanarFogParams.w, 0.0, 1.0) : 1.0;
			float fogF = clamp((viewZ - ubo.uCameraPos_FogStart.w) * ubo.uFogColor_FogDensity.w, 0.0, maxD);
			col = mix(col, ubo.uFogColor_FogDensity.rgb, fogF);
		}

		// Secondary atmospheric fog band
		if (ubo.uSecondaryFogParams.z > 0.001 && (pc.uFlags & 16u) == 0u)
		{
			float secRange = max(0.0001, ubo.uSecondaryFogParams.y - ubo.uSecondaryFogParams.x);
			float secF = clamp((viewZ - ubo.uSecondaryFogParams.x) / secRange, 0.0, 1.0) * clamp(ubo.uSecondaryFogParams.z, 0.0, 1.0);
			col = mix(col, ubo.uSecondaryFogColor.rgb, secF);
		}

		// Planar & immersed fog (exact Xbox eye-depth + pixel-depth + view-Z range attenuation)
		if (ubo.uPlanarFogColor_MaxDensity.w > 0.001 && (pc.uFlags & 16u) == 0u)
		{
			float invDepth = 1.0 / max(0.0001, ubo.uPlanarFogParams.x);
			float invDist = 1.0 / max(0.0001, ubo.uPlanarFogParams.y);
			float planeDist = dot(ubo.uFogPlane.xyz, vWorldPos) - ubo.uFogPlane.w;
			float eyeDepthF = clamp(ubo.uSecondaryFogParams.w, 0.0, 1.0);
			float pixDepthF = clamp(-planeDist * invDepth, 0.0, 1.0);
			float depthF = max(eyeDepthF, pixDepthF);
			if (depthF > 0.0001)
			{
				float distF = clamp((viewZ - ubo.uCameraForward_PlanarMin.w) * invDist, 0.0, 1.0);
				float pf = clamp(depthF * distF * clamp(ubo.uPlanarFogColor_MaxDensity.w, 0.0, 1.0), 0.0, 1.0);
				col = mix(col, ubo.uPlanarFogColor_MaxDensity.rgb, pf);
			}
		}

		// Opaque/alpha-test output alpha 1.0; transparent pipelines blend alpha
		outAlpha = ((pc.uFlags & 4096u) != 0u)
			? clamp(vColor.a * pc.uTint.a, 0.0, 1.0)
			: (((pc.uFlags & 16u) != 0u) ? clamp(pc.uTint.a * base.a, 0.0, 1.0) : clamp(base.a * pc.uTint.a, 0.0, 1.0));
		if (isLm2d || isVtxLit)
		{
			// Preserve full opacity for opaque materials where base.a is a specular mask
			if ((pc.uFlags & 1024u) != 0u || (pc.uFlags & 256u) != 0u)
			{
				outAlpha = clamp(pc.uTint.a, 0.0, 1.0);
			}
		}
		if ((pc.uExtraFlags & 128u) != 0u)
		{
			outAlpha = bloomMask;
		}
	}

	outColor = vec4(col, outAlpha);
}
