#ifndef __OPENH2_BINK1_DECODER_H__
#define __OPENH2_BINK1_DECODER_H__
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <vector>
#include <string>

/* Clean-room Bink1 (BIKb..k / BIKi) container parser, pixel conversion helpers,
 * and fixed-capacity stereo PCM16 ring buffer.
 *
 * Frame decoding is intentionally handled out-of-process via an optional external
 * ffmpeg.exe pipe (LGPL-compliant, no GPL/LGPL source copied and no guessed
 * proprietary VLC/quantization tables).
 */

struct oh2_bink_audio_track_info
{
	uint32_t max_packet_size;
	uint16_t sample_rate;
	uint16_t flags;
	uint32_t track_id;
	bool stereo;
	bool is_dct;
};

struct oh2_bink_frame_entry
{
	uint32_t offset;
	uint32_t size;
	bool is_keyframe;
};

struct oh2_bink_header
{
	char magic[4];
	uint32_t file_size_field;
	uint32_t num_frames;
	uint32_t max_frame_size;
	uint32_t width;
	uint32_t height;
	uint32_t fps_num;
	uint32_t fps_den;
	uint32_t video_flags;
	uint32_t num_audio_tracks;
	bool has_alpha;
};

class oh2_bink_pcm_ring
{
public:
	enum { k_capacity_frames = 65536u };

	oh2_bink_pcm_ring();

	void clear();
	uint32_t available_frames() const { return m_count; }
	uint32_t push(int16_t const *stereo_pcm, uint32_t frame_count);
	uint32_t pop_mix_add(float *mix_l, float *mix_r, uint32_t frame_count, float vol_l, float vol_r);

private:
	int16_t m_buf[k_capacity_frames * 2u];
	uint32_t m_read;
	uint32_t m_write;
	uint32_t m_count;
};

class oh2_bink1_decoder
{
public:
	oh2_bink1_decoder();
	~oh2_bink1_decoder();

	static bool parse_header_from_memory(
		uint8_t const *data,
		size_t size,
		oh2_bink_header *out_hdr,
		std::vector<oh2_bink_audio_track_info> *out_tracks,
		std::vector<oh2_bink_frame_entry> *out_frames,
		std::string *out_err);

	bool open_file(char const *host_path, std::string *out_err = NULL);
	void close();

	bool is_open() const { return m_open; }
	oh2_bink_header const &get_header() const { return m_hdr; }
	std::vector<oh2_bink_audio_track_info> const &get_tracks() const { return m_tracks; }
	std::vector<oh2_bink_frame_entry> const &get_frames() const { return m_frames; }
	uint32_t get_audio_sample_rate() const;
	uint32_t get_audio_channels() const;

	static void yuv_to_rgb(uint8_t y, uint8_t u, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b);
	static bool copy_bgra_frame(
		uint8_t const *src_bgra,
		uint32_t src_w,
		uint32_t src_h,
		uint8_t *dst,
		int32_t dst_pitch,
		uint32_t dst_height,
		uint32_t dst_x,
		uint32_t dst_y,
		bool dst_is_bgra);

private:
	bool m_open;
	oh2_bink_header m_hdr;
	std::vector<oh2_bink_audio_track_info> m_tracks;
	std::vector<oh2_bink_frame_entry> m_frames;
};

#endif // __OPENH2_BINK1_DECODER_H__
