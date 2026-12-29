#include "cseries/cseries.h"
#include "cache/cache_files.h"
#include "cache/cache_files_windows.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "port/xiso_reader.h"
#include "../content/custom_map_manager.h" /* port: halo07 custom map discovery fallback */
#include "async_io_native.h"
#include "utility_drive.h"
#include "tag_files/files.h"
#include "../rasterizer/vulkan/vk_renderer.h"

#define OPENH2_RAW_WIN32_FILE_IO
#include <xtl.h>
#include <stdio.h>
#include <string.h>

/* Clean-room native cache file backend replacing cache/cache_files_windows.cpp.
 * Reads .map files directly from the mounted read-only XISO or --game-dir
 * without Xbox DVD-to-HDD copy slots.
 */

bool display_precache_progress = false;
bool g_log_precache_progress = false;

struct s_native_map_slot
{
	bool open;
	bool is_xiso;
	xiso_entry iso_entry;
	HANDLE host_handle;
	char path[260];
	s_cache_file_header header;
};

static s_native_map_slot g_active_map;
static bool g_active_map_is_mcc = false; /* port: track whether currently open map uses MCC virtual reader */
static s_native_map_slot g_shared_maps[k_shared_resource_database_type_count];
static CRITICAL_SECTION g_cache_io_cs;
static bool g_cache_io_cs_init = false;
static DWORD g_cache_main_thread_id = 0;
static uint64_t g_load_bytes_read = 0;
static uint64_t g_load_est_bytes = 32ULL * 1024ULL * 1024ULL;
static char g_load_display_name[128] = "";
static long g_active_copy_task_id = -1;
static volatile bool g_active_copy_done = true;

static void update_loading_read_progress(size_t chunk_got)
{
	if (g_cache_main_thread_id != 0 && GetCurrentThreadId() != g_cache_main_thread_id) return;
	if (!vk_renderer_is_loading_active() || chunk_got == 0) return;
	g_load_bytes_read += (uint64_t)chunk_got;
	uint64_t denom = g_load_est_bytes ? g_load_est_bytes : (32ULL * 1024ULL * 1024ULL);
	float ratio = (float)((double)g_load_bytes_read / (double)denom);
	if (ratio < 0.0f) ratio = 0.0f;
	if (ratio > 1.0f) ratio = 1.0f;
	float frac = 0.18f + 0.50f * ratio;
	vk_renderer_loading_update(g_load_display_name, frac, "LOADING TAGS & RESOURCES...");
}

static bool open_slot(s_native_map_slot *slot, char const *xbox_path, s_cache_file_header *out_header)
{
	if (slot->open)
	{
		if (slot->host_handle && slot->host_handle != INVALID_HANDLE_VALUE)
		{
			CloseHandle(slot->host_handle);
		}
		memset(slot, 0, sizeof(*slot));
	}
	slot->host_handle = INVALID_HANDLE_VALUE;

	if (xiso_is_mounted())
	{
		xiso_entry xe;
		if (xiso_find(xbox_path, &xe) && !xe.is_directory)
		{
			slot->open = true;
			slot->is_xiso = true;
			slot->iso_entry = xe;
			_snprintf_s(slot->path, sizeof(slot->path), _TRUNCATE, "%s", xbox_path);

			size_t got = 0;
			if (!xiso_read_at(&xe, 0, &slot->header, sizeof(slot->header), &got) || got < sizeof(slot->header))
			{
				port_log("cache_file_open: short header read for XISO '%s' (got=%u)", xbox_path, (unsigned)got);
				memset(slot, 0, sizeof(*slot));
				slot->host_handle = INVALID_HANDLE_VALUE;
				return false;
			}
			if (out_header) *out_header = slot->header;
			port_log("cache_file_open: opened '%s' from XISO (build='%s', name='%s', size=%lu)",
				xbox_path, slot->header.build_number.get_string(), slot->header.name.get_string(), (unsigned long)xe.size);
			return true;
		}
	}

	char host[512] = "";
	bool is_game = false;
	if (!port_translate_path(xbox_path, host, sizeof(host), &is_game) || !host[0])
	{
		port_log("cache_file_open: rejected unsafe path '%s'", xbox_path);
		return false;
	}
	HANDLE h = CreateFileA(host, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, NULL);
	if (h == INVALID_HANDLE_VALUE)
	{
		/* port: halo07 custom map manager fallback lookup by scenario name */
		oh2_custom_map_entry cm;
		if (oh2_custom_map_manager_find_by_name(xbox_path, &cm) && cm.full_path[0])
		{
			h = CreateFileA(cm.full_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, NULL);
			if (h != INVALID_HANDLE_VALUE)
			{
				port_log("cache_file_open: resolved custom map '%s' -> '%s' (v%d)", xbox_path, cm.full_path, (int)cm.engine_version);
			}
		}
	}
	if (h == INVALID_HANDLE_VALUE)
	{
		port_log("cache_file_open: failed to open '%s' (host='%s')", xbox_path, host);
		return false;
	}

	DWORD got = 0;
	if (!ReadFile(h, &slot->header, sizeof(slot->header), &got, NULL) || got < sizeof(slot->header))
	{
		CloseHandle(h);
		return false;
	}

	slot->open = true;
	slot->is_xiso = false;
	slot->host_handle = h;
	_snprintf_s(slot->path, sizeof(slot->path), _TRUNCATE, "%s", xbox_path);
	if (out_header) *out_header = slot->header;
	port_log("cache_file_open: opened '%s' from host (build='%s', name='%s')",
		xbox_path, slot->header.build_number.get_string(), slot->header.name.get_string());
	return true;
}

