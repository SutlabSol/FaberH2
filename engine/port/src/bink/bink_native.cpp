#include "bink/bink_sdk.h"
#include "bink1_decoder.h"
#include "port/port_runtime.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <vector>

/* Clean-room Bink1 playback bridge:
 *  - Validates .bik container strictly with oh2_bink1_decoder.
 *  - Optionally launches an external ffmpeg.exe out-of-process pipe (LGPL-clean,
 *    no GPL/LGPL source copied, works with 64-bit ffmpeg.exe from 32-bit openh2.exe).
 *  - If ffmpeg.exe is not found next to openh2.exe or on PATH, skips movies cleanly
 *    with an actionable log message (zero garbled frames, zero crashes).
 */

struct oh2_pipe_proc
{
	HANDLE proc;
	HANDLE thread;
	HANDLE stdout_read;
};

struct oh2_bink_instance
{
	BINK pub;
	oh2_bink_header hdr;
	oh2_pipe_proc video_pipe;
	oh2_pipe_proc audio_pipe;
	std::vector<uint8_t> frame_bgra;
	std::vector<int16_t> audio_chunk;
	uint32_t cur_frame;
	uint32_t frames_played;
	uint32_t audio_frames_per_video;
	LARGE_INTEGER qpc_freq;
	LARGE_INTEGER next_frame_qpc;
	double frame_period_sec;
	bool has_audio;
	bool video_eof;
};

static oh2_bink_instance *from_hbink(HBINK bnk)
{
	return reinterpret_cast<oh2_bink_instance *>(bnk);
}

static bool file_exists_regular(char const *path)
{
	if (!path || !path[0]) return false;
	DWORD attrs = GetFileAttributesA(path);
	return (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY));
}

static bool dir_exists(char const *path)
{
	if (!path || !path[0]) return false;
	DWORD attrs = GetFileAttributesA(path);
	return (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY));
}

static bool find_ffmpeg_exe(char *out_path, size_t out_size)
{
	if (!out_path || out_size == 0) return false;
	out_path[0] = '\0';

	/* 1. Explicit config.toml ffmpeg_path (must be local non-UNC ffmpeg.exe or dir containing it) */
	port_config const *cfg = port_get_config();
	if (cfg && cfg->ffmpeg_path[0])
	{
		char const *cp = cfg->ffmpeg_path;
		bool is_unc = (cp[0] == '\\' && cp[1] == '\\') || (cp[0] == '/' && cp[1] == '/');
		if (!is_unc && file_exists_regular(cp))
		{
			char const *base = strrchr(cp, '\\');
			char const *base2 = strrchr(cp, '/');
			if (base2 > base) base = base2;
			base = base ? (base + 1) : cp;
			if (_stricmp(base, "ffmpeg.exe") == 0)
			{
				_snprintf_s(out_path, out_size, _TRUNCATE, "%s", cp);
				return true;
			}
		}
		if (!is_unc && dir_exists(cp))
		{
			_snprintf_s(out_path, out_size, _TRUNCATE, "%s\\ffmpeg.exe", cp);
			if (file_exists_regular(out_path)) return true;
			out_path[0] = '\0';
		}
	}

	/* 2-3. <exe_dir>\ffmpeg.exe, <exe_dir>\tools\ffmpeg.exe (NEVER search game_data\) */
	char exe_path[MAX_PATH] = "";
	DWORD n = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
	if (n > 0 && n < MAX_PATH)
	{
		char *slash = strrchr(exe_path, '\\');
		if (!slash) slash = strrchr(exe_path, '/');
		if (slash)
		{
			slash[1] = '\0';
			static char const *const k_rel_candidates[] = {
				"ffmpeg.exe",
				"tools\\ffmpeg.exe"
			};
			for (size_t i = 0; i < sizeof(k_rel_candidates) / sizeof(k_rel_candidates[0]); i++)
			{
				_snprintf_s(out_path, out_size, _TRUNCATE, "%s%s", exe_path, k_rel_candidates[i]);
				if (file_exists_regular(out_path)) return true;
			}
		}
	}

	/* 4. System PATH only (never CWD) */
	out_path[0] = '\0';
	char sys_path[8192] = "";
	DWORD plen = GetEnvironmentVariableA("PATH", sys_path, (DWORD)sizeof(sys_path));
	if (plen > 0 && plen < sizeof(sys_path))
	{
		DWORD found = SearchPathA(sys_path, "ffmpeg.exe", NULL, (DWORD)out_size, out_path, NULL);
		if (found > 0 && found < out_size) return true;
	}

	/* 6. Common Windows install locations */
	char env_buf[MAX_PATH] = "";
	DWORD env_len = GetEnvironmentVariableA("LOCALAPPDATA", env_buf, MAX_PATH);
	if (env_len > 0 && env_len < MAX_PATH)
	{
		_snprintf_s(out_path, out_size, _TRUNCATE, "%s\\Microsoft\\WinGet\\Links\\ffmpeg.exe", env_buf);
		if (file_exists_regular(out_path)) return true;
	}
	if (file_exists_regular("C:\\ffmpeg\\bin\\ffmpeg.exe"))
	{
		_snprintf_s(out_path, out_size, _TRUNCATE, "C:\\ffmpeg\\bin\\ffmpeg.exe");
		return true;
	}
	env_len = GetEnvironmentVariableA("ProgramFiles", env_buf, MAX_PATH);
	if (env_len > 0 && env_len < MAX_PATH)
	{
		_snprintf_s(out_path, out_size, _TRUNCATE, "%s\\ffmpeg\\bin\\ffmpeg.exe", env_buf);
		if (file_exists_regular(out_path)) return true;
	}

	out_path[0] = '\0';
	return false;
}

