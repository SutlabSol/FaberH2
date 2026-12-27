#version 450

layout(set = 0, binding = 0) uniform sampler2D uTex0;
layout(set = 1, binding = 0) uniform sampler2D uTex1;

layout(push_constant) uniform PushConstants
{
	vec4 viewportScaleOffset;
	vec4 tint0;
	vec4 tint1;
	uint flags; // bit0=hasTex0, bit1=hasTex1, bits2..4=secondaryBlend(0=add,1=mul,2=sub,3=mul2x), bit6=isHud, bits8..10=hudMode
	uint uHudParam0;
	uint uHudParam1;
	uint uHudParam2;
} pc;

vec3 unpackRgb24(uint c)
{
	return vec3(
		float((c >> 16) & 0xFFu) / 255.0,
		float((c >> 8) & 0xFFu) / 255.0,
		float(c & 0xFFu) / 255.0);
}

layout(location = 0) in vec2 vUv0;
layout(location = 1) in vec2 vUv1;
layout(location = 2) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main()
{
	if ((pc.flags & 64u) != 0u && (pc.flags & 1u) != 0u)
	{
		vec4 s = texture(uTex0, vUv0);
		uint hudMode = (pc.flags >> 8u) & 7u;

		if (hudMode == 1u)
		{
			// shield_test (a8y8: s.r = gradient 0..1, s.a = bar shape mask)
			if (s.a < 0.02) discard;
			float fill = clamp(pc.tint1.a, 0.0, 1.0);
			float prev = clamp(float(pc.uHudParam0) / 65535.0, 0.0, 1.0);
			float grad = s.r;
			vec3 col;
			float a;
			if (grad <= fill + 0.005)
			{
				col = mix(pc.tint1.rgb, pc.tint0.rgb, 0.45 + 0.55 * grad) * 1.15;
				a = s.a * pc.tint0.a;
			}
			else if (grad <= prev + 0.005)
			{
				col = max(unpackRgb24(pc.uHudParam1), vec3(0.85, 0.92, 1.0));
				a = s.a * pc.tint0.a;
			}
			else
			{
				col = pc.tint1.rgb * 0.40;
				a = s.a * 0.35 * pc.tint0.a;
			}
			outColor = vec4(col, clamp(a, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 2u)
		{
			// widget_simple_flash (reticles, backpack weapons, rocket lock, locator arrows)
			float shape = max(max(s.r, s.g), s.b);
			float effA = (shape > 0.004) ? s.a : 0.0;
			vec3 col = pc.tint0.rgb * (0.65 + 0.45 * shape);
			outColor = vec4(col, clamp(effA * pc.tint0.a, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 3u)
		{
			// scope_masks (shape stored in A only)
			outColor = vec4(pc.tint0.rgb, clamp(s.a * pc.tint0.a, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 4u)
		{
			// widget_legacy_meter / widget_meter_custom (ammo pips, plasma heat/charge, camo, bomb, score_meter)
			// Retail Halo 2 A8R8G8B8 layout: s.g = AA shape mask, s.b = fill threshold gradient, s.a = empty bg alpha.
			float fill = clamp(pc.tint1.a, 0.0, 1.0);
			ivec2 tsz = textureSize(uTex0, 0);
			ivec2 tc = clamp(ivec2(floor(vUv0 * vec2(tsz))), ivec2(0), max(tsz - ivec2(1), ivec2(0)));
			vec4 sn = texelFetch(uTex0, tc, 0);
			// Nearest-texel gradient prevents bilinear threshold bleed between adjacent ammo bullets;
			// fall back to un-premultiplied linear gradient on outer AA fringe pixels.
			float grad = (sn.b > 0.002) ? sn.b : ((s.g > 0.02) ? clamp(s.b / max(s.g, 0.05), 0.0, 1.0) : 0.0);
			float inFill = (fill > 0.002 && grad > 0.002 && grad <= fill + 0.004) ? 1.0 : 0.0;
			vec3 hiCol = (pc.uHudParam0 != 0u) ? unpackRgb24(pc.uHudParam0) : pc.tint0.rgb;
			vec3 fillCol = mix(pc.tint0.rgb, hiCol, fill);
			vec3 col = mix(pc.tint1.rgb, fillCol, inFill);
			float outA = mix(s.a, s.g, inFill) * pc.tint0.a;
			if (outA < 0.004) discard;
			outColor = vec4(col, clamp(outA, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 5u)
		{
			// waypoint_emblem (composite background[bg_idx] + foreground[fg_idx] with 4 player colors)
			vec2 bgUv = ((pc.uHudParam2 & 2u) != 0u) ? vec2(1.0 - vUv0.x, vUv0.y) : vUv0;
			vec2 fgUv = ((pc.uHudParam2 & 4u) != 0u) ? vec2(1.0 - vUv1.x, vUv1.y) : vUv1;
			fgUv = fgUv * 1.2 - 0.1;
			vec4 bg = texture(uTex0, bgUv);
			// Read secondary mask from .b (not .a) so r5g6b5, a1r5g5b5, and a4r4g4b4 all behave identically.
			float bgPrim = bg.r;
			float bgSec  = bg.b;
			float bgA = clamp(max(bgPrim, bgSec), 0.0, 1.0);
			vec3 bgCol = (bgPrim + bgSec > 0.001)
				? mix(pc.tint1.rgb, pc.tint0.rgb, clamp(bgPrim / max(bgPrim + bgSec, 0.001), 0.0, 1.0))
				: pc.tint0.rgb;

			vec3 outRgb = bgCol;
			float outA = bgA;

			if ((pc.flags & 2u) != 0u && fgUv.x >= 0.0 && fgUv.x <= 1.0 && fgUv.y >= 0.0 && fgUv.y <= 1.0)
			{
				vec4 fg = texture(uTex1, fgUv);
				float fgPrim = fg.r;
				float fgSec  = ((pc.uHudParam2 & 1u) != 0u) ? fg.b : 0.0;
				float fgA = clamp(max(fgPrim, fgSec), 0.0, 1.0);
				if (fgA > 0.004)
				{
					vec3 fgPrimCol = unpackRgb24(pc.uHudParam0);
					vec3 fgSecCol  = unpackRgb24(pc.uHudParam1);
					vec3 fgCol = (fgPrim + fgSec > 0.001)
						? mix(fgSecCol, fgPrimCol, clamp(fgPrim / max(fgPrim + fgSec, 0.001), 0.0, 1.0))
						: fgPrimCol;
					outRgb = mix(outRgb, fgCol, fgA);
					outA = max(outA, fgA);
				}
			}

			if (outA < 0.01) discard;
			outColor = vec4(outRgb, clamp(outA * pc.tint0.a, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 6u)
		{
			if ((pc.uHudParam2 & 1u) != 0u)
			{
				// dashlight_generic (fill in tint1, highlight in tint0, white core in uHudParam0)
				vec3 col = mix(pc.tint1.rgb, pc.tint0.rgb, clamp(s.g + s.b * 0.5, 0.0, 1.0));
				col = mix(col, unpackRgb24(pc.uHudParam0), clamp(s.r * 0.7, 0.0, 1.0));
				outColor = vec4(col, clamp(s.a * pc.tint0.a, 0.0, 1.0)) * vColor;
				return;
			}
			else if (pc.uHudParam2 == 2u)
			{
				// waypoint_arrow: R0 = T0.r * primary + T0.g * secondary, A = T0.a * alpha * (1 - os_amt)
				vec3 col = clamp(s.r * pc.tint0.rgb + s.g * pc.tint1.rgb, 0.0, 1.0);
				float outA = clamp(s.a * pc.tint0.a, 0.0, 1.0);
				if (outA < 0.004) discard;
				outColor = vec4(col, outA) * vColor;
				return;
			}
			else if (pc.uHudParam2 == 3u)
			{
				// waypoint_arrow_meter: A8Y8 (s.r = gradient 0..1, s.a = mask), fill = arrow_t
				if (s.a < 0.004) discard;
				float fill = clamp(pc.tint1.a, 0.0, 1.0);
				float inFill = (fill > 0.002 && s.r <= fill + 0.004) ? 1.0 : 0.0;
				vec3 col = clamp(inFill * pc.tint0.rgb + s.a * pc.tint1.rgb, 0.0, 1.0);
				float outA = clamp(s.a * mix(0.5, 1.0, inFill) * pc.tint0.a, 0.0, 1.0);
				if (outA < 0.004) discard;
				outColor = vec4(col, outA) * vColor;
				return;
			}
			else if (pc.uHudParam2 == 4u)
			{
				// waypoint_icon_meter: A8Y8 (s.r = gradient 0..1, s.a = mask), fill = theta
				if (s.a < 0.004) discard;
				float fill = clamp(pc.tint1.a, 0.0, 1.0);
				if (fill <= 0.002 || s.r > fill + 0.004) discard;
				float outA = clamp(s.a * pc.tint0.a, 0.0, 1.0);
				if (outA < 0.004) discard;
				outColor = vec4(pc.tint0.rgb, outA) * vColor;
				return;
			}
			else if (pc.uHudParam2 == 5u)
			{
				// Motion sensor blip clipped by Xbox circular sweep mask (uTex1) + radial disc clip
				if (vUv1.x < 0.0 || vUv1.x > 1.0 || vUv1.y < 0.0 || vUv1.y > 1.0) discard;
				float maskA = ((pc.flags & 2u) != 0u) ? texture(uTex1, vUv1).a : 1.0;
				float radMask = 1.0 - smoothstep(0.475, 0.498, length(vUv1 - vec2(0.5)));
				float clip = maskA * radMask;
				if (clip < 0.004) discard;
				vec3 col = s.rgb * vColor.rgb * clip;
				float outA = clamp(s.a * clip, 0.0, 1.0);
				outColor = vec4(col, outA);
				return;
			}
			// Direct RGBA HUD icon (rank_icons, player_training)
			outColor = vec4(s.rgb * pc.tint0.rgb, clamp(s.a * pc.tint0.a, 0.0, 1.0)) * vColor;
			return;
		}
		else if (hudMode == 7u)
		{
			// Motion sensor circular backdrop + sweep ring with Xbox D3DTADDRESS_BORDER + mask (VK_BLEND_PREMUL_ALPHA)
			bool inSweep = (vUv0.x >= 0.0 && vUv0.x <= 1.0 && vUv0.y >= 0.0 && vUv0.y <= 1.0);
			vec4 sw = inSweep ? texture(uTex0, vUv0) : vec4(0.0, 0.0, 0.0, 70.0 / 255.0);
			float maskA = ((pc.flags & 2u) != 0u) ? texture(uTex1, vUv1).a : 1.0;
			float radMask = 1.0 - smoothstep(0.475, 0.498, length(vUv1 - vec2(0.5)));
			float clip = maskA * radMask;
			if (clip < 0.004) discard;
			float discA = clamp(max(sw.a, 70.0 / 255.0) * clip * pc.tint0.a, 0.0, 1.0);
			vec3 col = pc.tint0.rgb * (0.18 * discA) + sw.rgb * pc.tint0.rgb * clip;
			outColor = vec4(col, discA) * vColor;
			return;
		}

		// hudMode == 0u: widget_gradient_flash / widget_simple_custom
		vec3 bodyCol = mix(pc.tint1.rgb, unpackRgb24(pc.uHudParam0), clamp(s.b, 0.0, 1.0));
		vec3 hudCol = mix(bodyCol, pc.tint0.rgb, clamp(s.g, 0.0, 1.0));
		float vis = max(max(s.r, s.g), s.b);
		// Preserve translucent alpha-only pixels (e.g. motion_sensor's (0,0,0,36..92) blue disc inlay).
		float hudA = ((vis > 0.004 || s.a < 0.995) ? s.a : 0.0) * pc.tint0.a;
		if (s.r > 0.01 && abs(s.r - s.g) < 0.02 && abs(s.g - s.b) < 0.02)
		{
			hudCol = mix(pc.tint1.rgb, pc.tint0.rgb, s.r);
			hudA = s.a * pc.tint0.a;
		}
		outColor = vec4(hudCol, clamp(hudA, 0.0, 1.0)) * vColor;
		return;
	}

	vec4 c0 = ((pc.flags & 1u) != 0u) ? texture(uTex0, vUv0) : vec4(1.0);
	c0 *= pc.tint0;

	if ((pc.flags & 2u) != 0u)
	{
		vec4 c1 = texture(uTex1, vUv1) * pc.tint1;
		uint mode = (pc.flags >> 2u) & 7u;
		if (mode == 0u)
		{
			c0 += c1;
		}
		else if (mode == 1u)
		{
			c0 *= c1;
		}
		else if (mode == 2u)
		{
			c0 -= c1;
		}
		else if (mode == 3u)
		{
			c0 = clamp(c0 * c1 * 2.0, 0.0, 1.0);
		}
		else
		{
			c0 *= c1;
		}
	}

	vec4 finalCol = c0 * vColor;
	if ((pc.flags & 128u) != 0u)
	{
		// Multiply blend: lerp toward 1.0 as alpha fades so transparent edges leave framebuffer untouched
		outColor = vec4(mix(vec3(1.0), finalCol.rgb, finalCol.a), finalCol.a);
		return;
	}
	outColor = finalCol;
}
