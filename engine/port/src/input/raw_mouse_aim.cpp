#include "raw_mouse_aim.h"

#include <math.h>

namespace {

static float const k_pi = 3.14159265358979323846f;

bool is_finite_f(float v)
{
	return (v == v) && (v >= -3.402823e38f && v <= 3.402823e38f);
}

float clamp_f(float v, float lo, float hi)
{
	if (!is_finite_f(v)) return lo;
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

} // namespace

bool oh2_raw_mouse_compute_deltas(
	int dx,
	int dy,
	oh2_raw_mouse_params const &params,
	float *out_delta_yaw,
	float *out_delta_pitch)
{
	if (out_delta_yaw) *out_delta_yaw = 0.0f;
	if (out_delta_pitch) *out_delta_pitch = 0.0f;
	if (dx == 0 && dy == 0) return false;
	if (!is_finite_f(params.sensitivity) || !is_finite_f(params.zoom_magnification) || !is_finite_f(params.stun_multiplier))
	{
		return false;
	}

	float sens = clamp_f(params.sensitivity, 0.1f, 5.0f);
	float zoom_scale = (params.zoom_magnification > 1.0f) ? (1.0f / params.zoom_magnification) : 1.0f;
	float stun_scale = clamp_f(params.stun_multiplier, 0.0f, 1.0f);
	float scale = k_oh2_raw_mouse_rad_per_count * sens * zoom_scale * stun_scale;

	float yaw = -(float)dx * scale;
	float pitch = (params.invert_y ? 1.0f : -1.0f) * (float)dy * scale;

	if (!is_finite_f(yaw) || !is_finite_f(pitch)) return false;

	yaw = clamp_f(yaw, -k_pi, k_pi);
	pitch = clamp_f(pitch, -k_pi, k_pi);

	if (out_delta_yaw) *out_delta_yaw = yaw;
	if (out_delta_pitch) *out_delta_pitch = pitch;
	return (yaw != 0.0f || pitch != 0.0f);
}
