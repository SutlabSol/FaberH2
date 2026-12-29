#version 450

layout(set = 0, binding = 0) uniform sampler2D uSrc0;
layout(set = 0, binding = 1) uniform sampler2D uSrc1;

layout(push_constant) uniform PostProcessPushConstants
{
	vec4 uParams0;      // x=mode (0=horiz blur, 1=vert blur+bloom+desat composite), y=blurAmount, z=blurRadiusPx, w=desatAmount
	vec4 uDesatColor;   // rgb=egor desaturate tint color, w=bloomIntensity
	vec4 uTexelBloom;   // xy=1/srcExtent, z=bloomThreshold, w=zoomBlurAmount
	vec4 uZoomParams;   // xy=zoomCenter, z=zoomFalloff, w=zoomCutoff
	vec4 uOverlayColor; // rgb=overlay tint color, w=overlayAlpha
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main()
{
	const float w[5] = float[5](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
	float rad = max(pc.uParams0.z, 1.0);
	float blurRad = (pc.uParams0.y < 0.05 && pc.uDesatColor.w > 0.001) ? max(rad * 2.1, 4.2) : rad;

	if (pc.uParams0.x < 0.5)
	{
		// Mode 0: Horizontal 9-tap Gaussian blur from uSrc0 (full-res scene RGBA incl. bloom alpha) into half-res blur target
		vec2 stepX = vec2(pc.uTexelBloom.x * blurRad, 0.0);
		vec4 sum = texture(uSrc0, vUv) * w[0];
		for (int i = 1; i < 5; i++)
		{
			vec2 off = stepX * float(i);
			sum += texture(uSrc0, clamp(vUv + off, vec2(0.0), vec2(1.0))) * w[i];
			sum += texture(uSrc0, clamp(vUv - off, vec2(0.0), vec2(1.0))) * w[i];
		}
		outColor = vec4(sum.rgb, clamp(sum.a, 0.0, 1.0));
		return;
	}

	// Mode 1: Vertical 9-tap Gaussian blur from uSrc1 (half-res horizontal blur RGBA) + composite with sharp uSrc0
	vec3 sharp = texture(uSrc0, vUv).rgb;
	if (pc.uTexelBloom.w > 0.001)
	{
		vec2 center = pc.uZoomParams.xy;
		vec2 delta = vUv - center;
		float dist = length(delta);
		float falloff = max(pc.uZoomParams.z, 0.05);
		float cutoff = clamp(pc.uZoomParams.w, 0.0, max(falloff - 0.01, 0.0));
		float zMask = smoothstep(cutoff, falloff, dist);
		vec3 zSum = sharp;
		for (int zi = 1; zi < 8; zi++)
		{
			float s = 1.0 - float(zi) * 0.016 * pc.uTexelBloom.w * zMask;
			zSum += texture(uSrc0, clamp(center + delta * s, vec2(0.0), vec2(1.0))).rgb;
		}
		sharp = mix(sharp, zSum * (1.0 / 8.0), clamp(pc.uTexelBloom.w, 0.0, 1.0));
	}

	vec2 stepY = vec2(0.0, pc.uTexelBloom.y * blurRad);
	vec4 blurred = texture(uSrc1, vUv) * w[0];
	for (int i = 1; i < 5; i++)
	{
		vec2 off = stepY * float(i);
		blurred += texture(uSrc1, clamp(vUv + off, vec2(0.0), vec2(1.0))) * w[i];
		blurred += texture(uSrc1, clamp(vUv - off, vec2(0.0), vec2(1.0))) * w[i];
	}

	vec3 col = mix(sharp, blurred.rgb, clamp(pc.uParams0.y, 0.0, 1.0));

	if (pc.uDesatColor.w > 0.001)
	{
		vec3 thrBloom = max(blurred.rgb - vec3(pc.uTexelBloom.z), vec3(0.0));
		vec3 matBloom = blurred.rgb * clamp(blurred.a, 0.0, 1.0) * 1.35;
		col += max(thrBloom, matBloom) * pc.uDesatColor.w;
	}

	if (pc.uParams0.w > 0.001)
	{
		float lum = clamp(dot(col, vec3(0.35, 0.55, 0.10)), 0.0, 1.0);
		vec3 darkFloor = pc.uDesatColor.rgb * 0.18;
		vec3 hiTint = pc.uDesatColor.rgb * 1.50 + vec3(0.01, 0.015, 0.03);
		vec3 graded = mix(darkFloor, hiTint, pow(lum, 0.90));
		col = mix(col, graded, clamp(pc.uParams0.w, 0.0, 1.0));
	}

	if (pc.uOverlayColor.a > 0.001)
	{
		col = mix(col, pc.uOverlayColor.rgb, clamp(pc.uOverlayColor.a, 0.0, 1.0));
	}

	// Gentle CRT shadow toe matched to retail xemu blacks without lifting dark space/interiors or desaturating midtones
	float lumPost = clamp(dot(col, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);
	if (lumPost > 0.015 && pc.uOverlayColor.a < 0.95)
	{
		float shadowW = pow(1.0 - lumPost, 2.0);
		vec3 lifted = pow(max(col, vec3(0.0)), vec3(0.92));
		col = mix(col, lifted, 0.22 * shadowW);
	}

	outColor = vec4(clamp(col, 0.0, 1.0), 1.0);
}