static bool read_slot(s_native_map_slot *slot, long offset, long size, void *buffer, long *out_bytes)
{
	if (out_bytes) *out_bytes = 0;
	if (size == 0) return true;
	if (!slot || !slot->open || !buffer || size < 0 || offset < 0 || offset > LONG_MAX - size) return false;

	if (slot->is_xiso)
	{
		long total = 0;
		BYTE *dst = (BYTE *)buffer;
		bool ok = true;
		while (total < size)
		{
			size_t want = (size_t)(size - total);
			size_t got = 0;
			ok = xiso_read_at(&slot->iso_entry, (uint64_t)(offset + total), dst + total, want, &got);
			total += (long)got;
			if (!ok || got < want) break;
		}
		if (out_bytes) *out_bytes = total;
		return ok;
	}

	BYTE *dst = (BYTE *)buffer;
	long total = 0;
	while (total < size)
	{
		long want = size - total;
		OVERLAPPED ov;
		memset(&ov, 0, sizeof(ov));
		ov.Offset = (DWORD)(offset + total);
		DWORD got = 0;
		if (!ReadFile(slot->host_handle, dst + total, (DWORD)want, &got, &ov))
		{
			if (GetLastError() == ERROR_HANDLE_EOF) break;
			if (out_bytes) *out_bytes = total;
			return false;
		}
		if (got == 0) break;
		total += (long)got;
	}
	if (out_bytes) *out_bytes = total;
	return true;
}

static s_native_map_slot *ensure_shared_slot(e_shared_resource_database_type type)
{
	if (type < 0 || type >= k_shared_resource_database_type_count) return NULL;
	s_native_map_slot *slot = &g_shared_maps[type];
	if (slot->open) return slot;

	char const *scenario = NULL;
	switch (type)
	{
	case _shared_resource_database_type_ui: scenario = k_main_menu_scenario_tag; break;
	case _shared_resource_database_type_multiplayer: scenario = k_multiplayer_shared_scenario_tag; break;
	case _shared_resource_database_type_single_player: scenario = k_single_player_shared_scenario_tag; break;
	default: return NULL;
	}

	char path[260] = "";
	cache_file_get_path(scenario, path, sizeof(path));
	if (!open_slot(slot, path, NULL))
	{
		/* Fallback: retail ISO uses short filenames maps/mainmenu.map, maps/shared.map, maps/single_player_shared.map */
		char const *short_names[k_shared_resource_database_type_count] = {
			"d:\\maps\\mainmenu.map",
			"d:\\maps\\shared.map",
			"d:\\maps\\single_player_shared.map"
		};
		if (!open_slot(slot, short_names[type], NULL))
		{
			return NULL;
		}
	}
	return slot;
}

static void build_short_map_path(char const *scenario_name, char *out, size_t out_size)
{
	if (!scenario_name) { out[0] = '\0'; return; }
	char const *base = strrchr(scenario_name, '\\');
	char const *fbase = strrchr(scenario_name, '/');
	if (fbase > base) base = fbase;
	base = base ? base + 1 : scenario_name;
	_snprintf_s(out, out_size, _TRUNCATE, "d:\\maps\\%s.map", base);
}

