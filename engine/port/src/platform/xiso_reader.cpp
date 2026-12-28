#include "port/xiso_reader.h"
#include "port/port_runtime.h"

#ifdef OPENH2_UNIT_TEST
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#define OPENH2_RAW_WIN32_FILE_IO
#include <xtl.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <vector>
#include <string>
#include <unordered_set>
#include <algorithm>

static HANDLE g_iso_handle = INVALID_HANDLE_VALUE;
static uint64_t g_iso_base_offset = 0;
static uint64_t g_iso_file_size = 0;
static uint32_t g_iso_mount_generation = 0;
static std::vector<xiso_entry> g_entries;

static void normalize_path(char const *in, char *out, size_t out_size)
{
	if (!in || out_size == 0)
	{
		if (out_size > 0) out[0] = '\0';
		return;
	}

	/* Strip leading d:\ or d:/ */
	if ((in[0] == 'd' || in[0] == 'D') && in[1] == ':' && (in[2] == '\\' || in[2] == '/'))
	{
		in += 3;
	}
	while (*in == '\\' || *in == '/')
	{
		in++;
	}

	size_t i = 0;
	while (*in && i + 1 < out_size)
	{
		char c = *in++;
		if (c == '\\') c = '/';
		if (c == '/' && i > 0 && out[i - 1] == '/') continue;
		out[i++] = (char)tolower((unsigned char)c);
	}
	while (i > 0 && out[i - 1] == '/') i--;
	out[i] = '\0';
}

static bool read_raw(uint64_t abs_offset, void *buffer, DWORD size, DWORD *out_read)
{
	if (g_iso_handle == INVALID_HANDLE_VALUE)
	{
		if (out_read) *out_read = 0;
		return false;
	}

	/* Thread-safe positioned read using OVERLAPPED (no shared file pointer). */
	BYTE *dst = (BYTE *)buffer;
	DWORD total = 0;
	while (total < size)
	{
		OVERLAPPED ov;
		memset(&ov, 0, sizeof(ov));
		uint64_t cur = abs_offset + total;
		ov.Offset = (DWORD)(cur & 0xFFFFFFFFULL);
		ov.OffsetHigh = (DWORD)(cur >> 32);

		DWORD chunk = size - total;
		DWORD got = 0;
		BOOL ok = ReadFile(g_iso_handle, dst + total, chunk, &got, &ov);
		if (!ok)
		{
			DWORD err = GetLastError();
			if (err == ERROR_HANDLE_EOF)
			{
				break;
			}
			if (out_read) *out_read = total;
			return false;
		}
		if (got == 0)
		{
			break;
		}
		total += got;
	}

	if (out_read) *out_read = total;
	return true;
}

struct s_dir_interval { uint64_t start; uint64_t end; };
static std::vector<s_dir_interval> g_visited_dir_intervals;
static const int k_xiso_max_depth = 32;
static const size_t k_xiso_max_entries = 16384u;

