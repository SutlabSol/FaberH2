#include "reverb_dsp.h"

#include <math.h>
#include <string.h>

static inline bool rv_is_finite(float x)
{
	return (x == x) && (x > -1e30f) && (x < 1e30f);
}

static inline float rv_clamp(float x, float lo, float hi)
{
	if (!rv_is_finite(x)) return lo;
	if (x < lo) return lo;
	if (x > hi) return hi;
	return x;
}

static inline float rv_flush_denormal(float x)
{
	if (!rv_is_finite(x)) return 0.0f;
	return (fabsf(x) < 1e-20f) ? 0.0f : x;
}

static inline float rv_db_to_linear(float db)
{
	if (!rv_is_finite(db) || db <= -90.0f) return 0.0f;
	if (db >= 0.0f) return 1.0f;
	return powf(10.0f, db * (1.0f / 20.0f));
}

oh2_reverb_dsp::oh2_reverb_dsp()
{
	memset(this, 0, sizeof(*this));
	init(44100u);
}

void oh2_reverb_dsp::init(uint32_t sample_rate)
{
	if (sample_rate < 8000u) sample_rate = 8000u;
	if (sample_rate > 48000u) sample_rate = 48000u;
	m_sample_rate = sample_rate;
	m_enabled = false;

	memset(&m_params, 0, sizeof(m_params));
	m_params.room_intensity_db = -100.0f;
	m_params.room_intensity_hf_db = 0.0f;
	m_params.decay_time_sec = 1.0f;
	m_params.decay_hf_ratio = 0.5f;
	m_params.reflections_intensity_db = -10.0f;
	m_params.reflections_delay_sec = 0.015f;
	m_params.reverb_intensity_db = 0.0f;
	m_params.reverb_delay_sec = 0.020f;
	m_params.diffusion = 0.7f;
	m_params.density = 0.7f;

	/* Prime-length comb & all-pass delay lengths scaled to mixer sample rate. */
	static float const k_comb_ms_l[k_num_combs] = { 29.7f, 37.1f, 41.1f, 43.7f };
	static float const k_comb_ms_r[k_num_combs] = { 30.8f, 38.4f, 42.3f, 45.1f };
	static float const k_ap_ms_l[k_num_allpass] = { 5.0f, 1.7f };
	static float const k_ap_ms_r[k_num_allpass] = { 5.6f, 2.1f };

	for (int i = 0; i < k_num_combs; i++)
	{
		uint32_t ll = (uint32_t)(k_comb_ms_l[i] * 0.001f * (float)m_sample_rate);
		uint32_t lr = (uint32_t)(k_comb_ms_r[i] * 0.001f * (float)m_sample_rate);
		if (ll < 16u) ll = 16u;
		if (lr < 16u) lr = 16u;
		if (ll >= k_max_comb_samples) ll = k_max_comb_samples - 1u;
		if (lr >= k_max_comb_samples) lr = k_max_comb_samples - 1u;
		m_comb_l[i].len = ll;
		m_comb_r[i].len = lr;
	}
	for (int i = 0; i < k_num_allpass; i++)
	{
		uint32_t ll = (uint32_t)(k_ap_ms_l[i] * 0.001f * (float)m_sample_rate);
		uint32_t lr = (uint32_t)(k_ap_ms_r[i] * 0.001f * (float)m_sample_rate);
		if (ll < 8u) ll = 8u;
		if (lr < 8u) lr = 8u;
		if (ll >= k_max_allpass_samples) ll = k_max_allpass_samples - 1u;
		if (lr >= k_max_allpass_samples) lr = k_max_allpass_samples - 1u;
		m_ap_l[i].len = ll;
		m_ap_r[i].len = lr;
	}

	/* ~20 ms one-pole smoothing coefficient */
	m_smooth_coeff = 1.0f - expf(-1.0f / (0.020f * (float)m_sample_rate));
	reset();
	recalc_targets();
	m_cur_wet = m_target_wet;
	m_cur_damp = m_target_damp;
	m_cur_ap_gain = m_target_ap_gain;
	for (int i = 0; i < k_num_combs; i++) m_cur_feedback[i] = m_target_feedback[i];
}