void cache_files_initialize(void)
{
	g_cache_main_thread_id = GetCurrentThreadId();
	if (!g_cache_io_cs_init)
	{
		InitializeCriticalSection(&g_cache_io_cs);
		g_cache_io_cs_init = true;
	}
	memset(&g_active_map, 0, sizeof(g_active_map));
	g_active_map.host_handle = INVALID_HANDLE_VALUE;
	memset(g_shared_maps, 0, sizeof(g_shared_maps));
	for (int i = 0; i < k_shared_resource_database_type_count; i++)
	{
		g_shared_maps[i].host_handle = INVALID_HANDLE_VALUE;
	}
	g_active_copy_task_id = -1;
	g_active_copy_done = true;
	oh2_async_io_start();

	port_config const *cfg = port_get_config();
	if (cfg && cfg->utility_drive_cache && xiso_is_mounted() && cfg->user_dir[0])
	{
		char cache_dir[540];
		_snprintf_s(cache_dir, sizeof(cache_dir), _TRUNCATE, "%s\\cache", cfg->user_dir);
		CreateDirectoryA(cfg->user_dir, NULL);
		CreateDirectoryA(cache_dir, NULL);
		oh2_utility_slot const slots[k_oh2_utility_slot_count] = {
			{ "z:\\cache000.map", 0x05000000u },
			{ "z:\\cache001.map", 0x05000000u },
			{ "z:\\cache002.map", 0x11800000u },
			{ "z:\\cache003.map", 0x11800000u },
			{ "z:\\cache004.map", 0x0B400000u },
			{ "z:\\cache005.map", 0x20800000u }
		};
		if (oh2_utility_drives_mount(cache_dir, slots))
		{
			port_log("utility_drive: mounted 6 persistent cache slots at '%s'", cache_dir);
		}
	}
}

void cache_files_dispose(void)
{
	cache_files_copy_halt();
	oh2_async_io_drain_all();
	oh2_async_io_stop();
	cache_file_close();
	if (g_cache_io_cs_init) EnterCriticalSection(&g_cache_io_cs);
	for (int i = 0; i < k_shared_resource_database_type_count; i++)
	{
		if (g_shared_maps[i].open && g_shared_maps[i].host_handle != INVALID_HANDLE_VALUE)
		{
			CloseHandle(g_shared_maps[i].host_handle);
		}
		memset(&g_shared_maps[i], 0, sizeof(g_shared_maps[i]));
		g_shared_maps[i].host_handle = INVALID_HANDLE_VALUE;
	}
	if (g_cache_io_cs_init) LeaveCriticalSection(&g_cache_io_cs);
	oh2_utility_drives_unmount();
}

bool xbox_virtual_map_exists(char const *xbox_path)
{
	if (!xbox_path || !xbox_path[0]) return false;
	if (xiso_is_mounted())
	{
		xiso_entry probe = {};
		if (xiso_find(xbox_path, &probe) && !probe.is_directory) return true;
	}
	char host[512] = "";
	bool is_game = false;
	if (port_translate_path(xbox_path, host, sizeof(host), &is_game) && host[0])
	{
		DWORD attr = GetFileAttributesA(host);
		if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
			return true;
	}
	return false;
}

