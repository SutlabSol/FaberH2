#ifndef __OPENH2_REVERB_DSP_H__
#define __OPENH2_REVERB_DSP_H__
#pragma once

#include <stdint.h>

/* Clean-room stereo Schroeder/Freeverb environmental reverb DSP.
 * Designed for Halo 2 Xbox sound_environment tag parameters (in decibels,
 * seconds, and normalized diffusion/density). Zero heap allocation during
 * audio mixing; strict stability clamps, denormal flush, NaN rejection,
 * ~20 ms parameter smoothing, and fast bypass when wet <= -90 dB.
 */

struct oh2_reverb_params
{
	bool enabled;
	float room_intensity_db;        /* master room wet level in dB */
	float room_intensity_hf_db;     /* high-frequency attenuation in dB */
	float decay_time_sec;           /* RT60 decay time [0.1, 20.0] s */
	float decay_hf_ratio;           /* HF decay ratio [0.1, 2.0] */
	float reflections_intensity_db; /* early reflections level in dB */
	float reflections_delay_sec;    /* pre-delay in seconds [0.0, 0.15] */
	float reverb_intensity_db;      /* late reverb level in dB */
	float reverb_delay_sec;         /* late reverb extra delay [0.0, 0.1] */
	float diffusion;                /* all-pass diffusion [0.0, 1.0] */
	float density;                  /* modal density [0.0, 1.0] */
};

class oh2_reverb_dsp
{
public:
	enum
	{
		k_num_combs = 4,
		k_num_allpass = 2,
		k_max_predelay_samples = 7200, /* 150 ms at 48 kHz */
		k_max_comb_samples = 2400,
		k_max_allpass_samples = 768
	};

	oh2_reverb_dsp();

	void init(uint32_t sample_rate);
	void reset();
	void set_enabled(bool enabled);
	void set_params(oh2_reverb_params const &params);

	/* Returns true if wet processing ran, false if fast-bypassed (output zeroed). */
	bool process_block(
		float const *in_l,
		float const *in_r,
		float *out_l,
		float *out_r,
		uint32_t frames);

	float get_target_wet_gain() const { return m_target_wet; }
	bool is_enabled() const { return m_enabled; }

private:
	struct comb_filter
	{
		float buf[k_max_comb_samples];
		uint32_t len;
		uint32_t pos;
		float lp_state;
	};

	struct allpass_filter
	{
		float buf[k_max_allpass_samples];
		uint32_t len;
		uint32_t pos;
	};

	void recalc_targets();

	uint32_t m_sample_rate;
	bool m_enabled;
	oh2_reverb_params m_params;

	float m_predelay_l[k_max_predelay_samples];
	float m_predelay_r[k_max_predelay_samples];
	uint32_t m_predelay_pos;
	uint32_t m_predelay_len;

	comb_filter m_comb_l[k_num_combs];
	comb_filter m_comb_r[k_num_combs];
	allpass_filter m_ap_l[k_num_allpass];
	allpass_filter m_ap_r[k_num_allpass];

	float m_target_wet;
	float m_cur_wet;
	float m_target_feedback[k_num_combs];
	float m_cur_feedback[k_num_combs];
	float m_target_damp;
	float m_cur_damp;
	float m_target_ap_gain;
	float m_cur_ap_gain;
	float m_smooth_coeff;
};

#endif // __OPENH2_REVERB_DSP_H__
