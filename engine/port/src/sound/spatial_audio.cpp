#include "spatial_audio.h"

#include <math.h>
#include <string.h>

static inline bool sa_is_finite(float x)
{
	return (x == x) && (x > -1e30f) && (x < 1e30f);
}

static inline float sa_clamp(float x, float lo, float hi)
{
	if (!sa_is_finite(x)) return lo;
	if (x < lo) return lo;
	if (x > hi) return hi;
	return x;
}

static float one_pole_lpf_coeff(float cutoff_hz, float sample_rate_hz)
{
	if (sample_rate_hz < 8000.0f) sample_rate_hz = 44100.0f;
	float max_fc = sample_rate_hz * 0.45f;
	if (!sa_is_finite(cutoff_hz) || cutoff_hz >= max_fc) return 1.0f;
	if (cutoff_hz < 80.0f) cutoff_hz = 80.0f;
	float c = 1.0f - expf(-6.2831853f * cutoff_hz / sample_rate_hz);
	return sa_clamp(c, 0.01f, 1.0f);
}

void oh2_spatial_state_reset(oh2_spatial_source_state *state)
{
	if (!state) return;
	memset(state, 0, sizeof(*state));
}

void oh2_spatial_compute(
	oh2_spatial_voice_params const *params,
	oh2_spatial_computed *out)
{
	if (!out) return;
	out->gain_l = 0.70710678f;
	out->gain_r = 0.70710678f;
	out->wet_gain_scale = 1.0f;
	out->itd_delay_l = 0.0f;
	out->itd_delay_r = 0.0f;
	out->dry_lpf_coeff = 1.0f;
	out->elev_shelf_gain = 0.0f;
	if (!params) return;

	float sr = (sa_is_finite(params->sample_rate_hz) && params->sample_rate_hz >= 8000.0f)
		? params->sample_rate_hz : 44100.0f;
	float x = sa_is_finite(params->pos_x) ? params->pos_x : 0.0f;
	float y = sa_is_finite(params->pos_y) ? params->pos_y : 0.0f;
	float z = sa_is_finite(params->pos_z) ? params->pos_z : 0.0f;
	float obstr = sa_clamp(params->obstruction, 0.0f, 1.0f);
	float occl = sa_clamp(params->occlusion, 0.0f, 1.0f);

	float dist_sq = x * x + y * y + z * z;
	float dist = sqrtf(dist_sq);
	const float k_near_field = 0.25f;
	float eff_dist = (dist > k_near_field) ? dist : k_near_field;

	/* Normalized 3D direction in listener-local space (+X fwd, +Y left, +Z up) */
	float nx = x / eff_dist;
	float ny = y / eff_dist;
	float nz = z / eff_dist;

	/* Smooth near-field blend inside 0.25 wu to avoid hard pan snaps across the head */
	float near_blend = sa_clamp(dist / k_near_field, 0.0f, 1.0f);

	/* Lateral pan: -1 = hard left (+Y), +1 = hard right (-Y).
	 * Preserve a small contralateral bleed (~-17 dB) so the ITD delay remains
	 * audible on headphones and hard-panned sources never vanish in one ear. */
	float pan = sa_clamp(-ny * near_blend, -1.0f, 1.0f);
	float pan_l = sqrtf(0.02f + 0.96f * 0.5f * (1.0f - pan));
	float pan_r = sqrtf(0.02f + 0.96f * 0.5f * (1.0f + pan));

	/* Interaural Time Delay (ITD): max 0.65 ms on contralateral ear */
	float max_itd = 0.00065f * sr;
	if (max_itd > (float)k_oh2_spatial_max_itd_samples)
		max_itd = (float)k_oh2_spatial_max_itd_samples;
	float itd = fabsf(pan) * max_itd;
	if (pan >= 0.0f)
	{
		/* Sound on right -> left ear delayed */
		out->itd_delay_l = itd;
		out->itd_delay_r = 0.0f;
	}
	else
	{
		/* Sound on left -> right ear delayed */
		out->itd_delay_l = 0.0f;
		out->itd_delay_r = itd;
	}

	/* Rear hemisphere head-shadow cue: Front (+X) stays full-bandwidth,
	 * Back (-X) darkens smoothly and attenuates slightly (~ -1.5 dB directly behind). */
	float rear_amt = sa_clamp((-nx) * near_blend, 0.0f, 1.0f);
	float rear_gain = 1.0f - 0.16f * rear_amt; /* ~ -1.5 dB at directly behind */

	/* Elevation pinna contour:
	 * Above (+Z) gets a gentle high-frequency lift, Below (-Z) gets a gentle warmth dip. */
	float elev = sa_clamp(nz * near_blend, -1.0f, 1.0f);
	float elev_gain = 1.0f - 0.06f * (elev < 0.0f ? -elev : 0.0f);
	out->elev_shelf_gain = elev * 0.35f;

	/* Direct-path low-pass cutoff combines rear pinna shadow, obstruction, and occlusion.
	 * Obstruction filters ONLY the direct path (reverb wet stays intact).
	 * Occlusion filters and attenuates BOTH direct path and reverb wet send. */
	float fc = sr * 0.45f;
	if (rear_amt > 0.001f)
	{
		float rear_fc = 18000.0f - rear_amt * 13000.0f; /* 18 kHz front -> 5 kHz behind */
		if (rear_fc < fc) fc = rear_fc;
	}
	if (obstr > 0.001f)
	{
		float obstr_fc = 18000.0f * powf(1200.0f / 18000.0f, obstr);
		if (obstr_fc < fc) fc = obstr_fc;
	}
	if (occl > 0.001f)
	{
		float occl_fc = 18000.0f * powf(650.0f / 18000.0f, occl);
		if (occl_fc < fc) fc = occl_fc;
	}

	float obstr_gain = 1.0f - 0.45f * obstr;
	float occl_direct_gain = sa_clamp(1.0f - 0.65f * occl, 0.12f, 1.0f);
	float occl_wet_gain = sa_clamp(1.0f - 0.72f * occl, 0.08f, 1.0f);

	float direct_scale = rear_gain * elev_gain * obstr_gain * occl_direct_gain;
	out->gain_l = pan_l * direct_scale;
	out->gain_r = pan_r * direct_scale;
	out->wet_gain_scale = occl_wet_gain;
	out->dry_lpf_coeff = one_pole_lpf_coeff(fc, sr);
}

