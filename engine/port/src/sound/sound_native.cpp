#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>
#include <shlwapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <mferror.h>

#include "cseries/cseries.h"
#include "cseries/cseries_windows.h"
#include "cache/cache_files.h"
#include "cache/sound_cache.h"
#include "port/cache_safety_helpers.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "sound/game_sound_definitions.h"
#include "sound/platform_sound.h"
#include "sound/sound_cache_file_definitions.h"
#include "sound/sound_definitions.h"
#include "sound/sound_dsound_xbox.h"
#include "sound/sound_environment_definitions.h"
#include "sound/sound_math.h"
#include "sound/sound_xbox_shell.h"
#include "reverb_dsp.h"
#include "spatial_audio.h"
#include "../bink/bink1_decoder.h"
#include "tag_files/tag_groups.h"
#include "tag_files/tag_group_tags.h"

#include <xtl.h>
#include <malloc.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <exception>
#include <vector>

/* Native Win32 audio backend replacing the 8 Xbox DirectSound files.
 * Mixes Xbox IMA-ADPCM (mono 36B / stereo 72B, 64 frames/block), PCM16 LE/BE,
 * and ASF/WMA (via Windows Media Foundation) into 44.1 kHz 16-bit stereo PCM
 * via WinMM waveOut (or advances silently in --headless).
 */

bool g_platform_sound_debug_sound_environment = false;

enum
{
	k_mixer_sample_rate = 44100,
	k_mixer_buffer_frames = 1024,
	k_mixer_buffer_count = 4,
	k_max_sources = 128,
	k_max_voices = 64,
	k_wma_cache_size = 32,
	k_opus_cache_size = 256,
	k_wma_job_queue_max = 32,
	k_opus_sync_max_bytes = 65536 /* port: decode <=64 KB weapon/SFX Opus chunks synchronously (main_ch) so reloads play immediately */
};

static const CLSID k_clsid_ms_opus_decoder = {
	0x63e17c10, 0x2d43, 0x4c42, { 0x8f, 0xe3, 0x8d, 0x8b, 0x63, 0xe4, 0x6a, 0x6a }
};
static const CLSID k_clsid_wma_decoder_mft = {
	0x2eeb4adf, 0x4578, 0x4d10, { 0xbc, 0xa7, 0xbb, 0x95, 0x5f, 0x56, 0x32, 0x0a }
};
#ifndef WAVE_FORMAT_OPUS
static const GUID k_mf_audio_format_opus = {
	0x0000704F, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }
};
#define OH2_MF_OPUS_SUBTYPE k_mf_audio_format_opus
#else
#define OH2_MF_OPUS_SUBTYPE MFAudioFormat_Opus
#endif

static uint8_t const k_asf_header_guid[16] = {
	0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11,
	0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C
};
static uint8_t const k_mediatype_audio_guid[16] = {
	0x61, 0x75, 0x64, 0x73, 0x00, 0x00, 0x10, 0x00,
	0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

static int const k_ima_index_table[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8
};

static int const k_ima_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
	19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
	876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
	5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static inline int16_t clamp_s16(int v)
{
	if (v > 32767) return 32767;
	if (v < -32768) return -32768;
	return (int16_t)v;
}

static inline float clamp_f(float v, float lo, float hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static inline float db_to_lin(float db)
{
	return (db <= -64.0f) ? 0.0f : clamp_f(powf(10.0f, db / 20.0f), 0.0f, 1.0f);
}

static inline float soft_clip_sample(float x)
{
	const float thresh = 0.85f;
	float ax = fabsf(x);
	if (ax <= thresh) return x;
	float excess = ax - thresh;
	float comp = thresh + (1.0f - thresh) * tanhf(excess / (1.0f - thresh));
	return (x < 0.0f) ? -comp : comp;
}

static uint64_t compute_wma_cache_hash(uint8_t const *bytes, uint32_t byte_size)
{
	uint64_t h = 14695981039346656037ULL;
	uint32_t head = std::min<uint32_t>(byte_size, 256u);
	for (uint32_t i = 0; i < head; i++)
	{
		h ^= bytes[i];
		h *= 1099511628211ULL;
	}
	uint32_t tail_start = (byte_size > 64u) ? (byte_size - 64u) : 0u;
	if (tail_start < head) tail_start = head;
	for (uint32_t i = tail_start; i < byte_size; i++)
	{
		h ^= bytes[i];
		h *= 1099511628211ULL;
	}
	h ^= (uint64_t)byte_size;
	h *= 1099511628211ULL;
	return h;
}

static inline int16_t ima_decode_nibble(int nibble, int &predictor, int &step_idx)
{
	int step = k_ima_step_table[step_idx];
	int diff = step >> 3;
	if (nibble & 1) diff += step >> 2;
	if (nibble & 2) diff += step >> 1;
	if (nibble & 4) diff += step;
	if (nibble & 8) predictor -= diff;
	else predictor += diff;
	if (predictor > 32767) predictor = 32767;
	else if (predictor < -32768) predictor = -32768;
	step_idx += k_ima_index_table[nibble & 15];
	if (step_idx < 0) step_idx = 0;
	else if (step_idx > 88) step_idx = 88;
	return (int16_t)predictor;
}

static uint32_t sample_rate_enum_to_hz(long sr)
{
	switch (sr)
	{
	case _sound_sample_rate_22k: return 22050;
	case _sound_sample_rate_32k: return 32000;
	case _sound_sample_rate_44k: return 44100;
	default: return 44100;
	}
}

struct s_native_sound_chunk_slot
{
	s_sound_permutation_chunk const *chunk;
	std::vector<int16_t> pcm; /* interleaved mono (channels==1) or stereo (channels==2) */
	uint32_t frame_count;
	uint32_t channels;
	uint32_t sample_rate_hz;
	double frame_pos;
	uint64_t pending_wma_hash;
	uint32_t pending_wma_size;
	double pending_wait_mixer_frames;
	long pending_start_offset_bytes;

	void clear_unlocked(void)
	{
		chunk = NULL;
		pcm.clear();
		frame_count = 0;
		channels = 1;
		sample_rate_hz = k_mixer_sample_rate;
		frame_pos = 0.0;
		pending_wma_hash = 0;
		pending_wma_size = 0;
		pending_wait_mixer_frames = 0.0;
		pending_start_offset_bytes = 0;
	}
};

struct s_native_sound_source
{
	bool allocated;
	bool paused;
	short state;
	s_native_sound_chunk_slot playing;
	s_native_sound_chunk_slot queued;
	s_platform_sound_source_properties props;
	long start_offset_bytes;
	uint32_t source_rate_hz;
	oh2_spatial_source_state spatial;
};

struct s_native_sound_voice
{
	bool valid;
	real_point3d position;
	real occlusion;
	real obstruction;
	real_decibel reverb_gain_db;
};

struct s_wma_cache_entry
{
	bool valid;
	uint64_t hash;
	uint32_t byte_size;
	uint32_t sample_rate_hz;
	uint32_t channels;
	uint64_t last_used_seq;
	std::vector<int16_t> pcm;
};

struct s_wma_decode_job
{
	uint64_t hash;
	uint32_t byte_size;
	bool is_opus;
	uint8_t opus_channels;
	std::vector<uint8_t> bytes;
};

struct s_mf_opus_channel_decoder
{
	IMFTransform *mft;
	bool init_attempted;
	bool ready;
	bool out_is_float;
	uint32_t out_channels;
	bool provides_samples;
	uint32_t out_min_size;
	bool logged_ok;
	bool logged_fail;
};

struct s_mf_opus_state
{
	CRITICAL_SECTION lock;
	bool lock_init;
	s_mf_opus_channel_decoder main_ch[2];   /* main-thread COM apartment (<= 64 KB sync) */
	s_mf_opus_channel_decoder worker_ch[2]; /* worker-thread MTA apartment (> 64 KB async) */
};

struct s_native_audio_state
{
	bool initialized;
	bool lock_init;
	bool global_paused;
	bool waveout_active;
	bool mf_started;
	bool codec_available;
	CRITICAL_SECTION lock;

	HWAVEOUT wave_out;
	HANDLE wave_event;
	HANDLE mix_thread;
	volatile LONG thread_stop;
	volatile LONG focus_recheck_requested;
	DWORD last_wave_progress_ms;
	WAVEHDR headers[k_mixer_buffer_count];
	int16_t buffers[k_mixer_buffer_count][k_mixer_buffer_frames * 2];

	long source_first_indices[k_number_of_sound_channel_source_types];
	long source_last_indices[k_number_of_sound_channel_source_types];
	long voice_count;

	s_native_sound_source sources[k_max_sources];
	s_native_sound_voice voices[k_max_voices];
	s_native_sound_voice staged_voices[k_max_voices];
	bool voice_dirty[k_max_voices];
	bool in_scene;
	platform_sound_listener_properties listener;
	real global_doppler_factor;
	long global_mixbin_headroom[16];
	oh2_reverb_dsp reverb;
	bool reverb_supermix_enabled;
	oh2_bink_pcm_ring bink_pcm;
	float bink_vol_l;
	float bink_vol_r;

	s_wma_cache_entry wma_cache[k_wma_cache_size];
	s_wma_cache_entry opus_cache[k_opus_cache_size];
	uint64_t wma_lru_seq;
	uint64_t opus_lru_seq;
	s_mf_opus_state opus_dec;
	HANDLE wma_thread;
	HANDLE wma_event;
	volatile LONG wma_thread_stop;
	std::vector<s_wma_decode_job> wma_jobs;
	uint64_t wma_active_hash;
	uint32_t wma_active_size;

	unsigned long last_advance_ms;

	/* Telemetry */
	uint64_t chunks_queued;
	uint64_t adpcm_blocks_decoded;
	uint64_t pcm_chunks_decoded;
	uint64_t opus_chunks_decoded;
	uint64_t opus_decode_failures;
	uint64_t wma_chunks_decoded;
	uint64_t wma_decode_failures;
	uint64_t frames_mixed;
	uint64_t props_inited;
	uint64_t reverb_updates;
	uint64_t reverb_blocks_active;
	uint32_t active_peak;
	float peak_gain;
};

static s_native_audio_state g_audio = {};

static void ensure_audio_lock(void)
{
	if (!g_audio.lock_init)
	{
		InitializeCriticalSection(&g_audio.lock);
		g_audio.lock_init = true;
	}
	if (!g_audio.opus_dec.lock_init)
	{
		InitializeCriticalSection(&g_audio.opus_dec.lock);
		g_audio.opus_dec.lock_init = true;
	}
}

static void refresh_source_state_locked(s_native_sound_source &src)
{
	if (src.playing.chunk != NULL && src.queued.chunk != NULL)
		src.state = _sound_source_full;
	else if (src.playing.chunk != NULL)
		src.state = _sound_source_playing;
	else
		src.state = _sound_source_idle;
}

static void unlock_and_clear_slot_locked(s_native_sound_chunk_slot &slot)
{
	/* Hardware buffer is locked/unlocked synchronously on the main thread during
	 * platform_sound_source_queue_sound() right around decode_chunk_into_slot().
	 */
	slot.clear_unlocked();
}

static void stop_source_locked(long source_index)
{
	if (source_index < 0 || source_index >= k_max_sources) return;
	s_native_sound_source &src = g_audio.sources[source_index];
	unlock_and_clear_slot_locked(src.playing);
	unlock_and_clear_slot_locked(src.queued);
	src.paused = false;
	src.start_offset_bytes = 0;
	oh2_spatial_state_reset(&src.spatial);
	refresh_source_state_locked(src);
}

static bool ensure_mf_initialized(void)
{
	if (g_audio.mf_started) return true;
	HRESULT com_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (FAILED(com_hr) && com_hr != RPC_E_CHANGED_MODE)
	{
		port_log("audio: CoInitializeEx failed (hr=0x%08lx)", (unsigned long)com_hr);
	}
	HRESULT mf_hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
	if (SUCCEEDED(mf_hr))
	{
		g_audio.mf_started = true;
		return true;
	}
	port_log("audio: MFStartup failed (hr=0x%08lx)", (unsigned long)mf_hr);
	return false;
}

static bool lookup_pcm_cache_locked(
	s_wma_cache_entry *cache,
	int cache_size,
	uint64_t &lru_seq,
	uint64_t hash,
	uint32_t byte_size,
	s_native_sound_chunk_slot &out_slot)
{
	for (int i = 0; i < cache_size; i++)
	{
		s_wma_cache_entry &e = cache[i];
		if (e.valid && e.hash == hash && e.byte_size == byte_size && !e.pcm.empty())
		{
			e.last_used_seq = ++lru_seq;
			out_slot.channels = e.channels;
			out_slot.sample_rate_hz = e.sample_rate_hz;
			out_slot.pcm = e.pcm;
			out_slot.frame_count = (uint32_t)(out_slot.pcm.size() / (e.channels ? e.channels : 1u));
			out_slot.pending_wma_hash = 0;
			out_slot.pending_wma_size = 0;
			return true;
		}
	}
	return false;
}

static bool lookup_wma_cache_locked(uint64_t hash, uint32_t byte_size, s_native_sound_chunk_slot &out_slot)
{
	if (lookup_pcm_cache_locked(g_audio.wma_cache, k_wma_cache_size, g_audio.wma_lru_seq, hash, byte_size, out_slot))
		return true;
	return lookup_pcm_cache_locked(g_audio.opus_cache, k_opus_cache_size, g_audio.opus_lru_seq, hash, byte_size, out_slot);
}

static void insert_pcm_cache_lru_locked(
	s_wma_cache_entry *cache,
	int cache_size,
	uint64_t &lru_seq,
	uint64_t hash,
	uint32_t byte_size,
	uint32_t sample_rate,
	uint32_t channels,
	std::vector<int16_t> &&pcm)
{
	int victim = -1;
	uint64_t oldest_seq = UINT64_MAX;
	for (int i = 0; i < cache_size; i++)
	{
		s_wma_cache_entry const &e = cache[i];
		if (e.valid && e.hash == hash && e.byte_size == byte_size)
		{
			victim = i;
			break;
		}
		if (!e.valid)
		{
			victim = i;
			break;
		}
		if (e.last_used_seq < oldest_seq)
		{
			oldest_seq = e.last_used_seq;
			victim = i;
		}
	}
	if (victim < 0) victim = 0;
	s_wma_cache_entry &ce = cache[victim];
	ce.valid = true;
	ce.hash = hash;
	ce.byte_size = byte_size;
	ce.sample_rate_hz = sample_rate;
	ce.channels = channels;
	ce.last_used_seq = ++lru_seq;
	ce.pcm = std::move(pcm);
}

static void insert_wma_cache_lru_locked(uint64_t hash, uint32_t byte_size, uint32_t sample_rate, uint32_t channels, std::vector<int16_t> &&pcm)
{
	insert_pcm_cache_lru_locked(g_audio.wma_cache, k_wma_cache_size, g_audio.wma_lru_seq, hash, byte_size, sample_rate, channels, std::move(pcm));
}

static bool mf_opus_negotiate_output(s_mf_opus_channel_decoder &d, uint32_t target_channels)
{
	if (!d.mft) return false;
	IMFMediaType *chosen = NULL;
	bool chosen_float = false;
	UINT32 chosen_ch = target_channels;

	for (DWORD pass = 0; pass < 2 && !chosen; pass++)
	{
		GUID want_sub = (pass == 0) ? MFAudioFormat_PCM : MFAudioFormat_Float;
		for (DWORD idx = 0; idx < 16; idx++)
		{
			IMFMediaType *cand = NULL;
			HRESULT hr = d.mft->GetOutputAvailableType(0, idx, &cand);
			if (hr == MF_E_NO_MORE_TYPES || FAILED(hr) || !cand)
			{
				if (cand) cand->Release();
				break;
			}
			GUID sub = {};
			UINT32 ch = 0, bps = 0;
			cand->GetGUID(MF_MT_SUBTYPE, &sub);
			cand->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
			cand->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bps);
			if (sub == want_sub && (ch == target_channels || ch == 2 || ch == 1) &&
				((pass == 0 && (bps == 16 || bps == 0)) || (pass == 1 && (bps == 32 || bps == 0))))
			{
				if (SUCCEEDED(d.mft->SetOutputType(0, cand, 0)))
				{
					chosen = cand;
					chosen_float = (pass == 1);
					chosen_ch = ch ? ch : target_channels;
					break;
				}
			}
			cand->Release();
		}
	}
	if (!chosen)
	{
		/* Explicit fallback request */
		for (int pass = 0; pass < 2 && !chosen; pass++)
		{
			IMFMediaType *req = NULL;
			if (SUCCEEDED(MFCreateMediaType(&req)) && req)
			{
				req->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
				req->SetGUID(MF_MT_SUBTYPE, (pass == 0) ? MFAudioFormat_PCM : MFAudioFormat_Float);
				req->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, target_channels);
				req->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
				req->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, (pass == 0) ? 16 : 32);
				if (SUCCEEDED(d.mft->SetOutputType(0, req, 0)))
				{
					chosen = req;
					chosen_float = (pass == 1);
					chosen_ch = target_channels;
				}
				else
				{
					req->Release();
				}
			}
		}
	}
	if (!chosen) return false;
	chosen->Release();

	d.out_is_float = chosen_float;
	d.out_channels = chosen_ch;
	MFT_OUTPUT_STREAM_INFO osi = {};
	if (SUCCEEDED(d.mft->GetOutputStreamInfo(0, &osi)))
	{
		d.provides_samples = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
		d.out_min_size = osi.cbSize ? osi.cbSize : 65536u;
	}
	else
	{
		d.provides_samples = false;
		d.out_min_size = 65536u;
	}
	return true;
}