void oh2_reverb_dsp::reset()
{
	memset(m_predelay_l, 0, sizeof(m_predelay_l));
	memset(m_predelay_r, 0, sizeof(m_predelay_r));
	m_predelay_pos = 0;
	for (int i = 0; i < k_num_combs; i++)
	{
		memset(m_comb_l[i].buf, 0, sizeof(m_comb_l[i].buf));
		memset(m_comb_r[i].buf, 0, sizeof(m_comb_r[i].buf));
		m_comb_l[i].pos = 0;
		m_comb_r[i].pos = 0;
		m_comb_l[i].lp_state = 0.0f;
		m_comb_r[i].lp_state = 0.0f;
	}
	for (int i = 0; i < k_num_allpass; i++)
	{
		memset(m_ap_l[i].buf, 0, sizeof(m_ap_l[i].buf));
		memset(m_ap_r[i].buf, 0, sizeof(m_ap_r[i].buf));
		m_ap_l[i].pos = 0;
		m_ap_r[i].pos = 0;
	}
}

void oh2_reverb_dsp::set_enabled(bool enabled)
{
	m_enabled = enabled;
	recalc_targets();
}

void oh2_reverb_dsp::set_params(oh2_reverb_params const &params)
{
	m_params = params;
	m_enabled = params.enabled;
	recalc_targets();
}

void oh2_reverb_dsp::recalc_targets()
{
	if (!m_enabled)
	{
		m_target_wet = 0.0f;
		return;
	}

	float room_lin = rv_db_to_linear(m_params.room_intensity_db);
	float late_lin = rv_db_to_linear(m_params.reverb_intensity_db);
	if (late_lin <= 0.0f && rv_is_finite(m_params.reverb_intensity_db) && m_params.reverb_intensity_db > -90.0f)
		late_lin = 1.0f;
	/* Combine room master wet and late reverb gain (clamped to <= 1.0). */
	float wet = rv_clamp(room_lin * (0.65f + 0.35f * late_lin), 0.0f, 1.0f);
	if (wet < 3.2e-5f) /* <= -90 dB */
	{
		wet = 0.0f;
	}
	m_target_wet = wet;

	float decay = rv_clamp(m_params.decay_time_sec, 0.1f, 20.0f);
	for (int i = 0; i < k_num_combs; i++)
	{
		float delay_sec = (float)m_comb_l[i].len / (float)m_sample_rate;
		float fb = powf(10.0f, (-3.0f * delay_sec) / decay);
		m_target_feedback[i] = rv_clamp(fb, 0.0f, 0.955f); /* strictly < 0.96 */
	}

	float hf_ratio = rv_clamp(m_params.decay_hf_ratio, 0.1f, 2.0f);
	float room_hf_atten = 1.0f - rv_db_to_linear(m_params.room_intensity_hf_db);
	float damp = (1.0f - rv_clamp(hf_ratio * 0.65f, 0.0f, 1.0f)) * 0.65f + room_hf_atten * 0.35f;
	m_target_damp = rv_clamp(damp, 0.0f, 0.95f);

	float diff = rv_clamp(m_params.diffusion, 0.0f, 1.0f);
	m_target_ap_gain = rv_clamp(0.35f + 0.35f * diff, 0.25f, 0.70f);

	float pre_sec = rv_clamp(m_params.reflections_delay_sec, 0.0f, 0.15f) +
	                rv_clamp(m_params.reverb_delay_sec, 0.0f, 0.10f) * 0.5f;
	pre_sec = rv_clamp(pre_sec, 0.0f, 0.15f);
	uint32_t pre_len = (uint32_t)(pre_sec * (float)m_sample_rate);
	if (pre_len >= k_max_predelay_samples) pre_len = k_max_predelay_samples - 1u;
	m_predelay_len = pre_len;
}