static void walk_directory(uint32_t sector, uint32_t size, char const *prefix, int depth)
{
	if (depth > k_xiso_max_depth || g_entries.size() >= k_xiso_max_entries) return;
	if (sector == 0 || size == 0 || size > 16 * 1024 * 1024) return;
	/* Reject directory tables that overlap the XDVDFS volume descriptor (sector 32)
	 * or extend beyond the ISO image bounds, and guard against directory cycles/overlaps. */
	uint64_t dir_off = g_iso_base_offset + (uint64_t)sector * 2048ULL;
	uint64_t dir_end = dir_off + (uint64_t)size;
	uint64_t vd_start = g_iso_base_offset + 0x10000ULL;
	uint64_t vd_end = vd_start + 2048ULL;
	if (g_iso_file_size > 0 && (dir_off > g_iso_file_size || (uint64_t)size > g_iso_file_size - dir_off))
	{
		port_log("XISO: rejecting out-of-bounds directory table sector=%u size=%u", sector, size);
		return;
	}
	if (dir_off < vd_end && dir_end > vd_start)
	{
		port_log("XISO: rejecting directory table overlapping XDVDFS volume descriptor (sector=%u)", sector);
		return;
	}
	for (size_t i = 0; i < g_visited_dir_intervals.size(); i++)
	{
		if (dir_off < g_visited_dir_intervals[i].end && dir_end > g_visited_dir_intervals[i].start)
		{
			port_log("XISO: rejecting cyclic/overlapping directory reference to sector=%u", sector);
			return;
		}
	}
	g_visited_dir_intervals.push_back({ dir_off, dir_end });

	std::vector<BYTE> data(size);
	DWORD got = 0;
	if (!read_raw(g_iso_base_offset + (uint64_t)sector * 2048ULL, data.data(), size, &got) || got < size)
	{
		return;
	}

	struct frame { uint32_t off; };
	std::vector<frame> stack;
	std::vector<bool> visited(size / 4 + 1, false);
	stack.push_back({ 0 });

	while (!stack.empty())
	{
		uint32_t off = stack.back().off;
		stack.pop_back();

		if (off == 0xFFFF || (uint64_t)off * 4 + 14 > size) continue;
		if (visited[off]) continue;
		visited[off] = true;

		BYTE const *p = data.data() + off * 4;
		uint16_t left = 0, right = 0;
		uint32_t fsec = 0, fsize = 0;
		uint8_t attr = 0, nlen = 0;
		memcpy(&left, p + 0, 2);
		memcpy(&right, p + 2, 2);
		memcpy(&fsec, p + 4, 4);
		memcpy(&fsize, p + 8, 4);
		attr = p[12];
		nlen = p[13];

		if (left != 0 && left != 0xFFFF) stack.push_back({ left });
		if (right != 0 && right != 0xFFFF) stack.push_back({ right });

		if ((uint64_t)off * 4 + 14 + nlen > size || nlen == 0) continue;

		char name[256];
		size_t copy_len = nlen < 255 ? nlen : 255;
		memcpy(name, p + 14, copy_len);
		name[copy_len] = '\0';

		xiso_entry entry;
		memset(&entry, 0, sizeof(entry));
		if (prefix && prefix[0])
		{
			_snprintf_s(entry.path, sizeof(entry.path), _TRUNCATE, "%s/%s", prefix, name);
		}
		else
		{
			_snprintf_s(entry.path, sizeof(entry.path), _TRUNCATE, "%s", name);
		}
		entry.sector = fsec;
		entry.size = fsize;
		entry.is_directory = (attr & 0x10) != 0;

		if (g_entries.size() >= k_xiso_max_entries) break;
		g_entries.push_back(entry);

		if (entry.is_directory)
		{
			walk_directory(fsec, fsize, entry.path, depth + 1);
		}
	}
}

