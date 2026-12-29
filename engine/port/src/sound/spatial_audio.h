#ifndef __OPENH2_SPATIAL_AUDIO_H__
#define __OPENH2_SPATIAL_AUDIO_H__
#pragma once

#include <stdint.h>

/* Clean-room 3D MCPX-inspired stereo spatializer, obstruction/occlusion DSP,
 * and pitch/Doppler helpers for OpenH2 (44.1 kHz listener-local coordinates:
 * +X forward, +Y left, +Z up).
 *
 * All per-source DSP state lives in fixed-size structs with ZERO heap
 * allocations so it is completely safe inside the real-time mixer loop.
 */

enum
{
	k_oh2_spatial_max_itd_samples = 36, /* >= 0.65 ms @ 44.1 kHz (~28.67 samples) + margin */
	k_oh2_spatial_delay_buf_size = 64,  /* power-of-two circular buffer */
	k_oh2_spatial_delay_mask = k_oh2_spatial_delay_buf_size - 1
};

struct oh2_spatial_voice_params
{
	float pos_x;        /* +X forward (world units, listener-local) */
	float pos_y;        /* +Y left */
	float pos_z;        /* +Z up */
	float obstruction;  /* [0..1] direct-path LPF + attenuation; reverb wet untouched */
	float occlusion;    /* [0..1] both direct-path AND reverb wet LPF + attenuation */
	float sample_rate_hz;
};

struct oh2_spatial_computed
{
	float gain_l;         /* azimuth + near-field + rear/elevation + obstruction + occlusion */
	float gain_r;
	float wet_gain_scale; /* occlusion-only scale for reverb wet send (obstruction leaves wet intact) */
	float itd_delay_l;    /* fractional samples delay on left ear */
	float itd_delay_r;    /* fractional samples delay on right ear */
	float dry_lpf_coeff;  /* 1-pole low-pass alpha (1.0 = bypass, smaller = darker) */
	float elev_shelf_gain;/* high-frequency shelf boost/cut for overhead/below pinna cues */
};

struct oh2_spatial_source_state
{
	float delay_l[k_oh2_spatial_delay_buf_size];
	float delay_r[k_oh2_spatial_delay_buf_size];
	uint32_t write_idx;
	float dry_lp_l;
	float dry_lp_r;
	float elev_lp_l;
	float elev_lp_r;
};

void oh2_spatial_state_reset(oh2_spatial_source_state *state);

void oh2_spatial_compute(
	oh2_spatial_voice_params const *params,
	oh2_spatial_computed *out);

void oh2_spatial_process_sample(
	oh2_spatial_source_state *state,
	oh2_spatial_computed const *cfg,
	float in_l,
	float in_r,
	float *out_l,
	float *out_r);

/* MCPX pitch helpers (versions/02.09.27.09809/source/sound/sound_dsound.h:56-59).
 * 4096 MCPX pitch units per octave; rate bases for 22050, 32000, 44100 Hz.
 */
long oh2_mcpx_pitch_base_for_rate(uint32_t sample_rate_hz);
float oh2_mcpx_cents_to_pitch_units(uint32_t sample_rate_hz, float cents);
bool oh2_mcpx_pitch_needs_update(bool force, float old_pitch_units, float new_pitch_units);
float oh2_clamp_pitch_cents_xbox(float cents);

/* Computes catch-up source frame position after an async WMA/Opus decode stall.
 * Returns false if elapsed wait + start_frame already passed frame_count.
 */
bool oh2_audio_compute_async_sync_frame_pos(
	double wait_mixer_frames,
	uint32_t mixer_hz,
	uint32_t src_hz,
	uint32_t start_frame,
	uint32_t frame_count,
	double *out_frame_pos);

#endif // __OPENH2_SPATIAL_AUDIO_H__