bool oh2_reverb_dsp::process_block(
	float const *in_l,
	float const *in_r,
	float *out_l,
	float *out_r,
	uint32_t frames)
{
	if (!out_l || !out_r || frames == 0) return false;

	/* Fast bypass when disabled or wet level is at or below -90 dB */
	if ((!m_enabled || m_target_wet <= 0.0f) && m_cur_wet < 1e-5f)
	{
		m_cur_wet = 0.0f;
		memset(out_l, 0, frames * sizeof(float));
		memset(out_r, 0, frames * sizeof(float));
		return false;
	}

	float const sc = m_smooth_coeff;
	for (uint32_t n = 0; n < frames; n++)
	{
		m_cur_wet += (m_target_wet - m_cur_wet) * sc;
		m_cur_damp += (m_target_damp - m_cur_damp) * sc;
		m_cur_ap_gain += (m_target_ap_gain - m_cur_ap_gain) * sc;
		for (int c = 0; c < k_num_combs; c++)
		{
			m_cur_feedback[c] += (m_target_feedback[c] - m_cur_feedback[c]) * sc;
		}

		float xl = in_l ? rv_flush_denormal(in_l[n]) : 0.0f;
		float xr = in_r ? rv_flush_denormal(in_r[n]) : 0.0f;
		/* Sanitize extreme inputs to keep feedback loops bounded. */
		xl = rv_clamp(xl, -4.0f, 4.0f);
		xr = rv_clamp(xr, -4.0f, 4.0f);

		/* Pre-delay ring buffer */
		m_predelay_l[m_predelay_pos] = xl;
		m_predelay_r[m_predelay_pos] = xr;
		uint32_t read_pos = (m_predelay_pos + k_max_predelay_samples - m_predelay_len) % k_max_predelay_samples;
		float pdl = m_predelay_l[read_pos];
		float pdr = m_predelay_r[read_pos];
		m_predelay_pos++;
		if (m_predelay_pos >= k_max_predelay_samples) m_predelay_pos = 0;

		/* Slight stereo crossfeed into comb bank */
		float mono = (pdl + pdr) * 0.5f;
		float feed_l = (pdl * 0.7f + mono * 0.3f) * 0.25f;
		float feed_r = (pdr * 0.7f + mono * 0.3f) * 0.25f;

		float damp = m_cur_damp;
		float damp_inv = 1.0f - damp;
		float sum_l = 0.0f;
		float sum_r = 0.0f;

		for (int c = 0; c < k_num_combs; c++)
		{
			float fb = m_cur_feedback[c];

			comb_filter &cl = m_comb_l[c];
			float yl = cl.buf[cl.pos];
			cl.lp_state = rv_flush_denormal(yl * damp_inv + cl.lp_state * damp);
			cl.buf[cl.pos] = rv_flush_denormal(feed_l + cl.lp_state * fb);
			cl.pos++;
			if (cl.pos >= cl.len) cl.pos = 0;
			sum_l += yl;

			comb_filter &cr = m_comb_r[c];
			float yr = cr.buf[cr.pos];
			cr.lp_state = rv_flush_denormal(yr * damp_inv + cr.lp_state * damp);
			cr.buf[cr.pos] = rv_flush_denormal(feed_r + cr.lp_state * fb);
			cr.pos++;
			if (cr.pos >= cr.len) cr.pos = 0;
			sum_r += yr;
		}

		float apg = m_cur_ap_gain;
		for (int a = 0; a < k_num_allpass; a++)
		{
			allpass_filter &al = m_ap_l[a];
			float b_l = al.buf[al.pos];
			float v_l = rv_flush_denormal(sum_l + b_l * apg);
			al.buf[al.pos] = v_l;
			sum_l = b_l - v_l * apg;
			al.pos++;
			if (al.pos >= al.len) al.pos = 0;

			allpass_filter &ar = m_ap_r[a];
			float b_r = ar.buf[ar.pos];
			float v_r = rv_flush_denormal(sum_r + b_r * apg);
			ar.buf[ar.pos] = v_r;
			sum_r = b_r - v_r * apg;
			ar.pos++;
			if (ar.pos >= ar.len) ar.pos = 0;
		}

		out_l[n] = rv_clamp(rv_flush_denormal(sum_l * m_cur_wet), -4.0f, 4.0f);
		out_r[n] = rv_clamp(rv_flush_denormal(sum_r * m_cur_wet), -4.0f, 4.0f);
	}
	return true;
}