static bool mf_opus_ensure_init_locked(uint32_t channels, bool from_worker)
{
	uint32_t slot_idx = (channels >= 2u) ? 1u : 0u;
	uint32_t eff_ch = slot_idx ? 2u : 1u;
	s_mf_opus_channel_decoder &d = from_worker ? g_audio.opus_dec.worker_ch[slot_idx] : g_audio.opus_dec.main_ch[slot_idx];
	if (d.ready && d.mft) return true;
	if (d.init_attempted && !d.ready) return false;
	d.init_attempted = true;

	IMFTransform *mft = NULL;
	HRESULT hr = CoCreateInstance(k_clsid_ms_opus_decoder, NULL, CLSCTX_INPROC_SERVER, IID_IMFTransform, (void **)&mft);
	if (FAILED(hr) || !mft)
	{
		if (!d.logged_fail)
		{
			port_log("audio: MSOpusDecoder CoCreateInstance failed (ch=%u, hr=0x%08lx)", eff_ch, (unsigned long)hr);
			d.logged_fail = true;
		}
		return false;
	}
	d.mft = mft;

	/* Try setting input media type with RFC 7845 OpusHead user data first, then without. */
	uint8_t opus_head[19] = {
		'O', 'p', 'u', 's', 'H', 'e', 'a', 'd',
		1,                      /* version */
		(uint8_t)eff_ch,        /* channel count */
		0, 0,                   /* pre-skip */
		0x80, 0xBB, 0x00, 0x00, /* 48000 Hz LE */
		0, 0,                   /* output gain */
		0                       /* channel mapping family 0 */
	};
	bool in_ok = false;
	for (int attempt = 0; attempt < 2 && !in_ok; attempt++)
	{
		IMFMediaType *in_type = NULL;
		if (SUCCEEDED(MFCreateMediaType(&in_type)) && in_type)
		{
			in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
			in_type->SetGUID(MF_MT_SUBTYPE, OH2_MF_OPUS_SUBTYPE);
			in_type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
			in_type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, eff_ch);
			in_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
			if (attempt == 0)
			{
				in_type->SetBlob(MF_MT_USER_DATA, opus_head, sizeof(opus_head));
			}
			hr = mft->SetInputType(0, in_type, 0);
			in_type->Release();
			if (SUCCEEDED(hr)) in_ok = true;
		}
	}
	if (!in_ok)
	{
		if (!d.logged_fail)
		{
			port_log("audio: MSOpusDecoder SetInputType failed (ch=%u, hr=0x%08lx)", eff_ch, (unsigned long)hr);
			d.logged_fail = true;
		}
		mft->Release();
		d.mft = NULL;
		return false;
	}

	if (!mf_opus_negotiate_output(d, eff_ch))
	{
		if (!d.logged_fail)
		{
			port_log("audio: MSOpusDecoder output type negotiation failed (ch=%u)", eff_ch);
			d.logged_fail = true;
		}
		mft->Release();
		d.mft = NULL;
		return false;
	}

	mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
	mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	d.ready = true;
	if (!d.logged_ok)
	{
		port_log("audio: MSOpusDecoder MFT ready (ch=%u, out=%s %uch, provides_samples=%d)",
			eff_ch, d.out_is_float ? "float32" : "pcm16", d.out_channels, (int)d.provides_samples);
		d.logged_ok = true;
	}
	return true;
}

static void mf_opus_drain_locked(s_mf_opus_channel_decoder &d, uint32_t target_ch, std::vector<int16_t> &out_pcm)
{
	if (!d.mft) return;
	for (int iter = 0; iter < 128; iter++)
	{
		MFT_OUTPUT_DATA_BUFFER odb = {};
		IMFSample *caller_sample = NULL;
		if (!d.provides_samples)
		{
			IMFMediaBuffer *mb = NULL;
			DWORD alloc_sz = (d.out_min_size > 16384u) ? d.out_min_size : 16384u;
			if (FAILED(MFCreateSample(&caller_sample)) || !caller_sample) break;
			if (FAILED(MFCreateMemoryBuffer(alloc_sz, &mb)) || !mb)
			{
				caller_sample->Release();
				break;
			}
			caller_sample->AddBuffer(mb);
			mb->Release();
			odb.pSample = caller_sample;
		}
		DWORD status = 0;
		HRESULT hr = d.mft->ProcessOutput(0, 1, &odb, &status);
		if (odb.pEvents) { odb.pEvents->Release(); odb.pEvents = NULL; }

		if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
		{
			if (caller_sample) caller_sample->Release();
			else if (odb.pSample) odb.pSample->Release();
			if (!mf_opus_negotiate_output(d, target_ch)) break;
			continue;
		}
		if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(hr))
		{
			if (caller_sample) caller_sample->Release();
			else if (odb.pSample) odb.pSample->Release();
			break;
		}

		IMFSample *samp = odb.pSample;
		if (samp)
		{
			IMFMediaBuffer *buf = NULL;
			if (SUCCEEDED(samp->ConvertToContiguousBuffer(&buf)) && buf)
			{
				BYTE *ptr = NULL;
				DWORD max_l = 0, cur_l = 0;
				if (SUCCEEDED(buf->Lock(&ptr, &max_l, &cur_l)) && ptr && cur_l > 0)
				{
					uint32_t src_ch = d.out_channels ? d.out_channels : target_ch;
					if (d.out_is_float)
					{
						uint32_t total_f = cur_l / (uint32_t)sizeof(float);
						uint32_t frames = total_f / src_ch;
						float const *fp = (float const *)ptr;
						size_t prev = out_pcm.size();
						out_pcm.resize(prev + (size_t)frames * target_ch);
						for (uint32_t f = 0; f < frames; f++)
						{
							if (target_ch == 1u)
							{
								float s = (src_ch >= 2u) ? 0.5f * (fp[f * src_ch] + fp[f * src_ch + 1u]) : fp[f * src_ch];
								int v = (int)lrintf(clamp_f(s, -1.0f, 1.0f) * 32767.0f);
								out_pcm[prev + f] = clamp_s16(v);
							}
							else
							{
								float sl = fp[f * src_ch];
								float sr = (src_ch >= 2u) ? fp[f * src_ch + 1u] : sl;
								out_pcm[prev + (size_t)f * 2u + 0u] = clamp_s16((int)lrintf(clamp_f(sl, -1.0f, 1.0f) * 32767.0f));
								out_pcm[prev + (size_t)f * 2u + 1u] = clamp_s16((int)lrintf(clamp_f(sr, -1.0f, 1.0f) * 32767.0f));
							}
						}
					}
					else
					{
						uint32_t total_s = cur_l / (uint32_t)sizeof(int16_t);
						uint32_t frames = total_s / src_ch;
						int16_t const *sp = (int16_t const *)ptr;
						if (src_ch == target_ch)
						{
							size_t prev = out_pcm.size();
							out_pcm.resize(prev + (size_t)frames * target_ch);
							memcpy(out_pcm.data() + prev, sp, (size_t)frames * target_ch * sizeof(int16_t));
						}
						else
						{
							size_t prev = out_pcm.size();
							out_pcm.resize(prev + (size_t)frames * target_ch);
							for (uint32_t f = 0; f < frames; f++)
							{
								if (target_ch == 1u)
								{
									int v = (src_ch >= 2u) ? (((int)sp[f * src_ch] + (int)sp[f * src_ch + 1u]) / 2) : (int)sp[f * src_ch];
									out_pcm[prev + f] = clamp_s16(v);
								}
								else
								{
									int16_t sl = sp[f * src_ch];
									int16_t sr = (src_ch >= 2u) ? sp[f * src_ch + 1u] : sl;
									out_pcm[prev + (size_t)f * 2u + 0u] = sl;
									out_pcm[prev + (size_t)f * 2u + 1u] = sr;
								}
							}
						}
					}
					buf->Unlock();
				}
				buf->Release();
			}
			samp->Release();
		}
	}
}

struct s_opus_feed_ctx
{
	s_mf_opus_channel_decoder *d;
	uint32_t target_ch;
	std::vector<int16_t> *out_pcm;
	bool failed;
};

static void mf_opus_on_packet(uint8_t const *pkt, uint16_t pkt_len, bool, void *vctx)
{
	s_opus_feed_ctx *ctx = (s_opus_feed_ctx *)vctx;
	if (!ctx || ctx->failed || !ctx->d || !ctx->d->mft) return;

	IMFSample *samp = NULL;
	IMFMediaBuffer *buf = NULL;
	if (FAILED(MFCreateSample(&samp)) || !samp) { ctx->failed = true; return; }
	if (FAILED(MFCreateMemoryBuffer(pkt_len, &buf)) || !buf)
	{
		samp->Release();
		ctx->failed = true;
		return;
	}
	BYTE *dst = NULL;
	if (SUCCEEDED(buf->Lock(&dst, NULL, NULL)) && dst)
	{
		memcpy(dst, pkt, pkt_len);
		buf->Unlock();
		buf->SetCurrentLength(pkt_len);
	}
	samp->AddBuffer(buf);
	buf->Release();

	HRESULT hr = ctx->d->mft->ProcessInput(0, samp, 0);
	if (hr == MF_E_NOTACCEPTING)
	{
		mf_opus_drain_locked(*ctx->d, ctx->target_ch, *ctx->out_pcm);
		hr = ctx->d->mft->ProcessInput(0, samp, 0);
	}
	samp->Release();
	if (SUCCEEDED(hr))
	{
		mf_opus_drain_locked(*ctx->d, ctx->target_ch, *ctx->out_pcm);
	}
}

