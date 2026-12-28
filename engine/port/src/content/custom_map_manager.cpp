#include "custom_map_manager.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <atomic>
#include <ctype.h>
#include <mutex>
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>

namespace {

static const uint32_t k_h2_header_magic = 0x68656164u; /* 'head' */
static const uint32_t k_h2_footer_magic = 0x666F6F74u; /* 'foot' */
static const size_t   k_h2_header_size  = 2048u;

static const size_t k_off_header_sig    = 0x0000u;
static const size_t k_off_version       = 0x0004u;
static const size_t k_off_build_number  = 0x0120u;
static const size_t k_off_scenario_type = 0x0140u;
static const size_t k_off_checksum      = 0x0144u;
static const size_t k_off_name          = 0x0198u;
static const size_t k_off_footer_sig    = 0x07FCu;

static inline uint32_t read_le32(uint8_t const *p)
{
	return ((uint32_t)p[0]) |
		((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) |
		((uint32_t)p[3] << 24);
}

static inline int16_t read_le16s(uint8_t const *p)
{
	return (int16_t)(((uint16_t)p[0]) | ((uint16_t)p[1] << 8));
}

static void copy_sanitized(char *dst, size_t cap, uint8_t const *src, size_t src_len)
{
	if (!dst || cap == 0) return;
	size_t n = 0;
	for (size_t i = 0; i < src_len && n + 1 < cap; i++)
	{
		unsigned char c = src[i];
		if (c == 0) break;
		bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-';
		dst[n++] = ok ? (char)c : '_';
	}
	dst[n] = '\0';
}

static bool equals_ci(char const *a, char const *b)
{
	if (!a || !b) return false;
	while (*a && *b)
	{
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
		a++; b++;
	}
	return *a == '\0' && *b == '\0';
}

static uint64_t compute_fnv1a_file(char const *path, bool *out_ok)
{
	if (out_ok) *out_ok = false;
	if (!path || !path[0]) return 0;
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	uint64_t h = 14695981039346656037ULL;
	uint8_t buf[16384];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		for (size_t i = 0; i < n; i++)
		{
			h ^= (uint64_t)buf[i];
			h *= 1099511628211ULL;
		}
	}
	fclose(f);
	if (out_ok) *out_ok = true;
	return h;
}

static void scan_dir_for_maps(char const *dir, std::vector<std::string> *out_paths)
{
#ifdef _WIN32
	if (!dir || !dir[0] || !out_paths) return;
	char pattern[600];
	snprintf(pattern, sizeof(pattern), "%s\\*.map", dir);
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pattern, &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do
	{
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		char full[600];
		snprintf(full, sizeof(full), "%s\\%s", dir, fd.cFileName);
		out_paths->push_back(full);
	} while (FindNextFileA(h, &fd));
	FindClose(h);
#else
	(void)dir; (void)out_paths;
#endif
}

struct s_custom_map_mgr_state
{
	std::mutex mtx;
	char user_maps_dir[512] = "";
	char game_maps_dir[512] = "";
	std::vector<oh2_custom_map_entry> entries;
	std::atomic<bool> syncing{false};
	std::atomic<bool> cancel{false};
	std::thread worker;
};

static s_custom_map_mgr_state g_mgr;

static void join_worker_if_needed()
{
	if (g_mgr.worker.joinable())
	{
		g_mgr.worker.join();
	}
}

static std::string strip_map_key(char const *name)
{
	if (!name) return "";
	std::string s = name;
	size_t slash = s.find_last_of("\\/");
	if (slash != std::string::npos) s = s.substr(slash + 1);
	if (s.size() > 4)
	{
		std::string tail = s.substr(s.size() - 4);
		for (char &c : tail) c = (char)tolower((unsigned char)c);
		if (tail == ".map") s = s.substr(0, s.size() - 4);
	}
	return s;
}

} // namespace