bool cache_file_open(char const *scenario_name, void *void_header)
{
	/* port: honor active map source selector (Standard / MCC / Custom) */
	int src_mode = oh2_map_source_get();
	bool const allow_dual_mcc = !(port_get_config() && port_get_config()->xbox_authentic);
	if (src_mode == k_oh2_map_source_mcc && !mcc_content_is_active() && allow_dual_mcc)
	{
		char detected[512] = "";
		if (mcc_content_auto_detect(detected, sizeof(detected)) && mcc_content_initialize(detected))
		{
			port_log("cache_file_open: lazily activated dual-source MCC content: %s", mcc_content_get_root_dir());
		}
	}
	if (src_mode == k_oh2_map_source_mcc && mcc_content_is_active())
	{
		/* port: keep full Xbox mainmenu.map for the UI shell when available instead of MCC's stripped stub. */
		bool is_mainmenu = false;
		if (scenario_name)
		{
			char const *tail = strrchr(scenario_name, '\\');
			char const *ftail = strrchr(scenario_name, '/');
			if (ftail > tail) tail = ftail;
			tail = tail ? tail + 1 : scenario_name;
			is_mainmenu = (_stricmp(tail, "mainmenu") == 0 || _stricmp(tail, "mainmenu.map") == 0);
		}
		if (is_mainmenu)
		{
			char xbox_mm_path[260] = "";
			char short_mm_path[260] = "";
			cache_file_get_path(scenario_name, xbox_mm_path, sizeof(xbox_mm_path));
			build_short_map_path("mainmenu", short_mm_path, sizeof(short_mm_path));
			bool have_xbox_mm = xbox_virtual_map_exists(xbox_mm_path) ||
				xbox_virtual_map_exists(short_mm_path) ||
				xbox_virtual_map_exists("d:\\maps\\mainmenu.map");
			if (have_xbox_mm)
			{
				port_log("cache_file_open: keeping Xbox mainmenu.map shell instead of MCC stub");
				src_mode = k_oh2_map_source_standard;
			}
		}
	}
	if (src_mode == k_oh2_map_source_mcc && mcc_content_is_active())
	{
		if (mcc_content_open_map(scenario_name, void_header))
		{
			g_active_map_is_mcc = true;
			_snprintf_s(g_load_display_name, sizeof(g_load_display_name), _TRUNCATE, "%s", scenario_name ? scenario_name : "");
			g_load_bytes_read = 0;
			g_load_est_bytes = 32ULL * 1024ULL * 1024ULL;
			if (!vk_renderer_is_loading_active())
				vk_renderer_loading_begin(g_load_display_name, "OPENING MCC MAP...");
			else
				vk_renderer_loading_update(g_load_display_name, 0.16f, "OPENING MCC MAP...");
			return true;
		}
		port_log("cache_file_open: MCC loader failed for '%s'", scenario_name ? scenario_name : "<null>");
		return false;
	}
	if (src_mode == k_oh2_map_source_standard && mcc_content_is_active())
	{
		/* Standard Xbox map path if present, otherwise fall back gracefully to active MCC pack. */
		char test_path[260] = "";
		char short_test_path[260] = "";
		cache_file_get_path(scenario_name, test_path, sizeof(test_path));
		build_short_map_path(scenario_name, short_test_path, sizeof(short_test_path));
		if (!xbox_virtual_map_exists(test_path) && !xbox_virtual_map_exists(short_test_path) &&
			mcc_content_open_map(scenario_name, void_header))
		{
			g_active_map_is_mcc = true;
			_snprintf_s(g_load_display_name, sizeof(g_load_display_name), _TRUNCATE, "%s", scenario_name ? scenario_name : "");
			g_load_bytes_read = 0;
			g_load_est_bytes = 32ULL * 1024ULL * 1024ULL;
			if (!vk_renderer_is_loading_active())
				vk_renderer_loading_begin(g_load_display_name, "OPENING MAP CACHE...");
			else
				vk_renderer_loading_update(g_load_display_name, 0.16f, "OPENING MAP CACHE...");
			return true;
		}
	}
	if (src_mode == k_oh2_map_source_custom)
	{
		oh2_custom_map_entry cm = {};
		if (oh2_custom_map_manager_find_by_name(scenario_name, &cm) && cm.full_path[0])
		{
			s_cache_file_header *hdr = (s_cache_file_header *)void_header;
			if (open_slot(&g_active_map, cm.full_path, hdr))
			{
				if (mcc_content_is_map_open()) mcc_content_close_map();
				g_active_map_is_mcc = false;
				char const *dn = hdr ? hdr->name.get_string() : scenario_name;
				port_set_current_map(dn);
				_snprintf_s(g_load_display_name, sizeof(g_load_display_name), _TRUNCATE, "%s", dn ? dn : "");
				return true;
			}
		}
	}

	char path[260] = "";
	cache_file_get_path(scenario_name, path, sizeof(path));

	s_cache_file_header *hdr = (s_cache_file_header *)void_header;
	if (!open_slot(&g_active_map, path, hdr))
	{
		char short_path[260] = "";
		build_short_map_path(scenario_name, short_path, sizeof(short_path));
		if (!open_slot(&g_active_map, short_path, hdr))
		{
			if (allow_dual_mcc)
			{
				if (!mcc_content_is_active())
				{
					char detected[512] = "";
					if (mcc_content_auto_detect(detected, sizeof(detected)) && mcc_content_initialize(detected))
					{
						port_log("cache_file_open: lazily activated dual-source MCC content for '%s': %s",
							scenario_name ? scenario_name : "<null>", mcc_content_get_root_dir());
					}
				}
				if (mcc_content_is_active() && mcc_content_open_map(scenario_name, void_header))
				{
					g_active_map_is_mcc = true;
					_snprintf_s(g_load_display_name, sizeof(g_load_display_name), _TRUNCATE, "%s", scenario_name ? scenario_name : "");
					g_load_bytes_read = 0;
					g_load_est_bytes = 32ULL * 1024ULL * 1024ULL;
					if (!vk_renderer_is_loading_active())
						vk_renderer_loading_begin(g_load_display_name, "OPENING MCC MAP...");
					else
						vk_renderer_loading_update(g_load_display_name, 0.16f, "OPENING MCC MAP...");
					return true;
				}
			}
			return false;
		}
	}
	if (mcc_content_is_map_open()) mcc_content_close_map();
	g_active_map_is_mcc = false;
	char const *display_name = hdr ? hdr->name.get_string() : scenario_name;
	port_set_current_map(display_name);
	_snprintf_s(g_load_display_name, sizeof(g_load_display_name), _TRUNCATE, "%s", display_name ? display_name : "");
	g_load_bytes_read = 0;
	uint64_t est = hdr ? ((uint64_t)hdr->total_tags_size * 2ULL) : (32ULL * 1024ULL * 1024ULL);
	if (est < 16ULL * 1024ULL * 1024ULL) est = 16ULL * 1024ULL * 1024ULL;
	if (est > 64ULL * 1024ULL * 1024ULL) est = 64ULL * 1024ULL * 1024ULL;
	g_load_est_bytes = est;
	if (!vk_renderer_is_loading_active())
		vk_renderer_loading_begin(g_load_display_name, "OPENING MAP CACHE...");
	else
		vk_renderer_loading_update(g_load_display_name, 0.16f, "OPENING MAP CACHE...");
	return true;
}