static bool decode_mcc_opus_bytes(
	uint8_t const *bytes,
	uint32_t byte_size,
	uint32_t channels,
	std::vector<int16_t> &out_pcm,
	uint32_t &out_sample_rate,
	bool from_worker = false)
{
	out_pcm.clear();
	out_sample_rate = 48000u;
	uint32_t eff_ch = (channels >= 2u) ? 2u : 1u;
	if (!bytes || byte_size < 3u || !g_audio.opus_dec.lock_init) return false;

	EnterCriticalSection(&g_audio.opus_dec.lock);
	bool ok = false;
	if (mf_opus_ensure_init_locked(eff_ch, from_worker))
	{
		s_mf_opus_channel_decoder *arr = from_worker ? g_audio.opus_dec.worker_ch : g_audio.opus_dec.main_ch;
		s_mf_opus_channel_decoder &d = arr[eff_ch == 2u ? 1u : 0u];
		d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
		d.mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		s_opus_feed_ctx ctx = { &d, eff_ch, &out_pcm, false };
		uint32_t pkt_cnt = 0;
		bool parsed = mcc_opus_parse_packets(bytes, byte_size, mf_opus_on_packet, &ctx, &pkt_cnt);
		if (parsed && !ctx.failed)
		{
			d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
			mf_opus_drain_locked(d, eff_ch, out_pcm);
			ok = !out_pcm.empty();
		}
	}
	LeaveCriticalSection(&g_audio.opus_dec.lock);
	return ok;
}

static void mf_opus_dispose_pair_locked(s_mf_opus_channel_decoder arr[2])
{
	for (int i = 0; i < 2; i++)
	{
		if (arr[i].mft)
		{
			arr[i].mft->Release();
			arr[i].mft = NULL;
		}
		arr[i].ready = false;
		arr[i].init_attempted = false;
	}
}

static void mf_opus_dispose_worker(void)
{
	if (!g_audio.opus_dec.lock_init) return;
	EnterCriticalSection(&g_audio.opus_dec.lock);
	mf_opus_dispose_pair_locked(g_audio.opus_dec.worker_ch);
	LeaveCriticalSection(&g_audio.opus_dec.lock);
}

static void mf_opus_dispose_all(void)
{
	if (!g_audio.opus_dec.lock_init) return;
	EnterCriticalSection(&g_audio.opus_dec.lock);
	mf_opus_dispose_pair_locked(g_audio.opus_dec.main_ch);
	mf_opus_dispose_pair_locked(g_audio.opus_dec.worker_ch);
	LeaveCriticalSection(&g_audio.opus_dec.lock);
}

static bool decode_mcc_auds_wma_bytes(
	uint8_t const *bytes,
	uint32_t byte_size,
	std::vector<int16_t> &out_pcm,
	uint32_t &out_channels,
	uint32_t &out_sample_rate)
{
	out_pcm.clear();
	out_channels = 2;
	out_sample_rate = k_mixer_sample_rate;
	if (!bytes || byte_size < 0x52u || memcmp(bytes, k_mediatype_audio_guid, 16) != 0) return false;

	uint32_t cb_format = 0;
	memcpy(&cb_format, bytes + 0x3Cu, 4);
	if (cb_format < sizeof(WAVEFORMATEX) || cb_format > 256u || 0x40u + cb_format >= byte_size)
	{
		port_log("audio: MCC auds invalid header (size=%u, cb_format=%u)", byte_size, cb_format);
		return false;
	}

	WAVEFORMATEX wfx = {};
	memcpy(&wfx, bytes + 0x40u, sizeof(WAVEFORMATEX));
	if (wfx.nChannels < 1 || wfx.nChannels > 2 || wfx.nSamplesPerSec == 0 || wfx.nBlockAlign == 0)
	{
		port_log("audio: MCC auds invalid WAVEFORMATEX (tag=0x%04x, ch=%u, sr=%u, align=%u)",
			(unsigned)wfx.wFormatTag, (unsigned)wfx.nChannels, (unsigned)wfx.nSamplesPerSec, (unsigned)wfx.nBlockAlign);
		return false;
	}

	IMFTransform *mft = NULL;
	IMFMediaType *in_type = NULL;
	IMFMediaType *out_type = NULL;
	bool out_is_float = false;
	UINT32 out_ch = wfx.nChannels;
	DWORD out_min_size = 65536u;
	bool provides_samples = false;
	bool ok = false;

	HRESULT hr = CoCreateInstance(k_clsid_wma_decoder_mft, NULL, CLSCTX_INPROC_SERVER, IID_IMFTransform, (void **)&mft);
	if (FAILED(hr) || !mft)
	{
		port_log("audio: CWMADecMediaObject CoCreateInstance failed (hr=0x%08lx)", (unsigned long)hr);
		return false;
	}

	hr = MFCreateMediaType(&in_type);
	if (SUCCEEDED(hr) && in_type)
	{
		HRESULT init_hr = MFInitMediaTypeFromWaveFormatEx(in_type, (WAVEFORMATEX const *)(bytes + 0x40u), cb_format);
		if (FAILED(init_hr))
		{
			GUID sub = {};
			memcpy(&sub, bytes + 0x10u, 16);
			in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
			in_type->SetGUID(MF_MT_SUBTYPE, sub);
			in_type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, wfx.nChannels);
			in_type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, wfx.nSamplesPerSec);
			in_type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, wfx.nAvgBytesPerSec);
			in_type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, wfx.nBlockAlign);
			in_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, wfx.wBitsPerSample ? wfx.wBitsPerSample : 16);
			if (wfx.cbSize > 0 && 0x40u + sizeof(WAVEFORMATEX) + wfx.cbSize <= 0x40u + cb_format)
			{
				in_type->SetBlob(MF_MT_USER_DATA, bytes + 0x40u + sizeof(WAVEFORMATEX), wfx.cbSize);
			}
		}
		hr = mft->SetInputType(0, in_type, 0);
	}

	auto negotiate_out = [&]() -> bool
	{
		if (out_type) { out_type->Release(); out_type = NULL; }
		for (DWORD pass = 0; pass < 2 && !out_type; pass++)
		{
			GUID want_sub = (pass == 0) ? MFAudioFormat_PCM : MFAudioFormat_Float;
			for (DWORD idx = 0; idx < 32; idx++)
			{
				IMFMediaType *cand = NULL;
				HRESULT chr = mft->GetOutputAvailableType(0, idx, &cand);
				if (chr == MF_E_NO_MORE_TYPES || FAILED(chr) || !cand)
				{
					if (cand) cand->Release();
					break;
				}
				GUID sub = {};
				UINT32 ch = 0, bps = 0;
				cand->GetGUID(MF_MT_SUBTYPE, &sub);
				cand->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
				cand->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bps);
				if (sub == want_sub && ch == wfx.nChannels &&
					((pass == 0 && (bps == 16 || bps == 0)) || (pass == 1 && (bps == 32 || bps == 0))))
				{
					if (SUCCEEDED(mft->SetOutputType(0, cand, 0)))
					{
						out_type = cand;
						out_is_float = (pass == 1);
						out_ch = ch ? ch : wfx.nChannels;
						break;
					}
				}
				cand->Release();
			}
		}
		if (!out_type) return false;
		MFT_OUTPUT_STREAM_INFO osi = {};
		if (SUCCEEDED(mft->GetOutputStreamInfo(0, &osi)))
		{
			provides_samples = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
			out_min_size = osi.cbSize > 65536u ? osi.cbSize : 65536u;
		}
		else
		{
			provides_samples = false;
			out_min_size = 65536u;
		}
		return true;
	};

	if (SUCCEEDED(hr) && !negotiate_out())
	{
		hr = MF_E_INVALIDMEDIATYPE;
	}

	auto drain_wma = [&]()
	{
		for (int iter = 0; iter < 512; iter++)
		{
			MFT_OUTPUT_DATA_BUFFER odb = {};
			IMFSample *caller_samp = NULL;
			if (!provides_samples)
			{
				IMFMediaBuffer *mb = NULL;
				if (FAILED(MFCreateSample(&caller_samp)) || !caller_samp) break;
				if (FAILED(MFCreateMemoryBuffer(out_min_size, &mb)) || !mb)
				{
					caller_samp->Release();
					break;
				}
				caller_samp->AddBuffer(mb);
				mb->Release();
				odb.pSample = caller_samp;
			}
			DWORD status = 0;
			HRESULT dhr = mft->ProcessOutput(0, 1, &odb, &status);
			if (odb.pEvents) { odb.pEvents->Release(); odb.pEvents = NULL; }
			if (dhr == MF_E_TRANSFORM_STREAM_CHANGE)
			{
				if (caller_samp) caller_samp->Release();
				else if (odb.pSample) odb.pSample->Release();
				if (!negotiate_out()) break;
				continue;
			}
			if (dhr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(dhr))
			{
				if (caller_samp) caller_samp->Release();
				else if (odb.pSample) odb.pSample->Release();
				break;
			}
			IMFSample *samp = odb.pSample;
			if (samp)
			{
				IMFMediaBuffer *buf = NULL;
				if (SUCCEEDED(samp->ConvertToContiguousBuffer(&buf)) && buf)
				{
					BYTE *ptr = NULL;
					DWORD max_l = 0, cur_l = 0;
					if (SUCCEEDED(buf->Lock(&ptr, &max_l, &cur_l)) && ptr && cur_l > 0)
					{
						if (out_is_float)
						{
							size_t cnt = cur_l / sizeof(float);
							float const *fp = (float const *)ptr;
							size_t prev = out_pcm.size();
							out_pcm.resize(prev + cnt);
							for (size_t k = 0; k < cnt; k++)
							{
								out_pcm[prev + k] = clamp_s16((int)lrintf(clamp_f(fp[k], -1.0f, 1.0f) * 32767.0f));
							}
						}
						else
						{
							size_t cnt = cur_l / sizeof(int16_t);
							size_t prev = out_pcm.size();
							out_pcm.resize(prev + cnt);
							memcpy(out_pcm.data() + prev, ptr, cnt * sizeof(int16_t));
						}
						buf->Unlock();
					}
					buf->Release();
				}
				samp->Release();
			}
		}
	};

	if (SUCCEEDED(hr))
	{
		mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
		mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		uint32_t off = 0x40u + cb_format;
		uint32_t pkt_sz = (uint32_t)wfx.nBlockAlign;
		while (off + pkt_sz <= byte_size)
		{
			IMFSample *samp = NULL;
			IMFMediaBuffer *mb = NULL;
			if (FAILED(MFCreateSample(&samp)) || !samp) break;
			if (FAILED(MFCreateMemoryBuffer(pkt_sz, &mb)) || !mb)
			{
				samp->Release();
				break;
			}
			BYTE *dst = NULL;
			if (SUCCEEDED(mb->Lock(&dst, NULL, NULL)) && dst)
			{
				memcpy(dst, bytes + off, pkt_sz);
				mb->Unlock();
				mb->SetCurrentLength(pkt_sz);
			}
			samp->AddBuffer(mb);
			mb->Release();
			HRESULT phr = mft->ProcessInput(0, samp, 0);
			if (phr == MF_E_NOTACCEPTING)
			{
				drain_wma();
				phr = mft->ProcessInput(0, samp, 0);
			}
			samp->Release();
			if (FAILED(phr))
			{
				hr = phr;
				break;
			}
			drain_wma();
			off += pkt_sz;
		}
		mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
		drain_wma();

		uint32_t fc = out_ch ? (uint32_t)(out_pcm.size() / out_ch) : 0u;
		if (fc > 0)
		{
			out_pcm.resize((size_t)fc * out_ch);
			out_channels = out_ch;
			out_sample_rate = wfx.nSamplesPerSec;
			ok = true;
		}
	}

	if (out_type) out_type->Release();
	if (in_type) in_type->Release();
	mft->Release();
	if (!ok)
	{
		port_log("audio: MCC auds WMA decode failed (size=%u, tag=0x%04x, hr=0x%08lx)",
			byte_size, (unsigned)wfx.wFormatTag, (unsigned long)hr);
	}
	return ok;
}

static bool decode_asf_wma_bytes(
	uint8_t const *bytes,
	uint32_t byte_size,
	std::vector<int16_t> &out_pcm,
	uint32_t &out_channels,
	uint32_t &out_sample_rate)
{
	if (bytes && byte_size >= 0x52u && memcmp(bytes, k_mediatype_audio_guid, 16) == 0)
	{
		return decode_mcc_auds_wma_bytes(bytes, byte_size, out_pcm, out_channels, out_sample_rate);
	}
	out_pcm.clear();
	out_channels = 2;
	out_sample_rate = k_mixer_sample_rate;
	if (!bytes || byte_size < 16) return false;

	IStream *mem_stream = SHCreateMemStream(bytes, byte_size);
	if (!mem_stream)
	{
		port_log("audio: WMA SHCreateMemStream failed (size=%u)", byte_size);
		return false;
	}

	IMFByteStream *mf_stream = NULL;
	IMFSourceReader *reader = NULL;
	IMFMediaType *req_type = NULL;
	IMFMediaType *out_type = NULL;
	bool ok = false;

	HRESULT hr = MFCreateMFByteStreamOnStream(mem_stream, &mf_stream);
	if (SUCCEEDED(hr) && mf_stream)
	{
		hr = MFCreateSourceReaderFromByteStream(mf_stream, NULL, &reader);
	}
	if (SUCCEEDED(hr) && reader)
	{
		hr = reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
		if (SUCCEEDED(hr))
			hr = reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
	}
	if (SUCCEEDED(hr) && reader)
	{
		hr = MFCreateMediaType(&req_type);
		if (SUCCEEDED(hr)) hr = req_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
		if (SUCCEEDED(hr)) hr = req_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
		if (SUCCEEDED(hr)) hr = req_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
		if (SUCCEEDED(hr))
			hr = reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, req_type);
	}
	if (SUCCEEDED(hr) && reader)
	{
		hr = reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &out_type);
	}

	UINT32 channels = 2;
	UINT32 sample_rate = k_mixer_sample_rate;
	if (SUCCEEDED(hr) && out_type)
	{
		if (FAILED(out_type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) || channels == 0)
			channels = 2;
		if (FAILED(out_type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sample_rate)) || sample_rate == 0)
			sample_rate = k_mixer_sample_rate;
		if (channels > 2) channels = 2;

		std::vector<int16_t> decoded;
		for (;;)
		{
			DWORD stream_idx = 0;
			DWORD flags = 0;
			LONGLONG timestamp = 0;
			IMFSample *sample = NULL;
			hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &stream_idx, &flags, &timestamp, &sample);
			if (FAILED(hr))
			{
				if (sample) sample->Release();
				break;
			}
			if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			{
				if (sample) sample->Release();
				hr = S_OK;
				break;
			}
			if (sample)
			{
				IMFMediaBuffer *buf = NULL;
				if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf)
				{
					BYTE *data = NULL;
					DWORD max_len = 0;
					DWORD cur_len = 0;
					if (SUCCEEDED(buf->Lock(&data, &max_len, &cur_len)) && data && cur_len >= 2)
					{
						size_t count = cur_len / sizeof(int16_t);
						size_t prev = decoded.size();
						decoded.resize(prev + count);
						memcpy(decoded.data() + prev, data, count * sizeof(int16_t));
						buf->Unlock();
					}
					buf->Release();
				}
				sample->Release();
			}
		}

		if (SUCCEEDED(hr) && !decoded.empty())
		{
			uint32_t frame_count = (uint32_t)(decoded.size() / channels);
			if (frame_count > 0)
			{
				decoded.resize((size_t)frame_count * channels);
				out_channels = channels;
				out_sample_rate = sample_rate;
				out_pcm = std::move(decoded);
				ok = true;
			}
		}
	}

	if (out_type) out_type->Release();
	if (req_type) req_type->Release();
	if (reader) reader->Release();
	if (mf_stream) mf_stream->Release();
	mem_stream->Release();
	if (!ok)
	{
		port_log("audio: WMA decode failed (size=%u, hr=0x%08lx)", byte_size, (unsigned long)hr);
	}
	return ok;
}