bool xiso_mount(char const *iso_path)
{
	xiso_unmount();

	if (!iso_path || !iso_path[0])
	{
		return false;
	}

	g_iso_handle = CreateFileA(
		iso_path,
		GENERIC_READ,
		FILE_SHARE_READ,
		NULL,
		OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
		NULL);
	if (g_iso_handle == INVALID_HANDLE_VALUE)
	{
		port_log("XISO: failed to open '%s' (err=%lu)", iso_path, GetLastError());
		return false;
	}

	static uint64_t const candidate_bases[] = { 0ULL, 0x18300000ULL, 0xFD90000ULL };
	static char const magic[] = "MICROSOFT*XBOX*MEDIA";

	bool found = false;
	uint32_t root_sector = 0, root_size = 0;
	for (size_t i = 0; i < sizeof(candidate_bases) / sizeof(candidate_bases[0]); i++)
	{
		BYTE header[28];
		DWORD got = 0;
		if (read_raw(candidate_bases[i] + 0x10000ULL, header, sizeof(header), &got) &&
			got == sizeof(header) &&
			memcmp(header, magic, 20) == 0)
		{
			g_iso_base_offset = candidate_bases[i];
			memcpy(&root_sector, header + 20, 4);
			memcpy(&root_size, header + 24, 4);
			found = true;
			break;
		}
	}

	if (!found)
	{
		port_log("XISO: '%s' does not contain a valid MICROSOFT*XBOX*MEDIA header", iso_path);
		xiso_unmount();
		return false;
	}

	LARGE_INTEGER fsz;
	if (!GetFileSizeEx(g_iso_handle, &fsz) || fsz.QuadPart <= 0)
	{
		port_log("XISO: failed to query size for '%s'", iso_path);
		xiso_unmount();
		return false;
	}
	g_iso_file_size = (uint64_t)fsz.QuadPart;

	g_visited_dir_intervals.clear();
	walk_directory(root_sector, root_size, "", 0);

	/* Detect case-insensitive duplicate paths. */
	{
		std::unordered_set<std::string> seen_paths;
		size_t uniq = 0;
		for (size_t i = 0; i < g_entries.size(); i++)
		{
			char norm[260];
			normalize_path(g_entries[i].path, norm, sizeof(norm));
			if (seen_paths.insert(norm).second)
			{
				if (uniq != i) g_entries[uniq] = g_entries[i];
				uniq++;
			}
			else
			{
				port_log("XISO: rejecting duplicate path '%s'", g_entries[i].path);
			}
		}
		g_entries.resize(uniq);
	}

	/* Validate non-empty file extents stay strictly inside the ISO image bounds
	 * and do not overlap the XDVDFS volume descriptor (sector 32). */
	uint64_t vd_start = g_iso_base_offset + 0x10000ULL;
	uint64_t vd_end = vd_start + 2048ULL;
	size_t valid_count = 0;
	for (size_t i = 0; i < g_entries.size(); i++)
	{
		xiso_entry const &e = g_entries[i];
		if (!e.is_directory && e.size > 0)
		{
			uint64_t start = g_iso_base_offset + (uint64_t)e.sector * 2048ULL;
			if (start > g_iso_file_size || (uint64_t)e.size > g_iso_file_size - start)
			{
				port_log("XISO: rejecting out-of-bounds extent '%s' (start=0x%llX size=%u img=0x%llX)",
					e.path, (unsigned long long)start, e.size, (unsigned long long)g_iso_file_size);
				continue;
			}
			if (start < vd_end && start + (uint64_t)e.size > vd_start)
			{
				port_log("XISO: rejecting extent '%s' overlapping XDVDFS volume descriptor (start=0x%llX size=%u)",
					e.path, (unsigned long long)start, e.size);
				continue;
			}
		}
		if (valid_count != i) g_entries[valid_count] = g_entries[i];
		valid_count++;
	}
	g_entries.resize(valid_count);

	/* Sort non-empty file extents and reject any overlapping ranges */
	struct s_extent_ref { uint64_t start; uint64_t end; size_t idx; };
	std::vector<s_extent_ref> extents;
	extents.reserve(g_entries.size());
	for (size_t i = 0; i < g_entries.size(); i++)
	{
		if (!g_entries[i].is_directory && g_entries[i].size > 0)
		{
			uint64_t s = g_iso_base_offset + (uint64_t)g_entries[i].sector * 2048ULL;
			extents.push_back({ s, s + (uint64_t)g_entries[i].size, i });
		}
	}
	std::sort(extents.begin(), extents.end(), [](s_extent_ref const &a, s_extent_ref const &b) {
		return a.start < b.start || (a.start == b.start && a.end < b.end);
	});
	std::vector<bool> drop(g_entries.size(), false);
	uint64_t prev_end = 0;
	for (size_t i = 0; i < extents.size(); i++)
	{
		if (i > 0 && extents[i].start < prev_end)
		{
			port_log("XISO: rejecting overlapping extent '%s' (start=0x%llX < prev_end=0x%llX)",
				g_entries[extents[i].idx].path, (unsigned long long)extents[i].start, (unsigned long long)prev_end);
			drop[extents[i].idx] = true;
		}
		else if (extents[i].end > prev_end)
		{
			prev_end = extents[i].end;
		}
	}
	size_t kept = 0;
	for (size_t i = 0; i < g_entries.size(); i++)
	{
		if (!drop[i])
		{
			if (kept != i) g_entries[kept] = g_entries[i];
			kept++;
		}
	}
	g_entries.resize(kept);

	g_iso_mount_generation++;
	if (g_iso_mount_generation == 0) g_iso_mount_generation = 1;
	port_log("XISO: mounted '%s' read-only (base=0x%llX, entries=%d, gen=%u)", iso_path, (unsigned long long)g_iso_base_offset, (int)g_entries.size(), g_iso_mount_generation);
	return true;
}