static void close_pipe_proc(oh2_pipe_proc &pp)
{
	if (pp.stdout_read)
	{
		CloseHandle(pp.stdout_read);
		pp.stdout_read = NULL;
	}
	if (pp.proc)
	{
		if (WaitForSingleObject(pp.proc, 200) == WAIT_TIMEOUT)
		{
			TerminateProcess(pp.proc, 0);
			WaitForSingleObject(pp.proc, 500);
		}
		CloseHandle(pp.proc);
		pp.proc = NULL;
	}
	if (pp.thread)
	{
		CloseHandle(pp.thread);
		pp.thread = NULL;
	}
}

static void append_win32_quoted(std::string &out, char const *s)
{
	out.push_back('"');
	size_t bs = 0;
	for (size_t i = 0; s && s[i]; i++)
	{
		char c = s[i];
		if (c == '\r' || c == '\n') continue;
		if (c == '\\') bs++;
		else if (c == '"') { out.append(bs * 2 + 1, '\\'); out.push_back('"'); bs = 0; }
		else { if (bs > 0) out.append(bs, '\\'); out.push_back(c); bs = 0; }
	}
	if (bs > 0) out.append(bs * 2, '\\');
	out.push_back('"');
}

static bool spawn_pipe_proc(char const *app_path, char const *cmd_line, oh2_pipe_proc &out_pp)
{
	memset(&out_pp, 0, sizeof(out_pp));
	SECURITY_ATTRIBUTES sa = {};
	sa.nLength = sizeof(sa);
	sa.bInheritHandle = TRUE;

	HANDLE rd = NULL, wr = NULL;
	if (!CreatePipe(&rd, &wr, &sa, 1 << 18)) return false;
	SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

	HANDLE nul_in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	HANDLE nul_err = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

	STARTUPINFOA si = {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	si.hStdInput = (nul_in != INVALID_HANDLE_VALUE) ? nul_in : NULL;
	si.hStdOutput = wr;
	si.hStdError = (nul_err != INVALID_HANDLE_VALUE) ? nul_err : NULL;

	PROCESS_INFORMATION pi = {};
	char mutable_cmd[2048];
	if (_snprintf_s(mutable_cmd, sizeof(mutable_cmd), _TRUNCATE, "%s", cmd_line) < 0)
	{
		CloseHandle(rd);
		CloseHandle(wr);
		if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);
		if (nul_err != INVALID_HANDLE_VALUE) CloseHandle(nul_err);
		return false;
	}

	BOOL ok = CreateProcessA(app_path, mutable_cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
	CloseHandle(wr);
	if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);
	if (nul_err != INVALID_HANDLE_VALUE) CloseHandle(nul_err);

	if (!ok)
	{
		CloseHandle(rd);
		return false;
	}

	out_pp.proc = pi.hProcess;
	out_pp.thread = pi.hThread;
	out_pp.stdout_read = rd;
	return true;
}

static size_t read_exact_pipe(HANDLE h, void *buf, size_t total_bytes)
{
	if (!h || !buf || total_bytes == 0) return 0;
	uint8_t *p = (uint8_t *)buf;
	size_t got = 0;
	while (got < total_bytes)
	{
		DWORD want = (DWORD)((total_bytes - got > 65536u) ? 65536u : (total_bytes - got));
		DWORD read_now = 0;
		if (!ReadFile(h, p + got, want, &read_now, NULL) || read_now == 0)
			break;
		got += read_now;
	}
	return got;
}