static DWORD WINAPI wma_decode_worker_thread(LPVOID)
{
	HRESULT com_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	bool mf_ok = false;
	if (SUCCEEDED(com_hr) || com_hr == RPC_E_CHANGED_MODE)
	{
		mf_ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
	}
	if (mf_ok)
	{
		EnterCriticalSection(&g_audio.lock);
		g_audio.codec_available = true;
		LeaveCriticalSection(&g_audio.lock);
	}

	while (InterlockedCompareExchange(&g_audio.wma_thread_stop, 0, 0) == 0)
	{
		s_wma_decode_job job = {};
		bool have_job = false;
		EnterCriticalSection(&g_audio.lock);
		if (!g_audio.wma_jobs.empty())
		{
			job = std::move(g_audio.wma_jobs.front());
			g_audio.wma_jobs.erase(g_audio.wma_jobs.begin());
			g_audio.wma_active_hash = job.hash;
			g_audio.wma_active_size = job.byte_size;
			have_job = true;
		}
		LeaveCriticalSection(&g_audio.lock);

		if (!have_job)
		{
			if (g_audio.wma_event) WaitForSingleObject(g_audio.wma_event, 50);
			else Sleep(10);
			continue;
		}

		std::vector<int16_t> pcm;
		uint32_t ch = 2, sr = k_mixer_sample_rate;
		bool ok = false;
		if (job.is_opus)
		{
			ch = (job.opus_channels >= 2u) ? 2u : 1u;
			ok = mf_ok && decode_mcc_opus_bytes(job.bytes.data(), job.byte_size, ch, pcm, sr, true);
		}
		else
		{
			ok = mf_ok && decode_asf_wma_bytes(job.bytes.data(), job.byte_size, pcm, ch, sr);
		}

		EnterCriticalSection(&g_audio.lock);
		g_audio.wma_active_hash = 0;
		g_audio.wma_active_size = 0;
		if (ok)
		{
			uint32_t fc = (uint32_t)(pcm.size() / (ch ? ch : 1u));
			if (job.is_opus)
			{
				insert_pcm_cache_lru_locked(g_audio.opus_cache, k_opus_cache_size, g_audio.opus_lru_seq, job.hash, job.byte_size, sr, ch, std::move(pcm));
				g_audio.opus_chunks_decoded++;
			}
			else
			{
				insert_wma_cache_lru_locked(job.hash, job.byte_size, sr, ch, std::move(pcm));
				g_audio.wma_chunks_decoded++;
				port_log("audio: WMA decoded (async) %u bytes -> %u frames (%u Hz, %u ch)", job.byte_size, fc, sr, ch);
			}
		}
		else
		{
			if (job.is_opus) g_audio.opus_decode_failures++;
			else g_audio.wma_decode_failures++;
		}
		LeaveCriticalSection(&g_audio.lock);
	}

	mf_opus_dispose_worker();
	if (mf_ok) MFShutdown();
	if (SUCCEEDED(com_hr)) CoUninitialize();
	return 0;
}

static bool ensure_wma_worker_started_locked(void)
{
	if (g_audio.wma_thread) return true;
	g_audio.wma_thread_stop = 0;
	if (!g_audio.wma_event)
	{
		g_audio.wma_event = CreateEventA(NULL, FALSE, FALSE, NULL);
	}
	g_audio.wma_thread = CreateThread(NULL, 0, wma_decode_worker_thread, NULL, 0, NULL);
	return g_audio.wma_thread != NULL;
}

static void stop_wma_worker(void)
{
	if (g_audio.wma_thread)
	{
		InterlockedExchange(&g_audio.wma_thread_stop, 1);
		if (g_audio.wma_event) SetEvent(g_audio.wma_event);
		WaitForSingleObject(g_audio.wma_thread, 2000);
		CloseHandle(g_audio.wma_thread);
		g_audio.wma_thread = NULL;
	}
	if (g_audio.wma_event)
	{
		CloseHandle(g_audio.wma_event);
		g_audio.wma_event = NULL;
	}
	EnterCriticalSection(&g_audio.lock);
	g_audio.wma_jobs.clear();
	g_audio.wma_active_hash = 0;
	g_audio.wma_active_size = 0;
	LeaveCriticalSection(&g_audio.lock);
}

static bool decode_asf_wma_into_slot(
	uint8_t const *bytes,
	uint32_t byte_size,
	s_native_sound_chunk_slot &out_slot)
{
	if (!bytes || byte_size < 16) return false;
	uint64_t hash = compute_wma_cache_hash(bytes, byte_size);

	EnterCriticalSection(&g_audio.lock);
	if (lookup_wma_cache_locked(hash, byte_size, out_slot))
	{
		g_audio.wma_chunks_decoded++;
		LeaveCriticalSection(&g_audio.lock);
		return true;
	}

	/* Enqueue async decode job without blocking the main simulation/render thread */
	bool already_queued = (g_audio.wma_active_hash == hash && g_audio.wma_active_size == byte_size);
	if (!already_queued)
	{
		for (auto const &j : g_audio.wma_jobs)
		{
			if (j.hash == hash && j.byte_size == byte_size) { already_queued = true; break; }
		}
	}
	if (!already_queued && g_audio.wma_jobs.size() < k_wma_job_queue_max)
	{
		ensure_wma_worker_started_locked();
		s_wma_decode_job job;
		job.hash = hash;
		job.byte_size = byte_size;
		job.is_opus = false;
		job.opus_channels = 2;
		job.bytes.assign(bytes, bytes + byte_size);
		g_audio.wma_jobs.push_back(std::move(job));
		if (g_audio.wma_event) SetEvent(g_audio.wma_event);
	}
	out_slot.pending_wma_hash = hash;
	out_slot.pending_wma_size = byte_size;
	LeaveCriticalSection(&g_audio.lock);
	return true;
}

static bool decode_mcc_opus_into_slot(
	uint8_t const *bytes,
	uint32_t byte_size,
	uint32_t channels,
	s_native_sound_chunk_slot &out_slot)
{
	if (!bytes || byte_size < 3u) return false;
	uint32_t eff_ch = (channels >= 2u) ? 2u : 1u;
	uint64_t hash = compute_wma_cache_hash(bytes, byte_size) ^ ((uint64_t)eff_ch * 0x9E3779B97F4A7C15ULL);

	EnterCriticalSection(&g_audio.lock);
	if (lookup_pcm_cache_locked(g_audio.opus_cache, k_opus_cache_size, g_audio.opus_lru_seq, hash, byte_size, out_slot))
	{
		g_audio.opus_chunks_decoded++;
		LeaveCriticalSection(&g_audio.lock);
		return true;
	}
	if (byte_size > k_opus_sync_max_bytes)
	{
		bool already_queued = (g_audio.wma_active_hash == hash && g_audio.wma_active_size == byte_size);
		if (!already_queued)
		{
			for (auto const &j : g_audio.wma_jobs)
			{
				if (j.hash == hash && j.byte_size == byte_size) { already_queued = true; break; }
			}
		}
		if (!already_queued && g_audio.wma_jobs.size() < k_wma_job_queue_max)
		{
			ensure_wma_worker_started_locked();
			s_wma_decode_job job;
			job.hash = hash;
			job.byte_size = byte_size;
			job.is_opus = true;
			job.opus_channels = (uint8_t)eff_ch;
			job.bytes.assign(bytes, bytes + byte_size);
			g_audio.wma_jobs.push_back(std::move(job));
			if (g_audio.wma_event) SetEvent(g_audio.wma_event);
		}
		out_slot.pending_wma_hash = hash;
		out_slot.pending_wma_size = byte_size;
		out_slot.channels = eff_ch;
		out_slot.sample_rate_hz = 48000u;
		LeaveCriticalSection(&g_audio.lock);
		return true;
	}
	LeaveCriticalSection(&g_audio.lock);

	if (!ensure_mf_initialized())
	{
		EnterCriticalSection(&g_audio.lock);
		g_audio.opus_decode_failures++;
		LeaveCriticalSection(&g_audio.lock);
		return false;
	}

	std::vector<int16_t> pcm;
	uint32_t sr = 48000u;
	bool ok = decode_mcc_opus_bytes(bytes, byte_size, eff_ch, pcm, sr);
	EnterCriticalSection(&g_audio.lock);
	if (ok)
	{
		uint32_t fc = (uint32_t)(pcm.size() / eff_ch);
		out_slot.channels = eff_ch;
		out_slot.sample_rate_hz = sr;
		out_slot.frame_count = fc;
		out_slot.pcm = pcm;
		insert_pcm_cache_lru_locked(g_audio.opus_cache, k_opus_cache_size, g_audio.opus_lru_seq, hash, byte_size, sr, eff_ch, std::move(pcm));
		g_audio.opus_chunks_decoded++;
	}
	else
	{
		g_audio.opus_decode_failures++;
	}
	LeaveCriticalSection(&g_audio.lock);
	return ok;
}

