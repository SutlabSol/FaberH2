#ifndef __OPENH2_RAW_MOUSE_AIM_H__
#define __OPENH2_RAW_MOUSE_AIM_H__
#pragma once

/* Pure, asset-free direct raw mouse delta -> Halo 2 look radian conversion.
 * Matches Halo 2's verified sign conventions (input_abstraction.cpp):
 *   +dx (mouse right) -> negative delta_yaw
 *   -dy (mouse up)    -> positive delta_pitch (when invert_y is false)
 */

static float const k_oh2_raw_mouse_rad_per_count = 0.0022f;

struct oh2_raw_mouse_params
{
	float sensitivity;        /* clamped [0.1, 5.0] */
	bool invert_y;            /* effective XOR of config invert_y and profile invert_pitch */
	float zoom_magnification; /* <= 1.0 when unzoomed; > 1.0 divides sensitivity by magnification */
	float stun_multiplier;    /* clamped [0.0, 1.0] */
};

/* Converts raw mouse pixel deltas (dx, dy) into finite, clamped Halo 2 yaw/pitch radians.
 * Returns true if non-zero finite angular deltas were produced.
 */
bool oh2_raw_mouse_compute_deltas(
	int dx,
	int dy,
	oh2_raw_mouse_params const &params,
	float *out_delta_yaw,
	float *out_delta_pitch);

#endif // __OPENH2_RAW_MOUSE_AIM_H__