void cache_file_close(void)
{
	/* Drain in-flight async reads before closing handles or freeing buffers */
	oh2_async_io_drain_all();
	port_config const *cfg = port_get_config();
	if (vk_renderer_is_initialized() && !(cfg && cfg->headless))
	{
		if (!vk_renderer_is_loading_active())
		{
			vk_renderer_loading_begin(g_load_display_name, "UNLOADING PREVIOUS LEVEL...");
		}
		else
		{
			vk_renderer_loading_update(g_load_display_name, 0.08f, "UNLOADING MAP CACHE...");
		}
	}
	if (g_cache_io_cs_init) EnterCriticalSection(&g_cache_io_cs);
	if (g_active_map_is_mcc || mcc_content_is_map_open())
	{
		mcc_content_close_map();
	}
	g_active_map_is_mcc = false;
	if (g_active_map.open && g_active_map.host_handle != INVALID_HANDLE_VALUE)
	{
		CloseHandle(g_active_map.host_handle);
	}
	memset(&g_active_map, 0, sizeof(g_active_map));
	g_active_map.host_handle = INVALID_HANDLE_VALUE;
	if (g_cache_io_cs_init) LeaveCriticalSection(&g_cache_io_cs);
}

struct s_async_cache_read_ctx
{
	long offset;
	long size;
	void *buffer;
	long volatile *bytes_read;
	bool volatile *completion_flag;
	bool use_mcc;
};

static oh2_async_result async_cache_read_cb(void *raw_ctx)
{
	s_async_cache_read_ctx const *ctx = (s_async_cache_read_ctx const *)raw_ctx;
	if (!ctx) return OH2_ASYNC_DONE;

	long got = 0;
	if (g_cache_io_cs_init) EnterCriticalSection(&g_cache_io_cs);
	if (ctx->use_mcc)
	{
		long total = 0;
		BYTE *dst = (BYTE *)ctx->buffer;
		while (total < ctx->size)
		{
			long want = ctx->size - total;
			long step_got = 0;
			mcc_content_read_virtual(ctx->offset + total, want, dst + total, &step_got);
			if (step_got <= 0) break;
			total += step_got;
			if (step_got < want) break;
		}
		got = total;
	}
	else
	{
		e_shared_resource_database_type shared = cache_file_offset_get_shared_type(ctx->offset);
		long raw_offset = cache_file_offset_make_not_shared(ctx->offset);
		s_native_map_slot *slot = (shared == _shared_resource_database_type_none)
			? &g_active_map
			: ensure_shared_slot(shared);
		read_slot(slot, raw_offset, ctx->size, ctx->buffer, &got);
	}
	if (g_cache_io_cs_init) LeaveCriticalSection(&g_cache_io_cs);

	if (ctx->bytes_read) *ctx->bytes_read = got;
	if (ctx->completion_flag) *ctx->completion_flag = true;
	return OH2_ASYNC_DONE;
}