void xiso_unmount(void)
{
	g_iso_mount_generation++;
	if (g_iso_mount_generation == 0) g_iso_mount_generation = 1;
	g_entries.clear();
	g_visited_dir_intervals.clear();
	g_iso_base_offset = 0;
	g_iso_file_size = 0;
	if (g_iso_handle != INVALID_HANDLE_VALUE)
	{
		CloseHandle(g_iso_handle);
		g_iso_handle = INVALID_HANDLE_VALUE;
	}
}

uint32_t xiso_get_mount_generation(void)
{
	return g_iso_mount_generation;
}

bool xiso_is_mounted(void)
{
	return g_iso_handle != INVALID_HANDLE_VALUE;
}

int xiso_entry_count(void)
{
	return (int)g_entries.size();
}

bool xiso_find(char const *path, xiso_entry *out_entry)
{
	if (!xiso_is_mounted() || !path) return false;

	char norm[260];
	normalize_path(path, norm, sizeof(norm));
	if (!norm[0]) return false;

	for (size_t i = 0; i < g_entries.size(); i++)
	{
		char en[260];
		normalize_path(g_entries[i].path, en, sizeof(en));
		if (strcmp(norm, en) == 0)
		{
			if (out_entry) *out_entry = g_entries[i];
			return true;
		}
	}
	return false;
}

bool xiso_read_at(xiso_entry const *entry, uint64_t offset, void *buffer, size_t size, size_t *out_bytes_read)
{
	if (out_bytes_read) *out_bytes_read = 0;
	if (!xiso_is_mounted() || !entry || entry->is_directory || !buffer) return false;

	if (offset >= entry->size)
	{
		return true;
	}

	uint64_t remaining = (uint64_t)entry->size - offset;
	size_t to_read = (size > remaining) ? (size_t)remaining : size;
	uint64_t abs_off = g_iso_base_offset + (uint64_t)entry->sector * 2048ULL + offset;

	DWORD got = 0;
	bool ok = read_raw(abs_off, buffer, (DWORD)to_read, &got);
	if (out_bytes_read) *out_bytes_read = (size_t)got;
	return ok;
}

bool xiso_get_entry_by_index(int index, xiso_entry *out_entry)
{
	if (index < 0 || index >= (int)g_entries.size()) return false;
	if (out_entry) *out_entry = g_entries[index];
	return true;
}

static void set_error_msg(char *out_error, size_t out_error_size, char const *fmt, ...)
{
	if (!out_error || out_error_size == 0) return;
	va_list args;
	va_start(args, fmt);
	_vsnprintf_s(out_error, out_error_size, _TRUNCATE, fmt, args);
	va_end(args);
}

static bool ensure_dir_recursive(char const *dir_path)
{
	if (!dir_path || !dir_path[0]) return false;
	char tmp[512];
	_snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", dir_path);
	for (char *p = tmp; *p; p++)
	{
		if (*p == '/') *p = '\\';
	}
	size_t len = strlen(tmp);
	while (len > 0 && tmp[len - 1] == '\\' && !(len == 3 && tmp[1] == ':'))
	{
		tmp[--len] = '\0';
	}
	for (char *p = tmp; *p; p++)
	{
		if (*p == '\\')
		{
			if (p == tmp + 2 && tmp[1] == ':') continue;
			if (p == tmp) continue;
			char saved = *p;
			*p = '\0';
			CreateDirectoryA(tmp, NULL);
			*p = saved;
		}
	}
	if (!CreateDirectoryA(tmp, NULL))
	{
		DWORD err = GetLastError();
		if (err != ERROR_ALREADY_EXISTS)
		{
			DWORD attrs = GetFileAttributesA(tmp);
			if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
			{
				return false;
			}
		}
	}
	return true;
}