RADEXPFUNC HBINK RADEXPLINK BinkOpen(char const *name, U32)
{
	if (!name || !name[0]) return 0;

	char host_path[512] = "";
	if (!port_translate_path(name, host_path, sizeof(host_path), NULL))
	{
		return 0;
	}

	oh2_bink1_decoder parser;
	std::string err;
	if (!parser.open_file(host_path, &err))
	{
		port_log("bink: failed to parse '%s' (%s)", host_path, err.c_str());
		return 0;
	}

	oh2_bink_header hdr = parser.get_header();
	char ffmpeg_path[MAX_PATH] = "";
	if (!find_ffmpeg_exe(ffmpeg_path, sizeof(ffmpeg_path)))
	{
		port_log("bink: '%s' (%ux%u, %u frames, %u/%u fps, %.4s) — external ffmpeg.exe not found (set [content] ffmpeg_path in config.toml, place next to openh2.exe, or add to PATH); skipping movie cleanly",
			host_path, hdr.width, hdr.height, hdr.num_frames, hdr.fps_num, hdr.fps_den, hdr.magic);
		return 0;
	}

	oh2_bink_instance *inst = new oh2_bink_instance();
	memset(&inst->pub, 0, sizeof(inst->pub));
	memset(&inst->video_pipe, 0, sizeof(inst->video_pipe));
	memset(&inst->audio_pipe, 0, sizeof(inst->audio_pipe));
	inst->hdr = hdr;
	inst->cur_frame = 0;
	inst->frames_played = 0;
	inst->has_audio = (hdr.num_audio_tracks > 0);
	inst->video_eof = false;
	inst->frame_bgra.assign((size_t)hdr.width * (size_t)hdr.height * 4u, 0);

	std::string file_uri = std::string("file:") + host_path;
	std::string vcmd;
	append_win32_quoted(vcmd, ffmpeg_path);
	vcmd += " -v error -nostdin -protocol_whitelist file -i ";
	append_win32_quoted(vcmd, file_uri.c_str());
	vcmd += " -f rawvideo -pix_fmt bgra -";
	if (!spawn_pipe_proc(ffmpeg_path, vcmd.c_str(), inst->video_pipe))
	{
		port_log("bink: failed to launch ffmpeg video pipe for '%s'", host_path);
		delete inst;
		return 0;
	}

	if (inst->has_audio)
	{
		std::string acmd;
		append_win32_quoted(acmd, ffmpeg_path);
		acmd += " -v error -nostdin -protocol_whitelist file -i ";
		append_win32_quoted(acmd, file_uri.c_str());
		acmd += " -vn -f s16le -ac 2 -ar 44100 -";
		if (!spawn_pipe_proc(ffmpeg_path, acmd.c_str(), inst->audio_pipe))
		{
			inst->has_audio = false;
		}
	}

	inst->frame_period_sec = (hdr.fps_num > 0) ? ((double)hdr.fps_den / (double)hdr.fps_num) : (1.0 / 29.97);
	if (!(inst->frame_period_sec >= (1.0 / 240.0) && inst->frame_period_sec <= 1.0))
		inst->frame_period_sec = (1.0 / 29.97);
	inst->audio_frames_per_video = (uint32_t)(44100.0 * inst->frame_period_sec + 0.5);
	if (inst->audio_frames_per_video == 0) inst->audio_frames_per_video = 1471u;
	if (inst->audio_frames_per_video > 44100u) inst->audio_frames_per_video = 44100u;
	inst->audio_chunk.resize((size_t)inst->audio_frames_per_video * 2u);

	inst->pub.Width = hdr.width;
	inst->pub.Height = hdr.height;
	inst->pub.Frames = hdr.num_frames;
	inst->pub.FrameNum = 1;
	inst->pub.LastFrameNum = 0;
	inst->pub.FrameRate = hdr.fps_num;
	inst->pub.FrameRateDiv = hdr.fps_den;

	QueryPerformanceFrequency(&inst->qpc_freq);
	QueryPerformanceCounter(&inst->next_frame_qpc);
	port_audio_bink_clear();

	port_log("bink: playing '%s' (%ux%u, %u frames, %u/%u fps) via '%s'",
		host_path, hdr.width, hdr.height, hdr.num_frames, hdr.fps_num, hdr.fps_den, ffmpeg_path);
	return reinterpret_cast<HBINK>(inst);
}

RADEXPFUNC void RADEXPLINK BinkClose(HBINK bnk)
{
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst) return;
	port_audio_bink_clear();
	close_pipe_proc(inst->audio_pipe);
	close_pipe_proc(inst->video_pipe);
	delete inst;
}

RADEXPFUNC S32 RADEXPLINK BinkDoFrame(HBINK bnk)
{
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst) return 0;

	inst->pub.LastFrameNum = inst->pub.FrameNum;
	size_t frame_bytes = inst->frame_bgra.size();
	size_t got = read_exact_pipe(inst->video_pipe.stdout_read, inst->frame_bgra.data(), frame_bytes);
	if (got < frame_bytes)
	{
		inst->video_eof = true;
	}
	if (inst->has_audio && inst->audio_pipe.stdout_read)
	{
		size_t abytes = inst->audio_chunk.size() * sizeof(int16_t);
		size_t agot = read_exact_pipe(inst->audio_pipe.stdout_read, inst->audio_chunk.data(), abytes);
		uint32_t aframes = (uint32_t)(agot / (2u * sizeof(int16_t)));
		if (aframes > 0)
		{
			port_audio_bink_push_pcm(inst->audio_chunk.data(), aframes);
		}
	}
	inst->frames_played++;

	if (inst->qpc_freq.QuadPart > 0)
	{
		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		LONGLONG period_ticks = (LONGLONG)(inst->frame_period_sec * (double)inst->qpc_freq.QuadPart);
		inst->next_frame_qpc.QuadPart = now.QuadPart + period_ticks;
	}
	return 0;
}