static void decode_chunk_into_slot(
	void const *raw_data,
	uint32_t byte_size,
	long compression,
	long encoding,
	uint32_t sample_rate_hz,
	s_native_sound_chunk_slot &out_slot,
	s_mcc_sound_chunk_info const *mcc_info = NULL)
{
	out_slot.pcm.clear();
	out_slot.frame_count = 0;
	out_slot.sample_rate_hz = sample_rate_hz ? sample_rate_hz : k_mixer_sample_rate;
	out_slot.channels = (encoding == _sound_encoding_stereo) ? 2u : 1u;
	out_slot.frame_pos = 0.0;

	if (!raw_data || !oh2_safe_audio_chunk_bytes(byte_size)) return;

	try
	{
	uint8_t const *bytes = (uint8_t const *)raw_data;

	if (mcc_info && mcc_info->mcc_compression != 0u)
	{
		if (mcc_info->sample_rate_hz > 0u) out_slot.sample_rate_hz = mcc_info->sample_rate_hz;
		if (mcc_info->mcc_compression == 5u) /* MCC 48 kHz length-prefixed Opus */
		{
			uint32_t ch = (mcc_info->mcc_encoding == 1u || mcc_info->mcc_encoding == 3u) ? 2u : 1u;
			decode_mcc_opus_into_slot(bytes, byte_size, ch, out_slot);
			return;
		}
		if (mcc_info->mcc_compression == 4u) /* MCC WMA */
		{
			decode_asf_wma_into_slot(bytes, byte_size, out_slot);
			return;
		}
		if (mcc_info->mcc_compression == 3u) /* MCC raw PCM16LE */
		{
			if (mcc_info->mcc_encoding == 3u) /* 4-channel downmixed to stereo */
			{
				uint32_t frames = byte_size / 8u;
				if (frames == 0u) return;
				out_slot.channels = 2u;
				out_slot.pcm.resize((size_t)frames * 2u);
				int16_t const *sp = (int16_t const *)bytes;
				for (uint32_t f = 0; f < frames; f++)
				{
					int l = ((int)sp[f * 4u + 0u] + (int)sp[f * 4u + 2u]) / 2;
					int r = ((int)sp[f * 4u + 1u] + (int)sp[f * 4u + 3u]) / 2;
					out_slot.pcm[(size_t)f * 2u + 0u] = clamp_s16(l);
					out_slot.pcm[(size_t)f * 2u + 1u] = clamp_s16(r);
				}
				out_slot.frame_count = frames;
				g_audio.pcm_chunks_decoded++;
				return;
			}
			out_slot.channels = (mcc_info->mcc_encoding == 1u) ? 2u : 1u;
			compression = _sound_compression_none_le;
			g_audio.pcm_chunks_decoded++;
		}
		else if (mcc_info->mcc_compression == 1u) /* MCC Xbox ADPCM */
		{
			if (mcc_info->mcc_encoding == 3u) /* 4-channel ADPCM: pairs of 72B stereo blocks -> downmix to stereo */
			{
				uint32_t blocks = byte_size / 144u;
				if (blocks == 0u) return;
				out_slot.channels = 2u;
				out_slot.pcm.reserve((size_t)blocks * 64u * 2u);
				auto decode_stereo_72 = [&](uint8_t const *blk, int16_t dst_lr[64][2])
				{
					int pred_l = (int16_t)(blk[0] | (blk[1] << 8));
					int idx_l = blk[2]; if (idx_l > 88) idx_l = 88;
					int pred_r = (int16_t)(blk[4] | (blk[5] << 8));
					int idx_r = blk[6]; if (idx_r > 88) idx_r = 88;
					int si = 0;
					dst_lr[si][0] = (int16_t)pred_l; dst_lr[si][1] = (int16_t)pred_r; si++;
					for (int g = 0; g < 8; g++)
					{
						uint8_t const *gl = blk + 8 + g * 8;
						uint8_t const *gr = blk + 12 + g * 8;
						for (int i = 0; i < 4; i++)
						{
							dst_lr[si][0] = ima_decode_nibble(gl[i] & 0x0F, pred_l, idx_l);
							dst_lr[si][1] = ima_decode_nibble(gr[i] & 0x0F, pred_r, idx_r);
							si++;
							if (!(g == 7 && i == 3))
							{
								dst_lr[si][0] = ima_decode_nibble((gl[i] >> 4) & 0x0F, pred_l, idx_l);
								dst_lr[si][1] = ima_decode_nibble((gr[i] >> 4) & 0x0F, pred_r, idx_r);
								si++;
							}
						}
					}
				};
				for (uint32_t b = 0; b < blocks; b++)
				{
					int16_t f_lr[64][2], r_lr[64][2];
					decode_stereo_72(bytes + (size_t)b * 144u, f_lr);
					decode_stereo_72(bytes + (size_t)b * 144u + 72u, r_lr);
					for (int s = 0; s < 64; s++)
					{
						out_slot.pcm.push_back(clamp_s16(((int)f_lr[s][0] + (int)r_lr[s][0]) / 2));
						out_slot.pcm.push_back(clamp_s16(((int)f_lr[s][1] + (int)r_lr[s][1]) / 2));
					}
				}
				out_slot.frame_count = blocks * 64u;
				g_audio.adpcm_blocks_decoded += blocks * 2u;
				return;
			}
			out_slot.channels = (mcc_info->mcc_encoding == 1u) ? 2u : 1u;
			compression = _sound_compression_xbox_adpcm;
		}
	}

	bool is_asf_wma = (encoding == _sound_encoding_codec) ||
		(compression == _sound_compression_wma) ||
		(byte_size >= 16u && memcmp(bytes, k_asf_header_guid, 16) == 0) ||
		(byte_size >= 16u && memcmp(bytes, k_mediatype_audio_guid, 16) == 0);
	if (is_asf_wma)
	{
		decode_asf_wma_into_slot(bytes, byte_size, out_slot);
		return;
	}

	if (compression == _sound_compression_xbox_adpcm || compression == _sound_compression_ima_adpcm)
	{
		if (out_slot.channels == 2u)
		{
			uint32_t blocks = byte_size / 72u;
			if (blocks == 0) return;
			out_slot.pcm.reserve((size_t)blocks * 64u * 2u);
			for (uint32_t b = 0; b < blocks; b++)
			{
				uint8_t const *blk = bytes + (size_t)b * 72u;
				int pred_l = (int16_t)(blk[0] | (blk[1] << 8));
				int idx_l = blk[2];
				if (idx_l > 88) idx_l = 88;
				int pred_r = (int16_t)(blk[4] | (blk[5] << 8));
				int idx_r = blk[6];
				if (idx_r > 88) idx_r = 88;

				/* Xbox ADPCM: sample 0 is the header predictor; samples 1..63 are
				 * the first 63 nibbles; nibble 63 is always 0 padding.
				 */
				out_slot.pcm.push_back((int16_t)pred_l);
				out_slot.pcm.push_back((int16_t)pred_r);
				for (int g = 0; g < 8; g++)
				{
					uint8_t const *gl = blk + 8 + g * 8;
					uint8_t const *gr = blk + 12 + g * 8;
					for (int i = 0; i < 4; i++)
					{
						int16_t l0 = ima_decode_nibble(gl[i] & 0x0F, pred_l, idx_l);
						int16_t r0 = ima_decode_nibble(gr[i] & 0x0F, pred_r, idx_r);
						out_slot.pcm.push_back(l0);
						out_slot.pcm.push_back(r0);
						if (!(g == 7 && i == 3))
						{
							int16_t l1 = ima_decode_nibble((gl[i] >> 4) & 0x0F, pred_l, idx_l);
							int16_t r1 = ima_decode_nibble((gr[i] >> 4) & 0x0F, pred_r, idx_r);
							out_slot.pcm.push_back(l1);
							out_slot.pcm.push_back(r1);
						}
					}
				}
			}
			out_slot.frame_count = blocks * 64u;
			g_audio.adpcm_blocks_decoded += blocks;
		}
		else
		{
			uint32_t blocks = byte_size / 36u;
			if (blocks == 0) return;
			out_slot.pcm.reserve((size_t)blocks * 64u);
			for (uint32_t b = 0; b < blocks; b++)
			{
				uint8_t const *blk = bytes + (size_t)b * 36u;
				int pred = (int16_t)(blk[0] | (blk[1] << 8));
				int idx = blk[2];
				if (idx > 88) idx = 88;
				out_slot.pcm.push_back((int16_t)pred);
				for (int i = 0; i < 31; i++)
				{
					out_slot.pcm.push_back(ima_decode_nibble(blk[4 + i] & 0x0F, pred, idx));
					out_slot.pcm.push_back(ima_decode_nibble((blk[4 + i] >> 4) & 0x0F, pred, idx));
				}
				/* 63rd nibble (low nibble of byte 31); high nibble is padding. */
				out_slot.pcm.push_back(ima_decode_nibble(blk[4 + 31] & 0x0F, pred, idx));
			}
			out_slot.frame_count = blocks * 64u;
			g_audio.adpcm_blocks_decoded += blocks;
		}
	}
	else if (compression == _sound_compression_none_le)
	{
		uint32_t samples = byte_size / 2u;
		uint32_t frames = samples / out_slot.channels;
		if (frames == 0) return;
		out_slot.pcm.resize((size_t)frames * out_slot.channels);
		memcpy(out_slot.pcm.data(), bytes, (size_t)frames * out_slot.channels * 2u);
		out_slot.frame_count = frames;
	}
	else if (compression == _sound_compression_none_be)
	{
		uint32_t samples = byte_size / 2u;
		uint32_t frames = samples / out_slot.channels;
		if (frames == 0) return;
		out_slot.pcm.resize((size_t)frames * out_slot.channels);
		for (uint32_t i = 0; i < frames * out_slot.channels; i++)
		{
			uint16_t be = (uint16_t)((bytes[i * 2] << 8) | bytes[i * 2 + 1]);
			out_slot.pcm[i] = (int16_t)be;
		}
		out_slot.frame_count = frames;
	}
	}
	catch (std::exception const &ex)
	{
		port_log("audio: caught C++ exception decoding chunk (%u bytes): %s", byte_size, ex.what());
		out_slot.pcm.clear();
		out_slot.frame_count = 0;
	}
}

static void promote_queued_locked(s_native_sound_source &src)
{
	unlock_and_clear_slot_locked(src.playing);
	if (src.queued.chunk != NULL)
	{
		src.playing = std::move(src.queued);
		src.queued.clear_unlocked();
	}
	refresh_source_state_locked(src);
}

static void compute_source_stereo_gains_locked(
	s_native_sound_source const &src,
	float &out_gain_l,
	float &out_gain_r,
	oh2_spatial_computed *out_spatial,
	bool *out_use_spatial)
{
	float base_db = src.props.gain_db.db;
	if (out_use_spatial) *out_use_spatial = false;
	if (out_spatial)
	{
		out_spatial->gain_l = 1.0f;
		out_spatial->gain_r = 1.0f;
		out_spatial->wet_gain_scale = 1.0f;
		out_spatial->itd_delay_l = 0.0f;
		out_spatial->itd_delay_r = 0.0f;
		out_spatial->dry_lpf_coeff = 1.0f;
		out_spatial->elev_shelf_gain = 0.0f;
	}

	if (src.props.flags.test(_platform_sound_source_override_speaker_output_bit))
	{
		float fl = src.props.override_speaker_gain_db[_speaker_front_left].db;
		float fr = src.props.override_speaker_gain_db[_speaker_front_right].db;
		float bl = src.props.override_speaker_gain_db[_speaker_back_left].db;
		float br = src.props.override_speaker_gain_db[_speaker_back_right].db;
		out_gain_l = db_to_lin(base_db + (fl > bl ? fl : bl));
		out_gain_r = db_to_lin(base_db + (fr > br ? fr : br));
		return;
	}

	float gl = 0.0f;
	float gr = 0.0f;

	if (!src.props.flags.test(_platform_sound_source_suppress_default_output_bit))
	{
		float fp_db = base_db + src.props.first_person_gain_db.db;
		gl += db_to_lin(fp_db + src.props.left_stereo_mix_db.db);
		gr += db_to_lin(fp_db + src.props.right_stereo_mix_db.db);
	}

	int vidx = src.props.output_3d_channel_index;
	bool has_3d = (vidx >= 0 && vidx < k_max_voices && g_audio.voices[vidx].valid);
	float v3_lin = 0.0f;
	if (has_3d)
	{
		/* sound_manager.cpp:2781 already transforms voice_update.position into
		 * listener-local coordinates (+X forward, +Y left, +Z up).
		 */
		s_native_sound_voice const &v = g_audio.voices[vidx];
		oh2_spatial_voice_params sp = {};
		sp.pos_x = v.position.x;
		sp.pos_y = v.position.y;
		sp.pos_z = v.position.z;
		sp.obstruction = v.obstruction;
		sp.occlusion = v.occlusion;
		sp.sample_rate_hz = (float)k_mixer_sample_rate;
		oh2_spatial_computed sc = {};
		oh2_spatial_compute(&sp, &sc);
		v3_lin = db_to_lin(base_db + src.props.output_3d_gain_db.db);
		if (out_spatial && out_use_spatial)
		{
			*out_spatial = sc;
			*out_use_spatial = (v3_lin > 0.0001f);
		}
		else
		{
			gl += v3_lin * sc.gain_l;
			gr += v3_lin * sc.gain_r;
		}
	}

	/* Match setup_speaker_mixbins(): multi-track music and surround loops can set
	 * suppress_default_output_bit alongside effect_type or override_speaker_index.
	 */
	switch (src.props.effect_type)
	{
	case _sound_output_front_speakers:
	case _sound_output_rear_speakers:
	{
		float g = db_to_lin(base_db);
		gl += g;
		gr += g;
		break;
	}
	case _sound_output_center_speakers:
	{
		float g = db_to_lin(base_db - 6.0f);
		gl += g;
		gr += g;
		break;
	}
	default:
		break;
	}
	if (src.props.override_speaker_index != NONE)
	{
		float g = db_to_lin(base_db);
		gl += g;
		gr += g;
	}

	/* If this voice is purely 3D (dry stereo sum negligible), expose the 3D peak in gain telemetry */
	out_gain_l = clamp_f(gl, 0.0f, 1.25f);
	out_gain_r = clamp_f(gr, 0.0f, 1.25f);
	if (out_spatial && out_use_spatial && *out_use_spatial)
	{
		out_spatial->gain_l *= clamp_f(v3_lin, 0.0f, 1.25f);
		out_spatial->gain_r *= clamp_f(v3_lin, 0.0f, 1.25f);
	}
}