long cache_file_read_ex(long, long offset, long size, void *buffer, long volatile *bytes_read, bool volatile *completion_flag_reference, e_async_category category, e_async_priority priority)
{
	if (size < 0 || (size > 0 && !buffer))
	{
		if (bytes_read) *bytes_read = 0;
		if (completion_flag_reference) *completion_flag_reference = true;
		return 0;
	}
	long total_got = 0;
	long last_task_id = 1;
	bool const loading_active = vk_renderer_is_loading_active();
	long const k_chunk = 1 * 1024 * 1024;
	BYTE *dst = (BYTE *)buffer;
	bool const use_mcc = g_active_map_is_mcc;

	while (total_got < size)
	{
		long want = size - total_got;
		if (loading_active && want > k_chunk) want = k_chunk;

		volatile long step_got = 0;
		s_async_cache_read_ctx ctx;
		ctx.offset = offset + total_got;
		ctx.size = want;
		ctx.buffer = dst ? (dst + total_got) : NULL;
		ctx.bytes_read = &step_got;
		ctx.completion_flag = NULL;
		ctx.use_mcc = use_mcc;

		if (oh2_async_io_is_running())
		{
			volatile bool done = false;
			long task_id = oh2_async_io_submit((int)priority, (int)category, async_cache_read_cb, &ctx, (uint32_t)sizeof(ctx), &done);
			if (task_id > 0)
			{
				oh2_async_io_wait(&done);
				last_task_id = task_id;
			}
			else
			{
				async_cache_read_cb(&ctx);
			}
		}
		else
		{
			async_cache_read_cb(&ctx);
		}

		long got = step_got;
		if (got > 0)
		{
			total_got += got;
			if (loading_active)
			{
				update_loading_read_progress((size_t)got);
			}
		}
		if (got < want) break;
	}

	if (bytes_read) *bytes_read = total_got;
	if (completion_flag_reference) *completion_flag_reference = true;
	return last_task_id;
}

void cache_file_block_until_not_busy(void)
{
	oh2_async_io_drain_all();
}

bool cache_files_copy_map_start_only(char const *, e_cache_file_load_action) { return true; }
bool cache_files_copy_map(char const *, e_cache_file_load_action) { return true; }
void cache_files_copy_stop(char const *)
{
	if (g_active_copy_task_id > 0)
	{
		oh2_async_io_cancel(g_active_copy_task_id);
		oh2_async_io_wait(&g_active_copy_done);
		g_active_copy_task_id = -1;
	}
}

e_cache_file_load_action cache_files_get_load_action(char const *) { return _cache_file_load_action_none; }

e_cache_file_status cache_files_get_file_status(char const *)
{
	return _cache_file_loaded;
}

void cache_file_copy_texture_cache_termination_proc(void *, void *) {}
void cache_file_map_clear_all_failures(void) {}

char const *shared_database_type_get_string(e_shared_resource_database_type database_type)
{
	switch (database_type)
	{
	case _shared_resource_database_type_ui: return "mainmenu";
	case _shared_resource_database_type_multiplayer: return "shared";
	case _shared_resource_database_type_single_player: return "single_player_shared";
	default: return "none";
	}
}

void cache_files_copy_do_work(void) {}
bool cache_files_copy_in_progress(void) { return g_active_copy_task_id > 0 && !g_active_copy_done; }
real cache_files_individual_map_progress(char const *) { return cache_files_copy_in_progress() ? 0.5f : 1.0f; }
void cache_files_copy_halt(void)
{
	cache_files_copy_stop(NULL);
}

long cache_file_get_maximum_size(e_scenario_type scenario_type)
{
	switch (scenario_type)
	{
	case _scenario_type_solo: return 0x11800000;
	case _scenario_type_multiplayer: return 0x05000000;
	case _scenario_type_main_menu: return 0x05000000;
	case _scenario_type_multiplayer_shared: return 0x0B400000;
	case _scenario_type_single_player_shared: return 0x20800000;
	default: return 0x20800000;
	}
}

long cache_file_round_up_read_size(long size)
{
	if (size <= 0) return 0;
	if (size > LONG_MAX - 511) return -1;
	return (size + 511) & ~511;
}