static bool ensure_parent_dirs_local(char const *file_path)
{
	if (!file_path || !file_path[0]) return false;
	char tmp[512];
	_snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", file_path);
	char *last_sep = NULL;
	for (char *p = tmp; *p; p++)
	{
		if (*p == '/') *p = '\\';
		if (*p == '\\') last_sep = p;
	}
	if (!last_sep) return true;
	if (last_sep == tmp + 2 && tmp[1] == ':') return true;
	*last_sep = '\0';
	return ensure_dir_recursive(tmp);
}

static bool is_reserved_xiso_device_name(char const *seg, size_t seg_len)
{
	while (seg_len > 0 && (seg[seg_len - 1] == ' ' || seg[seg_len - 1] == '.')) seg_len--;
	size_t base_len = seg_len;
	for (size_t i = 0; i < seg_len; i++)
	{
		if (seg[i] == '.') { base_len = i; break; }
	}
	if (base_len == 3)
	{
		if (_strnicmp(seg, "CON", 3) == 0 || _strnicmp(seg, "PRN", 3) == 0 ||
			_strnicmp(seg, "AUX", 3) == 0 || _strnicmp(seg, "NUL", 3) == 0)
			return true;
	}
	else if (base_len == 4)
	{
		if ((_strnicmp(seg, "COM", 3) == 0 || _strnicmp(seg, "LPT", 3) == 0) &&
			seg[3] >= '1' && seg[3] <= '9')
			return true;
	}
	return false;
}

static bool has_forbidden_windows_ext(char const *entry_path)
{
	static char const *const k_bad_exts[] = {
		".exe", ".dll", ".bat", ".cmd", ".com", ".ps1", ".vbs",
		".js", ".msi", ".scr", ".pif", ".hta", ".lnk"
	};
	char const *dot = strrchr(entry_path, '.');
	if (!dot) return false;
	for (size_t i = 0; i < sizeof(k_bad_exts) / sizeof(k_bad_exts[0]); i++)
	{
		if (_stricmp(dot, k_bad_exts[i]) == 0) return true;
	}
	return false;
}