static void mix_frames_locked(int16_t *out_stereo, uint32_t frame_count, bool write_output)
{
	static float mix_l[k_mixer_buffer_frames];
	static float mix_r[k_mixer_buffer_frames];
	static float rev_in_l[k_mixer_buffer_frames];
	static float rev_in_r[k_mixer_buffer_frames];
	static float rev_out_l[k_mixer_buffer_frames];
	static float rev_out_r[k_mixer_buffer_frames];

	uint32_t offset = 0;
	while (offset < frame_count)
	{
		uint32_t chunk_frames = std::min<uint32_t>(frame_count - offset, k_mixer_buffer_frames);
		bool do_reverb = write_output && g_audio.reverb_supermix_enabled;
		if (write_output)
		{
			memset(mix_l, 0, chunk_frames * sizeof(float));
			memset(mix_r, 0, chunk_frames * sizeof(float));
			if (do_reverb)
			{
				memset(rev_in_l, 0, chunk_frames * sizeof(float));
				memset(rev_in_r, 0, chunk_frames * sizeof(float));
			}
		}

		uint32_t active_now = 0;
		for (int s = 0; s < k_max_sources; s++)
		{
			s_native_sound_source &src = g_audio.sources[s];
			if (src.playing.chunk == NULL || src.paused || g_audio.global_paused) continue;
			active_now++;

			/* Pick up asynchronously decoded WMA/Opus audio and seek forward by elapsed decode wait for cutscene sync */
			if (src.playing.pending_wma_hash != 0 && src.playing.pcm.empty())
			{
				double wait_frames = src.playing.pending_wait_mixer_frames;
				long saved_start_bytes = src.playing.pending_start_offset_bytes;
				if (lookup_wma_cache_locked(src.playing.pending_wma_hash, src.playing.pending_wma_size, src.playing))
				{
					src.source_rate_hz = src.playing.sample_rate_hz;
					uint32_t ch = src.playing.channels ? src.playing.channels : 1u;
					uint32_t start_f = (saved_start_bytes > 0) ? ((uint32_t)saved_start_bytes / (2u * ch)) : 0u;
					double sync_pos = 0.0;
					if (!oh2_audio_compute_async_sync_frame_pos(wait_frames, k_mixer_sample_rate, src.playing.sample_rate_hz, start_f, src.playing.frame_count, &sync_pos))
					{
						promote_queued_locked(src);
						continue;
					}
					src.playing.frame_pos = sync_pos;
				}
				else
				{
					src.playing.pending_wait_mixer_frames += (double)chunk_frames;
					continue; /* keep slot alive waiting for worker thread */
				}
			}
			if (src.queued.pending_wma_hash != 0 && src.queued.pcm.empty())
			{
				lookup_wma_cache_locked(src.queued.pending_wma_hash, src.queued.pending_wma_size, src.queued);
			}

			float pitch_ratio = powf(2.0f, oh2_clamp_pitch_cents_xbox(src.props.pitch_in_cents) / 1200.0f);
			double src_hz = (double)(src.playing.sample_rate_hz ? src.playing.sample_rate_hz : k_mixer_sample_rate);
			double step = clamp_f((float)((src_hz * (double)pitch_ratio) / (double)k_mixer_sample_rate), 0.03125f, 8.0f);

			float gain_l = 0.0f;
			float gain_r = 0.0f;
			oh2_spatial_computed sc = {};
			bool use_spatial = false;
			compute_source_stereo_gains_locked(src, gain_l, gain_r, &sc, &use_spatial);
			float gmax = (gain_l > gain_r) ? gain_l : gain_r;
			if (use_spatial)
			{
				float sgmax = (sc.gain_l > sc.gain_r) ? sc.gain_l : sc.gain_r;
				if (sgmax > gmax) gmax = sgmax;
			}
			if (gmax > g_audio.peak_gain) g_audio.peak_gain = gmax;

			float rev_send = 0.0f;
			if (do_reverb)
			{
				float rev_db = src.props.reverb_gain_db.to_real();
				short vi = src.props.output_3d_channel_index;
				if (vi >= 0 && vi < k_max_voices && g_audio.voices[vi].valid)
				{
					rev_db += g_audio.voices[vi].reverb_gain_db.to_real();
				}
				if (rev_db > -60.0f)
				{
					rev_send = powf(10.0f, clamp_f(rev_db, -60.0f, 0.0f) * (1.0f / 20.0f));
					if (use_spatial) rev_send *= sc.wet_gain_scale; /* occlusion attenuates wet send; obstruction does not */
				}
			}

			if (!write_output || src.playing.frame_count == 0 || src.playing.pcm.empty())
			{
				double remaining = (double)chunk_frames;
				while (remaining > 0.0 && src.playing.chunk != NULL)
				{
					src_hz = (double)(src.playing.sample_rate_hz ? src.playing.sample_rate_hz : k_mixer_sample_rate);
					step = clamp_f((float)((src_hz * (double)pitch_ratio) / (double)k_mixer_sample_rate), 0.05f, 8.0f);
					if (src.playing.frame_count == 0)
					{
						promote_queued_locked(src);
						break;
					}
					double needed = ((double)src.playing.frame_count - src.playing.frame_pos) / step;
					if (remaining < needed)
					{
						src.playing.frame_pos += step * remaining;
						break;
					}
					remaining -= needed;
					double carry = src.playing.frame_pos + step * needed - (double)src.playing.frame_count;
					if (carry < 0.0) carry = 0.0;
					promote_queued_locked(src);
					if (src.playing.chunk != NULL && src.playing.frame_count > 0)
						src.playing.frame_pos = carry;
				}
				continue;
			}

			uint32_t max_f = src.playing.frame_count;
			uint32_t ch = src.playing.channels;
			int16_t const *pcm = src.playing.pcm.data();
			double pos = src.playing.frame_pos;

			for (uint32_t f = 0; f < chunk_frames; f++)
			{
				uint32_t i0 = (uint32_t)pos;
				if (i0 >= max_f)
				{
					double carry = pos - (double)max_f;
					if (carry < 0.0) carry = 0.0;
					promote_queued_locked(src);
					if (src.playing.chunk == NULL || src.playing.frame_count == 0 || src.playing.pcm.empty())
					{
						pos = 0.0;
						break;
					}
					max_f = src.playing.frame_count;
					ch = src.playing.channels;
					pcm = src.playing.pcm.data();
					src_hz = (double)(src.playing.sample_rate_hz ? src.playing.sample_rate_hz : k_mixer_sample_rate);
					step = clamp_f((float)((src_hz * (double)pitch_ratio) / (double)k_mixer_sample_rate), 0.05f, 8.0f);
					pos = carry;
					i0 = (uint32_t)pos;
					if (i0 >= max_f)
					{
						promote_queued_locked(src);
						pos = 0.0;
						break;
					}
				}
				uint32_t i1 = (i0 + 1u < max_f) ? (i0 + 1u) : i0;
				float frac = (float)(pos - (double)i0);

				float sl, sr;
				if (ch == 2u)
				{
					float l0 = (float)pcm[i0 * 2u + 0u];
					float r0 = (float)pcm[i0 * 2u + 1u];
					float l1 = (float)pcm[i1 * 2u + 0u];
					float r1 = (float)pcm[i1 * 2u + 1u];
					sl = (l0 + (l1 - l0) * frac) / 32768.0f;
					sr = (r0 + (r1 - r0) * frac) / 32768.0f;
				}
				else
				{
					float s0 = (float)pcm[i0];
					float s1 = (float)pcm[i1];
					float sm = (s0 + (s1 - s0) * frac) / 32768.0f;
					sl = sm;
					sr = sm;
				}

				float out_l = sl * gain_l;
				float out_r = sr * gain_r;
				if (use_spatial)
				{
					float sp_l = 0.0f, sp_r = 0.0f;
					oh2_spatial_process_sample(&src.spatial, &sc, sl, sr, &sp_l, &sp_r);
					out_l += sp_l;
					out_r += sp_r;
				}
				mix_l[f] += out_l;
				mix_r[f] += out_r;
				if (rev_send > 0.001f)
				{
					rev_in_l[f] += out_l * rev_send;
					rev_in_r[f] += out_r * rev_send;
				}
				pos += step;
			}

			if (src.playing.chunk != NULL)
			{
				src.playing.frame_pos = pos;
				if (pos >= (double)src.playing.frame_count)
				{
					promote_queued_locked(src);
				}
			}
		}

		if (active_now > g_audio.active_peak) g_audio.active_peak = active_now;
		g_audio.frames_mixed += chunk_frames;

		if (write_output && out_stereo)
		{
			if (do_reverb && g_audio.reverb.process_block(rev_in_l, rev_in_r, rev_out_l, rev_out_r, chunk_frames))
			{
				g_audio.reverb_blocks_active++;
				for (uint32_t f = 0; f < chunk_frames; f++)
				{
					mix_l[f] += rev_out_l[f];
					mix_r[f] += rev_out_r[f];
				}
			}
			g_audio.bink_pcm.pop_mix_add(mix_l, mix_r, chunk_frames, g_audio.bink_vol_l, g_audio.bink_vol_r);
			port_config const *pcfg = port_get_config();
			float master_gain = (pcfg && pcfg->audio_mute) ? 0.0f : clamp_f(pcfg ? pcfg->master_volume : 1.0f, 0.0f, 1.0f);
			int16_t *dst = out_stereo + (size_t)offset * 2u;
			for (uint32_t f = 0; f < chunk_frames; f++)
			{
				float ol = soft_clip_sample(mix_l[f] * master_gain);
				float or_ = soft_clip_sample(mix_r[f] * master_gain);
				dst[f * 2u + 0u] = clamp_s16((int)(clamp_f(ol, -1.0f, 1.0f) * 32767.0f));
				dst[f * 2u + 1u] = clamp_s16((int)(clamp_f(or_, -1.0f, 1.0f) * 32767.0f));
			}
		}

		offset += chunk_frames;
	}
}