RADEXPFUNC void RADEXPLINK BinkNextFrame(HBINK bnk)
{
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst) return;
	inst->cur_frame++;
	if (inst->cur_frame >= inst->hdr.num_frames || inst->video_eof)
	{
		inst->pub.FrameNum = inst->hdr.num_frames;
	}
	else
	{
		inst->pub.FrameNum = inst->cur_frame + 1u;
	}
}

RADEXPFUNC S32 RADEXPLINK BinkWait(HBINK bnk)
{
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst || inst->qpc_freq.QuadPart <= 0) return 0;
	LARGE_INTEGER now = {};
	QueryPerformanceCounter(&now);
	if (now.QuadPart < inst->next_frame_qpc.QuadPart)
	{
		double rem_ms = (double)(inst->next_frame_qpc.QuadPart - now.QuadPart) * 1000.0 / (double)inst->qpc_freq.QuadPart;
		if (rem_ms > 1.5)
		{
			Sleep(1);
		}
		return 1;
	}
	return 0;
}

RADEXPFUNC S32 RADEXPLINK BinkCopyToBuffer(HBINK bnk, void *dest, S32 destpitch, U32 destheight, U32 destx, U32 desty, U32 flags)
{
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst || !dest) return 0;
	U32 fmt = flags & 0x0Fu;
	bool dst_is_bgra = (fmt == BINKSURFACE32 || fmt == BINKSURFACE32A || fmt == 0);
	return oh2_bink1_decoder::copy_bgra_frame(
		inst->frame_bgra.data(),
		inst->hdr.width,
		inst->hdr.height,
		(uint8_t *)dest,
		destpitch,
		destheight,
		destx,
		desty,
		dst_is_bgra) ? 0 : 1;
}

RADEXPFUNC void RADEXPLINK BinkGetSummary(HBINK bnk, BINKSUMMARY *sum)
{
	if (!sum) return;
	memset(sum, 0, sizeof(*sum));
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst) return;
	sum->Width = inst->hdr.width;
	sum->Height = inst->hdr.height;
	sum->FileFrameRate = inst->hdr.fps_num;
	sum->FileFrameRateDiv = inst->hdr.fps_den;
	sum->FrameRate = inst->hdr.fps_num;
	sum->FrameRateDiv = inst->hdr.fps_den;
	sum->TotalFrames = inst->hdr.num_frames;
	sum->TotalPlayedFrames = inst->frames_played;
}

RADEXPFUNC void RADEXPLINK BinkGetRealtime(HBINK bnk, BINKREALTIME *run, U32)
{
	if (!run) return;
	memset(run, 0, sizeof(*run));
	oh2_bink_instance *inst = from_hbink(bnk);
	if (!inst) return;
	run->FrameNum = inst->pub.FrameNum;
	run->FrameRate = inst->hdr.fps_num;
	run->FrameRateDiv = inst->hdr.fps_den;
	run->Frames = inst->frames_played ? inst->frames_played : 1u;
}

RADEXPFUNC void RADEXPLINK BinkSetMemory(BINKMEMALLOC, BINKMEMFREE) {}
RADEXPFUNC void RADEXPLINK BinkSetSoundTrack(U32, U32 *) {}
RADEXPFUNC void RADEXPLINK BinkSetMixBins(HBINK, U32, U32 *, U32) {}
RADEXPFUNC void RADEXPLINK BinkSetMixBinVolumes(HBINK, U32, U32 *, S32 *volumes, U32 total)
{
	if (!volumes || total == 0) return;
	float vl = (float)volumes[0] / 32768.0f;
	float vr = (total >= 2) ? ((float)volumes[1] / 32768.0f) : vl;
	if (vl < 0.0f) vl = 0.0f; if (vl > 1.0f) vl = 1.0f;
	if (vr < 0.0f) vr = 0.0f; if (vr > 1.0f) vr = 1.0f;
	port_audio_bink_set_volume(vl, vr);
}
RADEXPFUNC S32 RADEXPLINK BinkSetSoundSystem(BINKSNDSYSOPEN, U32) { return 1; }
RADEXPFUNC BINKSNDOPEN RADEXPLINK BinkOpenDirectSound(U32) { return 0; }