bool xiso_validate_entry_path(char const *entry_path)
{
	if (!entry_path || !entry_path[0]) return false;
	if (entry_path[0] == '/' || entry_path[0] == '\\') return false;

	size_t len = strlen(entry_path);
	if (len >= 240) return false;
	if (entry_path[len - 1] == '/' || entry_path[len - 1] == '\\') return false;

	char const *seg_start = entry_path;
	for (size_t i = 0; i <= len; i++)
	{
		unsigned char c = (unsigned char)entry_path[i];
		if (c == '/' || c == '\\' || c == '\0')
		{
			size_t seg_len = (size_t)((entry_path + i) - seg_start);
			if (seg_len == 0) return false;
			if (seg_len == 1 && seg_start[0] == '.') return false;
			if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.') return false;
			if (seg_start[seg_len - 1] == ' ' || seg_start[seg_len - 1] == '.') return false;
			if (is_reserved_xiso_device_name(seg_start, seg_len)) return false;
			seg_start = entry_path + i + 1;
		}
		else
		{
			if (c < 0x20) return false;
			if (c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') return false;
		}
	}
	if (has_forbidden_windows_ext(entry_path)) return false;
	return true;
}

static bool has_valid_xbox_map_file(char const *path)
{
	HANDLE h = CreateFileA(
		path,
		GENERIC_READ,
		FILE_SHARE_READ,
		NULL,
		OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL,
		NULL);
	if (h == INVALID_HANDLE_VALUE) return false;

	LARGE_INTEGER fsz = {};
	uint32_t hdr[2] = { 0, 0 };
	DWORD got = 0;
	bool ok = GetFileSizeEx(h, &fsz) && fsz.QuadPart >= 2048 &&
		ReadFile(h, hdr, sizeof(hdr), &got, NULL) && got == sizeof(hdr) &&
		hdr[0] == 0x68656164u && hdr[1] == 8u;
	CloseHandle(h);
	return ok;
}

static bool has_valid_xbox_map_in_mounted_iso(char const *iso_rel_path)
{
	xiso_entry e;
	if (!xiso_find(iso_rel_path, &e) || e.is_directory || e.size < 2048) return false;
	uint32_t hdr[2] = { 0, 0 };
	size_t got = 0;
	if (!xiso_read_at(&e, 0, hdr, sizeof(hdr), &got) || got != sizeof(hdr)) return false;
	return hdr[0] == 0x68656164u && hdr[1] == 8u;
}

bool xiso_validate_halo2_game_dir(char const *dir)
{
	if (!dir || !dir[0]) return false;

	char clean[512];
	_snprintf_s(clean, sizeof(clean), _TRUNCATE, "%s", dir);
	for (char *p = clean; *p; p++)
	{
		if (*p == '/') *p = '\\';
	}
	size_t len = strlen(clean);
	while (len > 0 && clean[len - 1] == '\\' && !(len == 3 && clean[1] == ':'))
	{
		clean[--len] = '\0';
	}

	char marker[512];
	_snprintf_s(marker, sizeof(marker), _TRUNCATE, "%s\\.openh2_extracting", clean);
	if (GetFileAttributesA(marker) != INVALID_FILE_ATTRIBUTES)
	{
		return false;
	}

	char mm[512], sh[512];
	_snprintf_s(mm, sizeof(mm), _TRUNCATE, "%s\\maps\\mainmenu.map", clean);
	_snprintf_s(sh, sizeof(sh), _TRUNCATE, "%s\\maps\\shared.map", clean);
	return has_valid_xbox_map_file(mm) && has_valid_xbox_map_file(sh);
}

static bool join_dest_win_path(char const *dest_dir, char const *rel_path, char *out, size_t out_size)
{
	if (!dest_dir || !out || out_size == 0) return false;
	char base[512];
	int bn = _snprintf_s(base, sizeof(base), _TRUNCATE, "%s", dest_dir);
	if (bn < 0 || (size_t)bn >= sizeof(base)) return false;
	for (char *p = base; *p; p++)
	{
		if (*p == '/') *p = '\\';
	}
	size_t len = strlen(base);
	while (len > 0 && base[len - 1] == '\\' && !(len == 3 && base[1] == ':'))
	{
		base[--len] = '\0';
	}
	char rel[260];
	int rn = _snprintf_s(rel, sizeof(rel), _TRUNCATE, "%s", rel_path ? rel_path : "");
	if (rn < 0 || (size_t)rn >= sizeof(rel)) return false;
	for (char *p = rel; *p; p++)
	{
		if (*p == '/') *p = '\\';
	}
	int n = rel[0]
		? _snprintf_s(out, out_size, _TRUNCATE, "%s\\%s", base, rel)
		: _snprintf_s(out, out_size, _TRUNCATE, "%s", base);
	return n >= 0 && (size_t)n < out_size;
}

bool xiso_extract_all_ex(
	char const *iso_path,
	char const *dest_dir,
	bool require_halo2_maps,
	xiso_extract_progress_fn progress_cb,
	void *user_data,
	char *out_error,
	size_t out_error_size)
{
	if (out_error && out_error_size > 0) out_error[0] = '\0';
	if (!iso_path || !iso_path[0] || !dest_dir || !dest_dir[0])
	{
		set_error_msg(out_error, out_error_size, "Invalid ISO path or destination directory.");
		return false;
	}

	struct UnmountGuard
	{
		~UnmountGuard() { xiso_unmount(); }
	} guard;

	if (!xiso_mount(iso_path))
	{
		set_error_msg(out_error, out_error_size,
			"Failed to open '%s' as a valid Xbox ISO (missing MICROSOFT*XBOX*MEDIA header).", iso_path);
		return false;
	}

	if (require_halo2_maps)
	{
		if (!has_valid_xbox_map_in_mounted_iso("maps/mainmenu.map") ||
			!has_valid_xbox_map_in_mounted_iso("maps/shared.map"))
		{
			set_error_msg(out_error, out_error_size,
				"The selected ISO is not a valid Halo 2 (Xbox) retail image (missing valid 'head' v8 maps/mainmenu.map or maps/shared.map).");
			return false;
		}
	}

	int files_total = 0;
	uint64_t bytes_total = 0;
	for (size_t i = 0; i < g_entries.size(); i++)
	{
		xiso_entry const &e = g_entries[i];
		if (!xiso_validate_entry_path(e.path))
		{
			set_error_msg(out_error, out_error_size,
				"Refusing to extract unsafe or invalid path inside ISO: '%s'.", e.path);
			return false;
		}
		if (!e.is_directory)
		{
			files_total++;
			bytes_total += (uint64_t)e.size;
		}
	}

	if (!ensure_dir_recursive(dest_dir))
	{
		set_error_msg(out_error, out_error_size,
			"Failed to create destination directory '%s' (err=%lu).", dest_dir, GetLastError());
		return false;
	}

	ULARGE_INTEGER avail = {};
	uint64_t required = bytes_total + (64ULL * 1024ULL * 1024ULL);
	if (GetDiskFreeSpaceExA(dest_dir, &avail, NULL, NULL))
	{
		if (avail.QuadPart < required)
		{
			set_error_msg(out_error, out_error_size,
				"Insufficient disk space in '%s': need %.2f GB free, have %.2f GB free.",
				dest_dir,
				(double)required / (1024.0 * 1024.0 * 1024.0),
				(double)avail.QuadPart / (1024.0 * 1024.0 * 1024.0));
			return false;
		}
	}

	char done_marker[512], work_marker[512];
	if (!join_dest_win_path(dest_dir, ".openh2_extracted", done_marker, sizeof(done_marker)) ||
		!join_dest_win_path(dest_dir, ".openh2_extracting", work_marker, sizeof(work_marker)))
	{
		set_error_msg(out_error, out_error_size, "Destination path too long.");
		return false;
	}
	DeleteFileA(done_marker);
	{
		HANDLE mh = CreateFileA(work_marker, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (mh == INVALID_HANDLE_VALUE)
		{
			set_error_msg(out_error, out_error_size,
				"Destination directory '%s' is not writable (err=%lu).", dest_dir, GetLastError());
			return false;
		}
		CloseHandle(mh);
	}

	for (size_t i = 0; i < g_entries.size(); i++)
	{
		if (g_entries[i].is_directory)
		{
			char dir_out[512];
			if (!join_dest_win_path(dest_dir, g_entries[i].path, dir_out, sizeof(dir_out)) ||
				!ensure_dir_recursive(dir_out))
			{
				set_error_msg(out_error, out_error_size,
					"Failed to create directory '%s' (err=%lu).", dir_out, GetLastError());
				return false;
			}
		}
	}

	static size_t const k_chunk_size = 4u * 1024u * 1024u;
	std::vector<BYTE> buf(k_chunk_size);

	xiso_extract_progress prog;
	memset(&prog, 0, sizeof(prog));
	prog.bytes_total = bytes_total;
	prog.files_total = files_total;

	for (size_t i = 0; i < g_entries.size(); i++)
	{
		xiso_entry const &e = g_entries[i];
		if (e.is_directory) continue;

		char out_path[512];
		if (!join_dest_win_path(dest_dir, e.path, out_path, sizeof(out_path)) ||
			!ensure_parent_dirs_local(out_path))
		{
			set_error_msg(out_error, out_error_size,
				"Failed to create parent directories for '%s'.", out_path);
			return false;
		}

		_snprintf_s(prog.current_file, sizeof(prog.current_file), _TRUNCATE, "%s", e.path);
		if (progress_cb && !progress_cb(&prog, user_data))
		{
			set_error_msg(out_error, out_error_size, "Extraction cancelled by user.");
			return false;
		}

		HANDLE out_h = CreateFileA(out_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
		if (out_h == INVALID_HANDLE_VALUE)
		{
			set_error_msg(out_error, out_error_size,
				"Failed to create output file '%s' (err=%lu).", out_path, GetLastError());
			return false;
		}
		BY_HANDLE_FILE_INFORMATION fi_out = {};
		if (!GetFileInformationByHandle(out_h, &fi_out) ||
			(fi_out.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
			fi_out.nNumberOfLinks != 1)
		{
			CloseHandle(out_h);
			set_error_msg(out_error, out_error_size,
				"Refusing to overwrite reparse point or hardlinked file '%s'.", out_path);
			return false;
		}

		uint64_t offset = 0;
		bool file_ok = true;
		while (offset < (uint64_t)e.size)
		{
			uint64_t rem = (uint64_t)e.size - offset;
			size_t want = rem > k_chunk_size ? k_chunk_size : (size_t)rem;
			size_t got = 0;
			if (!xiso_read_at(&e, offset, buf.data(), want, &got) || got == 0)
			{
				set_error_msg(out_error, out_error_size,
					"Read error extracting '%s' at offset %llu.", e.path, (unsigned long long)offset);
				file_ok = false;
				break;
			}

			size_t written_total = 0;
			while (written_total < got)
			{
				DWORD wr = 0;
				if (!WriteFile(out_h, buf.data() + written_total, (DWORD)(got - written_total), &wr, NULL) || wr == 0)
				{
					set_error_msg(out_error, out_error_size,
						"Write error extracting '%s' (err=%lu).", out_path, GetLastError());
					file_ok = false;
					break;
				}
				written_total += (size_t)wr;
			}
			if (!file_ok) break;

			offset += (uint64_t)got;
			prog.bytes_done += (uint64_t)got;

			if (progress_cb && !progress_cb(&prog, user_data))
			{
				set_error_msg(out_error, out_error_size, "Extraction cancelled by user.");
				file_ok = false;
				break;
			}
		}

		CloseHandle(out_h);
		if (!file_ok)
		{
			DeleteFileA(out_path);
			return false;
		}
		prog.files_done++;
	}

	_snprintf_s(prog.current_file, sizeof(prog.current_file), _TRUNCATE, "Complete");
	if (progress_cb)
	{
		progress_cb(&prog, user_data);
	}

	{
		HANDLE sh = CreateFileA(done_marker, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (sh != INVALID_HANDLE_VALUE)
		{
			char text[256];
			int n = _snprintf_s(text, sizeof(text), _TRUNCATE,
				"openh2_extracted_v1\nfiles=%d\nbytes=%llu\n",
				files_total, (unsigned long long)bytes_total);
			if (n > 0)
			{
				DWORD wr = 0;
				WriteFile(sh, text, (DWORD)n, &wr, NULL);
			}
			CloseHandle(sh);
		}
	}
	DeleteFileA(work_marker);

	port_log("XISO: extracted %d files (%.1f MB) to '%s'",
		files_total, (double)bytes_total / (1024.0 * 1024.0), dest_dir);
	return true;
}

bool xiso_extract_all(
	char const *iso_path,
	char const *dest_dir,
	xiso_extract_progress_fn progress_cb,
	void *user_data,
	char *out_error,
	size_t out_error_size)
{
	return xiso_extract_all_ex(iso_path, dest_dir, true, progress_cb, user_data, out_error, out_error_size);
}