static inline float read_delay_frac(float const *buf, uint32_t write_idx, float delay_samples)
{
	if (delay_samples <= 0.0f)
		return buf[write_idx & k_oh2_spatial_delay_mask];
	float max_d = (float)(k_oh2_spatial_delay_buf_size - 2);
	if (delay_samples > max_d) delay_samples = max_d;
	int i0 = (int)delay_samples;
	float frac = delay_samples - (float)i0;
	float s0 = buf[(write_idx - (uint32_t)i0) & k_oh2_spatial_delay_mask];
	float s1 = buf[(write_idx - (uint32_t)(i0 + 1)) & k_oh2_spatial_delay_mask];
	return s0 + (s1 - s0) * frac;
}

void oh2_spatial_process_sample(
	oh2_spatial_source_state *state,
	oh2_spatial_computed const *cfg,
	float in_l,
	float in_r,
	float *out_l,
	float *out_r)
{
	if (!out_l || !out_r) return;
	if (!state || !cfg)
	{
		*out_l = in_l;
		*out_r = in_r;
		return;
	}

	uint32_t w = state->write_idx & k_oh2_spatial_delay_mask;
	state->delay_l[w] = in_l;
	state->delay_r[w] = in_r;

	float sl = read_delay_frac(state->delay_l, w, cfg->itd_delay_l);
	float sr = read_delay_frac(state->delay_r, w, cfg->itd_delay_r);
	state->write_idx = (w + 1u) & k_oh2_spatial_delay_mask;

	/* Direct-path low-pass (rear head shadow + obstruction + occlusion) */
	float a = cfg->dry_lpf_coeff;
	if (a < 0.9999f)
	{
		state->dry_lp_l += a * (sl - state->dry_lp_l);
		state->dry_lp_r += a * (sr - state->dry_lp_r);
		sl = state->dry_lp_l;
		sr = state->dry_lp_r;
	}
	else
	{
		state->dry_lp_l = sl;
		state->dry_lp_r = sr;
	}

	/* Elevation pinna high-shelf (high band = input - ~2.5 kHz low-pass) */
	const float elev_lp_a = 0.30f;
	state->elev_lp_l += elev_lp_a * (sl - state->elev_lp_l);
	state->elev_lp_r += elev_lp_a * (sr - state->elev_lp_r);
	if (fabsf(cfg->elev_shelf_gain) > 0.001f)
	{
		float hi_l = sl - state->elev_lp_l;
		float hi_r = sr - state->elev_lp_r;
		sl += hi_l * cfg->elev_shelf_gain;
		sr += hi_r * cfg->elev_shelf_gain;
	}

	*out_l = sl * cfg->gain_l;
	*out_r = sr * cfg->gain_r;
}

long oh2_mcpx_pitch_base_for_rate(uint32_t sample_rate_hz)
{
	/* Exact Xbox MCPX bases from versions/02.09.27.09809/source/sound/sound_dsound.h:56-59 */
	if (sample_rate_hz <= 26000u) return -4597L; /* 22.05 kHz */
	if (sample_rate_hz <= 38000u) return -2396L; /* 32.00 kHz */
	return -501L;                                /* 44.10 kHz */
}

float oh2_mcpx_cents_to_pitch_units(uint32_t sample_rate_hz, float cents)
{
	float clamped = oh2_clamp_pitch_cents_xbox(cents);
	float base = (float)oh2_mcpx_pitch_base_for_rate(sample_rate_hz);
	return base + (clamped * (4096.0f / 1200.0f));
}

bool oh2_mcpx_pitch_needs_update(bool force, float old_pitch_units, float new_pitch_units)
{
	if (force) return true;
	return fabsf(new_pitch_units - old_pitch_units) >= 1.5f;
}

float oh2_clamp_pitch_cents_xbox(float cents)
{
	/* Matches calculate_doppler_shift_cents() ratio [0.125 .. 4.0] => [-3600 .. +2400] cents */
	return sa_clamp(cents, -3600.0f, 2400.0f);
}

bool oh2_audio_compute_async_sync_frame_pos(
	double wait_mixer_frames,
	uint32_t mixer_hz,
	uint32_t src_hz,
	uint32_t start_frame,
	uint32_t frame_count,
	double *out_frame_pos)
{
	if (!out_frame_pos) return false;
	if (frame_count == 0u || mixer_hz == 0u || src_hz == 0u)
	{
		*out_frame_pos = 0.0;
		return false;
	}
	double wait_f = (wait_mixer_frames > 0.0 && wait_mixer_frames < 1e12) ? wait_mixer_frames : 0.0;
	double pos = (double)start_frame + (wait_f * (double)src_hz) / (double)mixer_hz;
	if (pos >= (double)frame_count)
	{
		*out_frame_pos = (double)frame_count;
		return false;
	}
	*out_frame_pos = pos;
	return true;
}