static bool reopen_waveout_unlocked(void)
{
	if (!g_audio.wave_event) return false;
	if (g_audio.wave_out)
	{
		waveOutReset(g_audio.wave_out);
		for (int i = 0; i < k_mixer_buffer_count; i++)
		{
			if (g_audio.headers[i].dwFlags & WHDR_PREPARED)
			{
				waveOutUnprepareHeader(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
			}
		}
		waveOutClose(g_audio.wave_out);
		g_audio.wave_out = NULL;
	}

	WAVEFORMATEX wfx = {};
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;
	wfx.nSamplesPerSec = k_mixer_sample_rate;
	wfx.wBitsPerSample = 16;
	wfx.nBlockAlign = (WORD)(wfx.nChannels * (wfx.wBitsPerSample / 8));
	wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

	ResetEvent(g_audio.wave_event);
	MMRESULT mr = waveOutOpen(&g_audio.wave_out, WAVE_MAPPER, &wfx, (DWORD_PTR)g_audio.wave_event, 0, CALLBACK_EVENT);
	if (mr != MMSYSERR_NOERROR || !g_audio.wave_out)
	{
		g_audio.wave_out = NULL;
		return false;
	}
	for (int i = 0; i < k_mixer_buffer_count; i++)
	{
		memset(g_audio.buffers[i], 0, sizeof(g_audio.buffers[i]));
		memset(&g_audio.headers[i], 0, sizeof(WAVEHDR));
		g_audio.headers[i].lpData = (LPSTR)g_audio.buffers[i];
		g_audio.headers[i].dwBufferLength = sizeof(g_audio.buffers[i]);
		waveOutPrepareHeader(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
		waveOutWrite(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
	}
	g_audio.last_wave_progress_ms = GetTickCount();
	return true;
}

static DWORD WINAPI audio_mixer_thread(LPVOID)
{
	g_audio.last_wave_progress_ms = GetTickCount();
	while (InterlockedCompareExchange(&g_audio.thread_stop, 0, 0) == 0)
	{
		bool queued_any = false;
		bool write_failed = false;
		if (g_audio.wave_out)
		{
			for (int i = 0; i < k_mixer_buffer_count; i++)
			{
				WAVEHDR &hdr = g_audio.headers[i];
				if (hdr.dwFlags & WHDR_DONE)
				{
					EnterCriticalSection(&g_audio.lock);
					mix_frames_locked(g_audio.buffers[i], k_mixer_buffer_frames, true);
					LeaveCriticalSection(&g_audio.lock);
					MMRESULT mr = waveOutWrite(g_audio.wave_out, &hdr, sizeof(hdr));
					if (mr == MMSYSERR_NOERROR)
					{
						g_audio.last_wave_progress_ms = GetTickCount();
						queued_any = true;
					}
					else
					{
						write_failed = true;
					}
				}
			}
		}

		DWORD now_ms = GetTickCount();
		DWORD idle_ms = now_ms - g_audio.last_wave_progress_ms;
		bool focus_recheck = (InterlockedExchange(&g_audio.focus_recheck_requested, 0) != 0);
		if (write_failed || (!queued_any && idle_ms > 600u) || (focus_recheck && !queued_any && idle_ms > 250u) || !g_audio.wave_out)
		{
			if (reopen_waveout_unlocked())
			{
				port_log("audio: recovered WinMM waveOut stream after stall/focus change");
			}
			else
			{
				g_audio.last_wave_progress_ms = now_ms;
				Sleep(50);
			}
			continue;
		}

		if (!queued_any && g_audio.wave_event)
		{
			WaitForSingleObject(g_audio.wave_event, 20);
		}
	}
	return 0;
}

/* ---------- Shell memory hooks */

void shell_sound_memory_initialize(void) {}
void shell_sound_memory_dispose(void) {}

void *shell_sound_memory_allocate(unsigned long size, XALLOC_ATTRIBUTES)
{
	return _aligned_malloc(size ? size : 1, 16);
}

unsigned long shell_sound_memory_size(void *address, XALLOC_ATTRIBUTES)
{
	return address ? (unsigned long)_aligned_msize(address, 16, 0) : 0;
}

void shell_sound_memory_free(void *address, XALLOC_ATTRIBUTES)
{
	if (address) _aligned_free(address);
}

/* ---------- Platform sound API */

void platform_sound_set_debug_sound_environment_parameter(long, real) {}
void platform_sound_set_sound_environment_source_parameter(long, real) {}
void platform_sound_enable_direct_supermix(bool) {}
void platform_sound_enable_reverb_supermix(bool enable)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.reverb_supermix_enabled = enable;
	g_audio.reverb.set_enabled(enable && g_audio.reverb.get_target_wet_gain() > 0.0f);
	LeaveCriticalSection(&g_audio.lock);
}
unsigned long dsound_frequency_to_filter_coefficient(real) { return 0; }
unsigned long dsound_resonance_to_filter_coefficient(real) { return 0; }
unsigned long dsound_gain_to_filter_coefficient(real) { return 0; }
void interrupt_time_error(long *, char const *) {}

bool platform_sound_initialize(s_sound_preferences const *preferences)
{
	ensure_audio_lock();
	EnterCriticalSection(&g_audio.lock);

	for (int i = 0; i < k_max_sources; i++)
	{
		g_audio.sources[i].playing.clear_unlocked();
		g_audio.sources[i].queued.clear_unlocked();
		g_audio.sources[i].allocated = false;
		g_audio.sources[i].paused = false;
		g_audio.sources[i].state = _sound_source_idle;
		memset(&g_audio.sources[i].props, 0, sizeof(g_audio.sources[i].props));
		g_audio.sources[i].props.output_3d_channel_index = NONE;
		g_audio.sources[i].props.sample_rate = _sound_sample_rate_44k;
		g_audio.sources[i].start_offset_bytes = 0;
		g_audio.sources[i].source_rate_hz = k_mixer_sample_rate;
		oh2_spatial_state_reset(&g_audio.sources[i].spatial);
	}
	memset(g_audio.voices, 0, sizeof(g_audio.voices));
	memset(g_audio.staged_voices, 0, sizeof(g_audio.staged_voices));
	memset(g_audio.voice_dirty, 0, sizeof(g_audio.voice_dirty));
	g_audio.in_scene = false;
	memset(&g_audio.listener, 0, sizeof(g_audio.listener));
	g_audio.global_doppler_factor = 1.0f;
	memset(g_audio.global_mixbin_headroom, 0, sizeof(g_audio.global_mixbin_headroom));
	g_audio.reverb.init(k_mixer_sample_rate);
	g_audio.reverb_supermix_enabled = true;
	g_audio.bink_pcm.clear();
	g_audio.bink_vol_l = 1.0f;
	g_audio.bink_vol_r = 1.0f;
	g_audio.reverb_updates = 0;
	g_audio.reverb_blocks_active = 0;
	g_audio.global_paused = false;
	g_audio.chunks_queued = 0;
	g_audio.adpcm_blocks_decoded = 0;
	g_audio.wma_chunks_decoded = 0;
	g_audio.wma_decode_failures = 0;
	g_audio.frames_mixed = 0;
	g_audio.props_inited = 0;
	g_audio.active_peak = 0;
	g_audio.peak_gain = 0.0f;
	g_audio.last_advance_ms = system_milliseconds();

	long cursor = 0;
	for (long t = 0; t < k_number_of_sound_channel_source_types; t++)
	{
		long cnt = preferences ? (long)preferences->physical_source_counts[t] : (t == 0 ? 32 : (t == 1 ? 16 : 8));
		if (cnt < 0) cnt = 0;
		if (cursor + cnt > k_max_sources) cnt = k_max_sources - cursor;
		if (cnt == 0)
		{
			g_audio.source_first_indices[t] = 0;
			g_audio.source_last_indices[t] = -1;
		}
		else
		{
			g_audio.source_first_indices[t] = cursor;
			g_audio.source_last_indices[t] = cursor + cnt - 1;
			for (long i = cursor; i < cursor + cnt; i++)
			{
				g_audio.sources[i].allocated = true;
				g_audio.sources[i].state = _sound_source_idle;
				g_audio.sources[i].props.output_3d_channel_index = NONE;
				g_audio.sources[i].props.sample_rate = _sound_sample_rate_44k;
			}
			cursor += cnt;
		}
	}

	g_audio.voice_count = preferences ? (long)preferences->physical_3d_voice_count : 32;
	if (g_audio.voice_count < 0) g_audio.voice_count = 0;
	if (g_audio.voice_count > k_max_voices) g_audio.voice_count = k_max_voices;

	g_audio.waveout_active = false;
	g_audio.wave_out = NULL;
	g_audio.wave_event = NULL;
	g_audio.mix_thread = NULL;
	g_audio.thread_stop = 0;
	g_audio.focus_recheck_requested = 0;
	g_audio.last_wave_progress_ms = GetTickCount();

	bool headless = port_get_config() && port_get_config()->headless;
	if (!headless)
	{
		WAVEFORMATEX wfx = {};
		wfx.wFormatTag = WAVE_FORMAT_PCM;
		wfx.nChannels = 2;
		wfx.nSamplesPerSec = k_mixer_sample_rate;
		wfx.wBitsPerSample = 16;
		wfx.nBlockAlign = (WORD)(wfx.nChannels * (wfx.wBitsPerSample / 8));
		wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

		g_audio.wave_event = CreateEventA(NULL, FALSE, FALSE, NULL);
		MMRESULT mr = waveOutOpen(&g_audio.wave_out, WAVE_MAPPER, &wfx, (DWORD_PTR)g_audio.wave_event, 0, CALLBACK_EVENT);
		if (mr == MMSYSERR_NOERROR && g_audio.wave_out)
		{
			for (int i = 0; i < k_mixer_buffer_count; i++)
			{
				memset(g_audio.buffers[i], 0, sizeof(g_audio.buffers[i]));
				memset(&g_audio.headers[i], 0, sizeof(WAVEHDR));
				g_audio.headers[i].lpData = (LPSTR)g_audio.buffers[i];
				g_audio.headers[i].dwBufferLength = sizeof(g_audio.buffers[i]);
				waveOutPrepareHeader(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
				waveOutWrite(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
			}
			g_audio.waveout_active = true;
			g_audio.mix_thread = CreateThread(NULL, 0, audio_mixer_thread, NULL, 0, NULL);
		}
		else
		{
			port_log("audio: waveOutOpen failed (mmresult=%u), falling back to silent mixer", (unsigned)mr);
			if (g_audio.wave_event) { CloseHandle(g_audio.wave_event); g_audio.wave_event = NULL; }
			g_audio.wave_out = NULL;
		}
	}

	g_audio.initialized = true;
	port_log("audio: initialized (%s, %dHz stereo PCM16, sources=%ld, voices=%ld)",
		g_audio.waveout_active ? "WinMM waveOut" : "silent headless mixer",
		k_mixer_sample_rate, cursor, g_audio.voice_count);

	LeaveCriticalSection(&g_audio.lock);
	return true;
}

void platform_sound_reset(void)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	for (int i = 0; i < k_max_sources; i++)
	{
		stop_source_locked(i);
	}
	for (int i = 0; i < k_max_voices; i++)
	{
		g_audio.voices[i].valid = false;
	}
	g_audio.reverb.reset();
	g_audio.bink_pcm.clear();
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_dispose(void)
{
	if (!g_audio.lock_init) return;

	if (g_audio.mix_thread)
	{
		InterlockedExchange(&g_audio.thread_stop, 1);
		if (g_audio.wave_event) SetEvent(g_audio.wave_event);
		WaitForSingleObject(g_audio.mix_thread, 2000);
		CloseHandle(g_audio.mix_thread);
		g_audio.mix_thread = NULL;
	}

	if (g_audio.wave_out)
	{
		waveOutReset(g_audio.wave_out);
		for (int i = 0; i < k_mixer_buffer_count; i++)
		{
			if (g_audio.headers[i].dwFlags & WHDR_PREPARED)
			{
				waveOutUnprepareHeader(g_audio.wave_out, &g_audio.headers[i], sizeof(WAVEHDR));
			}
		}
		waveOutClose(g_audio.wave_out);
		g_audio.wave_out = NULL;
	}

	if (g_audio.wave_event)
	{
		CloseHandle(g_audio.wave_event);
		g_audio.wave_event = NULL;
	}

	stop_wma_worker();
	mf_opus_dispose_all();

	EnterCriticalSection(&g_audio.lock);
	for (int i = 0; i < k_max_sources; i++)
	{
		stop_source_locked(i);
	}
	for (int i = 0; i < k_wma_cache_size; i++)
	{
		g_audio.wma_cache[i].valid = false;
		g_audio.wma_cache[i].pcm.clear();
	}
	for (int i = 0; i < k_opus_cache_size; i++)
	{
		g_audio.opus_cache[i].valid = false;
		g_audio.opus_cache[i].pcm.clear();
	}
	g_audio.reverb.reset();
	g_audio.bink_pcm.clear();
	uint64_t q = g_audio.chunks_queued;
	uint64_t adpcm = g_audio.adpcm_blocks_decoded;
	uint64_t pcm_ok = g_audio.pcm_chunks_decoded;
	uint64_t opus_ok = g_audio.opus_chunks_decoded;
	uint64_t opus_fail = g_audio.opus_decode_failures;
	uint64_t wma_ok = g_audio.wma_chunks_decoded;
	uint64_t wma_fail = g_audio.wma_decode_failures;
	uint64_t frames = g_audio.frames_mixed;
	uint64_t props = g_audio.props_inited;
	uint64_t rev_u = g_audio.reverb_updates;
	uint64_t rev_b = g_audio.reverb_blocks_active;
	uint32_t peak = g_audio.active_peak;
	float peak_gain = g_audio.peak_gain;
	bool stop_mf = g_audio.mf_started;
	g_audio.mf_started = false;
	g_audio.codec_available = false;
	g_audio.waveout_active = false;
	g_audio.initialized = false;
	LeaveCriticalSection(&g_audio.lock);

	if (stop_mf)
	{
		MFShutdown();
	}

	port_log("audio: disposed (props_inited=%llu, chunks_queued=%llu, adpcm_blocks=%llu, pcm_decoded=%llu, opus_decoded=%llu, opus_fail=%llu, wma_decoded=%llu, wma_fail=%llu, frames_mixed=%llu, active_peak=%u, peak_gain=%.2f, rev_updates=%llu, rev_blocks=%llu)",
		(unsigned long long)props, (unsigned long long)q, (unsigned long long)adpcm,
		(unsigned long long)pcm_ok, (unsigned long long)opus_ok, (unsigned long long)opus_fail,
		(unsigned long long)wma_ok, (unsigned long long)wma_fail, (unsigned long long)frames, peak, peak_gain,
		(unsigned long long)rev_u, (unsigned long long)rev_b);
}

void platform_sound_codec_initialize(e_map_memory_configuration)
{
	ensure_audio_lock();
	EnterCriticalSection(&g_audio.lock);
	bool ok = ensure_wma_worker_started_locked();
	if (ok) g_audio.codec_available = true;
	LeaveCriticalSection(&g_audio.lock);
	if (ok)
	{
		port_log("audio: async WMA decode worker initialized (32-slot LRU cache)");
	}
}

void platform_sound_codec_dispose(void)
{
	if (!g_audio.lock_init) return;
	stop_wma_worker();
	EnterCriticalSection(&g_audio.lock);
	for (int i = 0; i < k_wma_cache_size; i++)
	{
		g_audio.wma_cache[i].valid = false;
		g_audio.wma_cache[i].pcm.clear();
		g_audio.wma_cache[i].last_used_seq = 0;
	}
	g_audio.codec_available = false;
	LeaveCriticalSection(&g_audio.lock);
}

bool platform_sound_codec_available(void)
{
	return g_audio.codec_available;
}
void platform_sound_codec_set_memory_size(bool) {}
void platform_sound_begin_scene(void)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.in_scene = true;
	memset(g_audio.voice_dirty, 0, sizeof(g_audio.voice_dirty));
	LeaveCriticalSection(&g_audio.lock);
}
void update_reverb(_DSP_IMAGE_halofx_FX_INDICES, sound_environment const *environment)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	if (!environment)
	{
		g_audio.reverb.set_enabled(false);
	}
	else
	{
		oh2_reverb_params rp = {};
		rp.enabled = g_audio.reverb_supermix_enabled && (environment->room_intensity_db.to_real() > -90.0f);
		rp.room_intensity_db = environment->room_intensity_db.to_real();
		rp.room_intensity_hf_db = environment->room_intensity_hf_db.to_real();
		rp.decay_time_sec = environment->decay_time;
		rp.decay_hf_ratio = environment->decay_hf_ratio;
		rp.reflections_intensity_db = environment->reflections_intensity_db.to_real();
		rp.reflections_delay_sec = environment->reflections_delay;
		rp.reverb_intensity_db = environment->reverb_intensity_db.to_real();
		rp.reverb_delay_sec = environment->reverb_delay;
		rp.diffusion = environment->diffusion;
		rp.density = environment->density;
		g_audio.reverb.set_params(rp);
		g_audio.reverb_updates++;
	}
	LeaveCriticalSection(&g_audio.lock);
}

void reset_reverb(_DSP_IMAGE_halofx_FX_INDICES)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.reverb.reset();
	g_audio.bink_pcm.clear();
	LeaveCriticalSection(&g_audio.lock);
}
real azimuth_intersection(real, real, real, real) { return 0.0f; }

void platform_sound_end_scene(void)
{
	if (!g_audio.initialized) return;

	EnterCriticalSection(&g_audio.lock);
	if (g_audio.in_scene)
	{
		for (int i = 0; i < k_max_voices; i++)
		{
			if (g_audio.voice_dirty[i])
			{
				g_audio.voices[i] = g_audio.staged_voices[i];
				g_audio.voice_dirty[i] = false;
			}
		}
		g_audio.in_scene = false;
	}
	if (!g_audio.waveout_active)
	{
		unsigned long now = system_milliseconds();
		unsigned long dt_ms = now - g_audio.last_advance_ms;
		g_audio.last_advance_ms = now;
		if (dt_ms > 100) dt_ms = 100;
		if (dt_ms == 0) dt_ms = 16;

		uint32_t frames = (uint32_t)((dt_ms * k_mixer_sample_rate) / 1000u);
		mix_frames_locked(NULL, frames, false);
	}
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_flush(void) {}

void platform_sound_get_status(s_platform_sound_status *out_status)
{
	if (!out_status) return;
	memset(out_status, 0, sizeof(*out_status));
	if (!g_audio.initialized) return;

	EnterCriticalSection(&g_audio.lock);
	for (long t = 0; t < k_number_of_sound_channel_source_types; t++)
	{
		out_status->source_first_indices[t] = g_audio.source_first_indices[t];
		out_status->source_last_indices[t] = g_audio.source_last_indices[t];
	}
	for (int i = 0; i < k_max_sources; i++)
	{
		if (g_audio.sources[i].allocated)
		{
			short st = g_audio.sources[i].state;
			if (st >= 0 && st < k_number_of_sound_source_states)
			{
				out_status->sources_by_state[st].set(i, true);
			}
		}
	}
	for (long v = 0; v < g_audio.voice_count; v++)
	{
		out_status->available_voices.set(v, true);
	}
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_synch_playback(long) {}
void platform_sound_set_global_doppler_factor(real factor)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.global_doppler_factor = clamp_f(factor, 0.0f, 10.0f);
	LeaveCriticalSection(&g_audio.lock);
}
void platform_sound_set_global_mixbin_headroom(long mixbin, long headroom)
{
	if (!g_audio.lock_init || mixbin < 0 || mixbin >= 16) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.global_mixbin_headroom[mixbin] = headroom;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_pause(void)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.global_paused = true;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_unpause(void)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.reverb.reset();
	g_audio.global_paused = false;
	if (g_audio.wave_event) SetEvent(g_audio.wave_event);
	LeaveCriticalSection(&g_audio.lock);
}

void port_audio_on_focus(bool focused)
{
	if (focused && g_audio.waveout_active)
	{
		InterlockedExchange(&g_audio.focus_recheck_requested, 1);
		if (g_audio.wave_event) SetEvent(g_audio.wave_event);
	}
}

void platform_sound_source_pause(long source_index)
{
	if (!g_audio.lock_init || source_index < 0 || source_index >= k_max_sources) return;
	EnterCriticalSection(&g_audio.lock);
	stop_source_locked(source_index);
	g_audio.sources[source_index].paused = true;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_source_prepare_for_unpause(long source_index, long start_offset)
{
	if (!g_audio.lock_init || source_index < 0 || source_index >= k_max_sources) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.sources[source_index].start_offset_bytes = start_offset > 0 ? start_offset : 0;
	g_audio.sources[source_index].paused = false;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_source_queue_sound(long source_index, s_sound_permutation_chunk const *sound)
{
	if (!g_audio.initialized || !sound || source_index < 0 || source_index >= k_max_sources) return;

	s_sound_permutation_chunk *mutable_chunk = const_cast<s_sound_permutation_chunk *>(sound);
	void *data = sound_cache_sound_hardware_lock(mutable_chunk);
	uint32_t byte_size = (uint32_t)std::max<long>(0, sound->get_sample_size());
	long owner_tag = sound_cache_sound_get_owner_tag_index(mutable_chunk);

	long compression = _sound_compression_xbox_adpcm;
	long encoding = _sound_encoding_mono;
	uint32_t sample_rate_hz = k_mixer_sample_rate;
	if (owner_tag != NONE)
	{
		s_cache_file_sound_definition const *def = sound_definition_get(owner_tag);
		if (def)
		{
			compression = def->compression;
			encoding = def->encoding;
			sample_rate_hz = sample_rate_enum_to_hz(def->sample_rate);
		}
	}

	s_mcc_sound_chunk_info mcc_info = {};
	bool has_mcc_info = mcc_content_is_map_open() && mcc_content_get_sound_chunk_info(sound->file_offset, &mcc_info);

	s_native_sound_chunk_slot slot;
	slot.clear_unlocked();
	slot.chunk = sound;
	decode_chunk_into_slot(data, byte_size, compression, encoding, sample_rate_hz, slot, has_mcc_info ? &mcc_info : NULL);
	sound_cache_sound_hardware_unlock(mutable_chunk);

	EnterCriticalSection(&g_audio.lock);
	s_native_sound_source &src = g_audio.sources[source_index];
	src.paused = false;
	src.source_rate_hz = slot.sample_rate_hz ? slot.sample_rate_hz : sample_rate_hz;
	if (src.playing.chunk == NULL)
	{
		if (src.start_offset_bytes > 0)
		{
			if (slot.frame_count > 0)
			{
				uint32_t start_frame = 0;
				if (has_mcc_info && (mcc_info.mcc_compression == 5u || mcc_info.mcc_compression == 3u))
				{
					uint32_t xbox_ch = (encoding == _sound_encoding_stereo) ? 2u : 1u;
					uint32_t adpcm_frames = ((uint32_t)src.start_offset_bytes / (36u * xbox_ch)) * 64u;
					uint32_t src_sr = sample_rate_hz ? sample_rate_hz : 44100u;
					uint32_t dst_sr = slot.sample_rate_hz ? slot.sample_rate_hz : src_sr;
					start_frame = (uint32_t)(((uint64_t)adpcm_frames * dst_sr) / src_sr);
				}
				else
				{
					uint32_t ch = slot.channels ? slot.channels : 1u;
					if (compression == _sound_compression_xbox_adpcm || compression == _sound_compression_ima_adpcm)
					{
						uint32_t block_bytes = 36u * ch;
						start_frame = ((uint32_t)src.start_offset_bytes / block_bytes) * 64u;
					}
					else if (compression == _sound_compression_none_le || compression == _sound_compression_none_be)
					{
						start_frame = (uint32_t)src.start_offset_bytes / (2u * ch);
					}
				}
				if (start_frame >= slot.frame_count)
					start_frame = slot.frame_count - 1u;
				slot.frame_pos = (double)start_frame;
			}
			else if (slot.pending_wma_hash != 0)
			{
				slot.pending_start_offset_bytes = src.start_offset_bytes;
			}
			src.start_offset_bytes = 0;
		}
		src.playing = std::move(slot);
	}
	else if (src.queued.chunk == NULL)
	{
		src.queued = std::move(slot);
	}
	else
	{
		/* Replace queued slot cleanly */
		unlock_and_clear_slot_locked(src.queued);
		src.queued = std::move(slot);
	}
	refresh_source_state_locked(src);
	g_audio.chunks_queued++;
	LeaveCriticalSection(&g_audio.lock);
}

bool platform_sound_source_verify_sounds(long source_index, s_sound_permutation_chunk const *sound, s_sound_permutation_chunk const *queued_sound)
{
	if (!g_audio.initialized || source_index < 0 || source_index >= k_max_sources) return true;
	EnterCriticalSection(&g_audio.lock);
	s_native_sound_source const &src = g_audio.sources[source_index];
	bool ok = (src.playing.chunk == NULL || src.playing.chunk == sound || sound == NULL) &&
		(src.queued.chunk == NULL || src.queued.chunk == queued_sound || queued_sound == NULL);
	LeaveCriticalSection(&g_audio.lock);
	return ok;
}

void platform_sound_source_signal_complete(long)
{
	/* Halo 2 calls this right after queueing the final chunk to indicate no further
	 * chunks follow; active playback continues until queued buffers drain to idle.
	 */
}

void platform_sound_source_stop(long source_index)
{
	if (!g_audio.lock_init || source_index < 0 || source_index >= k_max_sources) return;
	EnterCriticalSection(&g_audio.lock);
	stop_source_locked(source_index);
	LeaveCriticalSection(&g_audio.lock);
}

short platform_sound_source_get_state(long source_index)
{
	if (!g_audio.initialized || source_index < 0 || source_index >= k_max_sources) return _sound_source_idle;
	EnterCriticalSection(&g_audio.lock);
	short st = g_audio.sources[source_index].state;
	LeaveCriticalSection(&g_audio.lock);
	return st;
}

bool platform_sound_source_is_playing(long source_index)
{
	short st = platform_sound_source_get_state(source_index);
	return st == _sound_source_playing || st == _sound_source_full;
}

real platform_sound_source_get_bend(long source_index, e_sound_sample_rate reference_sample_rate)
{
	if (!g_audio.initialized || source_index < 0 || source_index >= k_max_sources) return 1.0f;
	EnterCriticalSection(&g_audio.lock);
	s_native_sound_source const &src = g_audio.sources[source_index];
	float pitch_ratio = powf(2.0f, oh2_clamp_pitch_cents_xbox(src.props.pitch_in_cents) / 1200.0f);
	float src_hz = (float)(src.source_rate_hz ? src.source_rate_hz : sample_rate_enum_to_hz(src.props.sample_rate));
	float ref_hz = (float)sample_rate_enum_to_hz(reference_sample_rate);
	LeaveCriticalSection(&g_audio.lock);
	return clamp_f(pitch_ratio * (src_hz / (ref_hz > 0.0f ? ref_hz : 44100.0f)), 0.125f, 4.0f);
}

void platform_sound_set_global_mixes(s_sound_surround_mix_definition const *, s_sound_surround_mix_definition const *, s_sound_global_mix_configuration const *) {}
void platform_sound_set_global_playback_parameters(s_platform_sound_global_effect_submit_parameters const *) {}
void platform_sound_set_low_frequency_effect_input(s_platform_sound_low_frequency_output_definition const *) {}

void platform_sound_source_initialize_properties(long source_index, s_platform_sound_source_properties const *source_properties, s_platform_sound_playback_submit_parameters const *)
{
	if (!g_audio.lock_init || !source_properties || source_index < 0 || source_index >= k_max_sources) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.sources[source_index].props = *source_properties;
	g_audio.props_inited++;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_source_update_properties(long source_index, s_platform_sound_source_properties const *source_properties, s_platform_sound_playback_submit_parameters const *, bool)
{
	if (!g_audio.lock_init || !source_properties || source_index < 0 || source_index >= k_max_sources) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.sources[source_index].props = *source_properties;
	g_audio.props_inited++;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_listener_set_properties(platform_sound_listener_properties const *properties)
{
	if (!g_audio.lock_init || !properties) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.listener = *properties;
	if (properties->reverb_count > 0 && properties->reverbs != NULL)
	{
		sound_environment const *best_env = NULL;
		float best_gain = 0.0f;
		long rc = properties->reverb_count;
		if (rc > 8) rc = 8;
		for (long i = 0; i < rc; i++)
		{
			s_platform_sound_listener_reverb const &lr = properties->reverbs[i];
			if (lr.reverb_settings && lr.gain > best_gain)
			{
				best_gain = lr.gain;
				best_env = lr.reverb_settings;
			}
		}
		if (best_env && best_gain > 0.001f)
		{
			oh2_reverb_params rp = {};
			float g_clamped = clamp_f(best_gain, 0.001f, 1.0f);
			float g_db = 20.0f * log10f(g_clamped);
			rp.room_intensity_db = best_env->room_intensity_db.to_real() + g_db;
			rp.enabled = g_audio.reverb_supermix_enabled && (rp.room_intensity_db > -90.0f);
			rp.room_intensity_hf_db = best_env->room_intensity_hf_db.to_real();
			rp.decay_time_sec = best_env->decay_time;
			rp.decay_hf_ratio = best_env->decay_hf_ratio;
			rp.reflections_intensity_db = best_env->reflections_intensity_db.to_real();
			rp.reflections_delay_sec = best_env->reflections_delay;
			rp.reverb_intensity_db = best_env->reverb_intensity_db.to_real();
			rp.reverb_delay_sec = best_env->reverb_delay;
			rp.diffusion = best_env->diffusion;
			rp.density = best_env->density;
			g_audio.reverb.set_params(rp);
			g_audio.reverb_updates++;
		}
		else
		{
			g_audio.reverb.set_enabled(false);
		}
	}
	LeaveCriticalSection(&g_audio.lock);
}

short dsound_xbox_allocate_effect_voice(e_dsound_mixbin, unsigned long) { return NONE; }
bool platform_sound_voice_is_idle_async(long) { return true; }

void platform_sound_voice_update_properties(long voice_index, s_platform_sound_voice_update_definition const *update_properties)
{
	if (!g_audio.lock_init || !update_properties || voice_index < 0 || voice_index >= k_max_voices) return;
	EnterCriticalSection(&g_audio.lock);
	s_native_sound_voice &v = g_audio.in_scene ? g_audio.staged_voices[voice_index] : g_audio.voices[voice_index];
	v.valid = true;
	v.position = update_properties->position;
	v.occlusion = update_properties->occlusion;
	v.obstruction = update_properties->obstruction;
	v.reverb_gain_db = update_properties->reverb_gain_db;
	if (g_audio.in_scene) g_audio.voice_dirty[voice_index] = true;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_voice_initialize_properties(long voice_index)
{
	if (!g_audio.lock_init || voice_index < 0 || voice_index >= k_max_voices) return;
	EnterCriticalSection(&g_audio.lock);
	s_native_sound_voice &v = g_audio.voices[voice_index];
	memset(&v, 0, sizeof(v));
	v.valid = true;
	g_audio.staged_voices[voice_index] = v;
	g_audio.voice_dirty[voice_index] = false;
	LeaveCriticalSection(&g_audio.lock);
}

void platform_sound_set_global_environment_parameters(s_sound_global_environment_parameters const *) {}
void dsound_error_internal(long, char *) {}
void platform_sound_debug_render(void) {}
IDirectSound *dsound_get(void) { return NULL; }
bool platform_sound_surround_sound_enabled(void) { return false; }

struct _DSEFFECTIMAGEDESC *platform_sound_xbox_get_effect_image(void) { return NULL; }
void platform_sound_build_global_playback_submit_parameters(long, struct s_platform_sound_effect_input_parameters const *, struct s_platform_sound_global_effect_submit_parameters *) {}
void platform_sound_build_low_frequency_output(long, long, struct s_platform_sound_low_frequency_output_definition *) {}
void platform_sound_build_playback_submit_parameters(long, long, struct s_platform_sound_effect_input_parameters const *, struct s_platform_sound_playback_submit_parameters *) {}
void platform_sound_postprocess_sound_impulse_definition(long, struct s_sound_impulse_definition *) {}
void platform_sound_reset_dsp_image(void) {}
void platform_sound_set_dsp_image_protection(bool) {}

void port_audio_bink_push_pcm(int16_t const *stereo_pcm, uint32_t frame_count)
{
	if (!g_audio.lock_init || !stereo_pcm || frame_count == 0) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.bink_pcm.push(stereo_pcm, frame_count);
	LeaveCriticalSection(&g_audio.lock);
}

void port_audio_bink_clear(void)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.bink_pcm.clear();
	LeaveCriticalSection(&g_audio.lock);
}

void port_audio_bink_set_volume(float left, float right)
{
	if (!g_audio.lock_init) return;
	EnterCriticalSection(&g_audio.lock);
	g_audio.bink_vol_l = clamp_f(left, 0.0f, 1.0f);
	g_audio.bink_vol_r = clamp_f(right, 0.0f, 1.0f);
	LeaveCriticalSection(&g_audio.lock);
}