bool oh2_custom_map_validate_file(char const *path, oh2_custom_map_entry *out_entry)
{
	if (!path || !path[0] || !out_entry) return false;
	memset(out_entry, 0, sizeof(*out_entry));
	int pn = snprintf(out_entry->full_path, sizeof(out_entry->full_path), "%s", path);
	if (pn < 0 || (size_t)pn >= sizeof(out_entry->full_path)) return false;

	FILE *f = fopen(path, "rb");
	if (!f) return false;

	_fseeki64(f, 0, SEEK_END);
	long long fsz = _ftelli64(f);
	_fseeki64(f, 0, SEEK_SET);
	if (fsz < (long long)k_h2_header_size)
	{
		fclose(f);
		return false;
	}

	uint8_t hdr[k_h2_header_size];
	size_t got = fread(hdr, 1, sizeof(hdr), f);
	fclose(f);
	if (got < k_h2_header_size) return false;

	uint32_t hsig = read_le32(hdr + k_off_header_sig);
	uint32_t fsig = read_le32(hdr + k_off_footer_sig);
	if (hsig != k_h2_header_magic || fsig != k_h2_footer_magic)
	{
		return false;
	}

	int32_t ver = (int32_t)read_le32(hdr + k_off_version);
	if (ver != 8 && ver != 11 && ver != 13)
	{
		return false;
	}

	out_entry->engine_version = ver;
	out_entry->scenario_type = read_le16s(hdr + k_off_scenario_type);
	out_entry->file_size = (uint64_t)fsz;
	out_entry->header_checksum = read_le32(hdr + k_off_checksum);
	copy_sanitized(out_entry->build_number, sizeof(out_entry->build_number), hdr + k_off_build_number, 32);
	copy_sanitized(out_entry->name, sizeof(out_entry->name), hdr + k_off_name, 32);
	if (!out_entry->name[0])
	{
		std::string fallback = strip_map_key(path);
		snprintf(out_entry->name, sizeof(out_entry->name), "%s", fallback.c_str());
	}
	out_entry->valid = true;
	out_entry->hash_ready = false;
	return true;
}

void oh2_custom_map_manager_init(char const *user_dir, char const *game_dir)
{
	oh2_custom_map_manager_shutdown();
	std::lock_guard<std::mutex> lk(g_mgr.mtx);
	g_mgr.entries.clear();
	g_mgr.user_maps_dir[0] = '\0';
	g_mgr.game_maps_dir[0] = '\0';
	g_mgr.cancel.store(false);
	if (user_dir && user_dir[0])
	{
		snprintf(g_mgr.user_maps_dir, sizeof(g_mgr.user_maps_dir), "%s\\custom_maps", user_dir);
	}
	if (game_dir && game_dir[0])
	{
		snprintf(g_mgr.game_maps_dir, sizeof(g_mgr.game_maps_dir), "%s\\maps", game_dir);
	}
}

void oh2_custom_map_manager_shutdown(void)
{
	g_mgr.cancel.store(true);
	join_worker_if_needed();
	g_mgr.syncing.store(false);
}

void oh2_custom_map_manager_start_synchronize(void)
{
	g_mgr.cancel.store(true);
	join_worker_if_needed();
	g_mgr.cancel.store(false);

	std::string udir, gdir;
	{
		std::lock_guard<std::mutex> lk(g_mgr.mtx);
		udir = g_mgr.user_maps_dir;
		gdir = g_mgr.game_maps_dir;
	}

	g_mgr.syncing.store(true);
	g_mgr.worker = std::thread([udir, gdir]() {
		std::vector<std::string> paths;
		/* Scan trusted game_maps_dir before user_maps_dir so retail maps take precedence. */
		scan_dir_for_maps(gdir.c_str(), &paths);
		scan_dir_for_maps(udir.c_str(), &paths);

		std::vector<oh2_custom_map_entry> found;
		for (std::string const &p : paths)
		{
			if (g_mgr.cancel.load()) break;
			oh2_custom_map_entry e;
			if (!oh2_custom_map_validate_file(p.c_str(), &e)) continue;
			bool hash_ok = false;
			e.content_fnv1a = compute_fnv1a_file(p.c_str(), &hash_ok);
			e.hash_ready = hash_ok;
			found.push_back(e);
		}
		if (!g_mgr.cancel.load())
		{
			std::lock_guard<std::mutex> lk(g_mgr.mtx);
			g_mgr.entries = std::move(found);
		}
		g_mgr.syncing.store(false);
	});
}

bool oh2_custom_map_manager_is_synchronizing(void)
{
	return g_mgr.syncing.load();
}

void oh2_custom_map_manager_wait_idle(void)
{
	join_worker_if_needed();
}

void oh2_custom_map_manager_list_entries(std::vector<oh2_custom_map_entry> *out)
{
	if (!out) return;
	std::lock_guard<std::mutex> lk(g_mgr.mtx);
	*out = g_mgr.entries;
}

bool oh2_custom_map_manager_find_by_name(char const *scenario_name, oh2_custom_map_entry *out)
{
	if (!scenario_name || !scenario_name[0]) return false;
	std::string target = strip_map_key(scenario_name);
	if (target.empty()) return false;
	std::lock_guard<std::mutex> lk(g_mgr.mtx);
	for (oh2_custom_map_entry const &e : g_mgr.entries)
	{
		if (e.valid && equals_ci(e.name, target.c_str()))
		{
			if (out) *out = e;
			return true;
		}
	}
	return false;
}
