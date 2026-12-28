#include "bink1_decoder.h"

#include <stdio.h>
#include <string.h>
#include <algorithm>

static inline uint32_t read_u32_le(uint8_t const *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t read_u16_le(uint8_t const *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint8_t clamp_u8(int v)
{
	return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/* ---------- oh2_bink_pcm_ring */

oh2_bink_pcm_ring::oh2_bink_pcm_ring() :
	m_read(0),
	m_write(0),
	m_count(0)
{
	memset(m_buf, 0, sizeof(m_buf));
}

void oh2_bink_pcm_ring::clear()
{
	m_read = 0;
	m_write = 0;
	m_count = 0;
}

uint32_t oh2_bink_pcm_ring::push(int16_t const *stereo_pcm, uint32_t frame_count)
{
	if (!stereo_pcm || frame_count == 0) return 0u;
	uint32_t free_frames = k_capacity_frames - m_count;
	uint32_t to_write = (frame_count <= free_frames) ? frame_count : free_frames;
	for (uint32_t i = 0; i < to_write; i++)
	{
		m_buf[m_write * 2u + 0u] = stereo_pcm[i * 2u + 0u];
		m_buf[m_write * 2u + 1u] = stereo_pcm[i * 2u + 1u];
		m_write++;
		if (m_write >= k_capacity_frames) m_write = 0u;
	}
	m_count += to_write;
	return to_write;
}

uint32_t oh2_bink_pcm_ring::pop_mix_add(float *mix_l, float *mix_r, uint32_t frame_count, float vol_l, float vol_r)
{
	if (!mix_l || !mix_r || frame_count == 0 || m_count == 0) return 0u;
	uint32_t to_read = (frame_count <= m_count) ? frame_count : m_count;
	float const inv_s16 = 1.0f / 32768.0f;
	float gl = vol_l * inv_s16;
	float gr = vol_r * inv_s16;
	for (uint32_t i = 0; i < to_read; i++)
	{
		mix_l[i] += (float)m_buf[m_read * 2u + 0u] * gl;
		mix_r[i] += (float)m_buf[m_read * 2u + 1u] * gr;
		m_read++;
		if (m_read >= k_capacity_frames) m_read = 0u;
	}
	m_count -= to_read;
	return to_read;
}

/* ---------- oh2_bink1_decoder */

oh2_bink1_decoder::oh2_bink1_decoder() :
	m_open(false)
{
	memset(&m_hdr, 0, sizeof(m_hdr));
}

oh2_bink1_decoder::~oh2_bink1_decoder()
{
	close();
}

void oh2_bink1_decoder::close()
{
	m_open = false;
	m_tracks.clear();
	m_frames.clear();
	memset(&m_hdr, 0, sizeof(m_hdr));
}

void oh2_bink1_decoder::yuv_to_rgb(uint8_t y, uint8_t u, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
	int c = (int)y - 16;
	int d = (int)u - 128;
	int e = (int)v - 128;
	if (c < 0) c = 0;
	int rr = (298 * c + 409 * e + 128) >> 8;
	int gg = (298 * c - 100 * d - 208 * e + 128) >> 8;
	int bb = (298 * c + 516 * d + 128) >> 8;
	if (r) *r = clamp_u8(rr);
	if (g) *g = clamp_u8(gg);
	if (b) *b = clamp_u8(bb);
}

bool oh2_bink1_decoder::copy_bgra_frame(
	uint8_t const *src_bgra,
	uint32_t src_w,
	uint32_t src_h,
	uint8_t *dst,
	int32_t dst_pitch,
	uint32_t dst_height,
	uint32_t dst_x,
	uint32_t dst_y,
	bool dst_is_bgra)
{
	if (!src_bgra || !dst || src_w == 0 || src_h == 0 || dst_pitch == 0 || dst_pitch == INT32_MIN) return false;
	if (dst_y >= dst_height) return false;
	uint32_t copy_h = std::min<uint32_t>(src_h, dst_height - dst_y);
	uint64_t row_bytes = (dst_pitch > 0) ? (uint64_t)(uint32_t)dst_pitch : (uint64_t)(-(int64_t)dst_pitch);
	uint64_t x_off = (uint64_t)dst_x * 4ULL;
	uint32_t dst_max_w = (x_off < row_bytes) ? (uint32_t)((row_bytes - x_off) / 4ULL) : 0u;
	uint32_t copy_w = std::min<uint32_t>(src_w, dst_max_w);
	if (copy_w == 0 || copy_h == 0) return false;

	for (uint32_t y = 0; y < copy_h; y++)
	{
		uint8_t const *s = src_bgra + (size_t)y * src_w * 4u;
		uint8_t *d = dst + (ptrdiff_t)(dst_y + y) * dst_pitch + (ptrdiff_t)dst_x * 4;
		if (dst_is_bgra)
		{
			for (uint32_t x = 0; x < copy_w; x++)
			{
				d[x * 4u + 0u] = s[x * 4u + 0u];
				d[x * 4u + 1u] = s[x * 4u + 1u];
				d[x * 4u + 2u] = s[x * 4u + 2u];
				d[x * 4u + 3u] = 255u;
			}
		}
		else
		{
			for (uint32_t x = 0; x < copy_w; x++)
			{
				d[x * 4u + 0u] = s[x * 4u + 2u];
				d[x * 4u + 1u] = s[x * 4u + 1u];
				d[x * 4u + 2u] = s[x * 4u + 0u];
				d[x * 4u + 3u] = 255u;
			}
		}
	}
	return true;
}

bool oh2_bink1_decoder::parse_header_from_memory(
	uint8_t const *data,
	size_t size,
	oh2_bink_header *out_hdr,
	std::vector<oh2_bink_audio_track_info> *out_tracks,
	std::vector<oh2_bink_frame_entry> *out_frames,
	std::string *out_err)
{
	if (!data || size < 44)
	{
		if (out_err) *out_err = "file too small for Bink1 header";
		return false;
	}
	if (data[0] != 'B' || data[1] != 'I' || data[2] != 'K' || data[3] < 'b' || data[3] > 'k')
	{
		if (out_err) *out_err = "invalid Bink1 magic";
		return false;
	}

	oh2_bink_header hdr = {};
	memcpy(hdr.magic, data, 4);
	hdr.file_size_field = read_u32_le(data + 4);
	hdr.num_frames = read_u32_le(data + 8);
	hdr.max_frame_size = read_u32_le(data + 12);
	hdr.width = read_u32_le(data + 20);
	hdr.height = read_u32_le(data + 24);
	hdr.fps_num = read_u32_le(data + 28);
	hdr.fps_den = read_u32_le(data + 32);
	hdr.video_flags = read_u32_le(data + 36);
	hdr.num_audio_tracks = read_u32_le(data + 40);
	hdr.has_alpha = (hdr.video_flags & 0x00100000u) != 0;

	if (hdr.num_frames == 0 || hdr.num_frames > 1000000u)
	{
		if (out_err) *out_err = "invalid frame count";
		return false;
	}
	if (hdr.width == 0 || hdr.height == 0 || hdr.width > 4096u || hdr.height > 4096u)
	{
		if (out_err) *out_err = "invalid dimensions";
		return false;
	}
	if (hdr.fps_den == 0) hdr.fps_den = 1;
	if (hdr.fps_num == 0) hdr.fps_num = 30;
	if (hdr.num_audio_tracks > 32u)
	{
		if (out_err) *out_err = "too many audio tracks";
		return false;
	}

	size_t hdr_size = 44u + (size_t)hdr.num_audio_tracks * 12u + (size_t)(hdr.num_frames + 1u) * 4u;
	if (size < hdr_size)
	{
		if (out_err) *out_err = "truncated Bink1 track/frame table";
		return false;
	}

	if (out_tracks)
	{
		out_tracks->clear();
		out_tracks->reserve(hdr.num_audio_tracks);
		for (uint32_t t = 0; t < hdr.num_audio_tracks; t++)
		{
			oh2_bink_audio_track_info ti = {};
			ti.max_packet_size = read_u32_le(data + 44u + 4u * t);
			uint32_t sr_flags_off = 44u + 4u * hdr.num_audio_tracks + 4u * t;
			ti.sample_rate = read_u16_le(data + sr_flags_off);
			ti.flags = read_u16_le(data + sr_flags_off + 2u);
			ti.track_id = read_u32_le(data + 44u + 8u * hdr.num_audio_tracks + 4u * t);
			ti.stereo = (ti.flags & 0x2000u) != 0;
			ti.is_dct = (ti.flags & 0x1000u) != 0;
			out_tracks->push_back(ti);
		}
	}

	if (out_frames)
	{
		out_frames->clear();
		out_frames->reserve(hdr.num_frames);
		size_t ft_off = 44u + 12u * (size_t)hdr.num_audio_tracks;
		uint32_t prev_raw = read_u32_le(data + ft_off);
		for (uint32_t i = 0; i < hdr.num_frames; i++)
		{
			uint32_t next_raw = read_u32_le(data + ft_off + 4u * (i + 1u));
			uint32_t off = prev_raw & ~1u;
			uint32_t next_off = next_raw & ~1u;
			if (off < hdr_size || next_off < off)
			{
				if (out_err) *out_err = "invalid frame offset in table";
				return false;
			}
			oh2_bink_frame_entry fe = {};
			fe.offset = off;
			fe.size = next_off - off;
			fe.is_keyframe = (prev_raw & 1u) != 0;
			out_frames->push_back(fe);
			prev_raw = next_raw;
		}
	}

	if (out_hdr) *out_hdr = hdr;
	return true;
}

bool oh2_bink1_decoder::open_file(char const *host_path, std::string *out_err)
{
	close();
	if (!host_path || !host_path[0])
	{
		if (out_err) *out_err = "empty path";
		return false;
	}
	FILE *fp = fopen(host_path, "rb");
	if (!fp)
	{
		if (out_err) *out_err = "failed to open file";
		return false;
	}
	fseek(fp, 0, SEEK_END);
	long fsize = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (fsize < 44)
	{
		fclose(fp);
		if (out_err) *out_err = "file too small";
		return false;
	}

	uint8_t fixed[44];
	if (fread(fixed, 1, 44, fp) != 44)
	{
		fclose(fp);
		if (out_err) *out_err = "failed reading header";
		return false;
	}
	uint32_t nf = read_u32_le(fixed + 8);
	uint32_t nt = read_u32_le(fixed + 40);
	if (nf == 0 || nf > 1000000u || nt > 32u)
	{
		fclose(fp);
		if (out_err) *out_err = "invalid header counts";
		return false;
	}
	size_t hdr_bytes = 44u + (size_t)nt * 12u + (size_t)(nf + 1u) * 4u;
	if (hdr_bytes > (size_t)fsize)
	{
		fclose(fp);
		if (out_err) *out_err = "truncated header table";
		return false;
	}

	std::vector<uint8_t> hdr_buf(hdr_bytes);
	memcpy(hdr_buf.data(), fixed, 44);
	if (hdr_bytes > 44 && fread(hdr_buf.data() + 44, 1, hdr_bytes - 44, fp) != hdr_bytes - 44)
	{
		fclose(fp);
		if (out_err) *out_err = "failed reading tables";
		return false;
	}
	fclose(fp);

	if (!parse_header_from_memory(hdr_buf.data(), hdr_buf.size(), &m_hdr, &m_tracks, &m_frames, out_err))
	{
		return false;
	}

	for (size_t i = 0; i < m_frames.size(); i++)
	{
		if ((size_t)m_frames[i].offset + (size_t)m_frames[i].size > (size_t)fsize)
		{
			close();
			if (out_err) *out_err = "frame extends past EOF";
			return false;
		}
	}

	m_open = true;
	return true;
}

uint32_t oh2_bink1_decoder::get_audio_sample_rate() const
{
	return m_tracks.empty() ? 44100u : (uint32_t)(m_tracks[0].sample_rate ? m_tracks[0].sample_rate : 44100u);
}

uint32_t oh2_bink1_decoder::get_audio_channels() const
{
	return m_tracks.empty() ? 2u : (m_tracks[0].stereo ? 2u : 1u);
}
