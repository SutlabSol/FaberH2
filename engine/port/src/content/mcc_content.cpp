#include "cseries/cseries.h"
#define private public
#define protected public
#include "physics/havok_tag_shapes.h"
#include "physics/physics_model_definitions.h"
#undef protected
#undef private
#include "effects/effect_definitions.h"
#define private public
#define protected public
#include "effects/particle_property_definitions.h"
#include "effects/particle_system_definitions.h"
#include "effects/particle_definitions.h"
#undef protected
#undef private
#include "physics/collision_bsp_definitions.h"
#include "physics/collision_model_definitions.h"
#include "units/vehicle_definitions.h"
#include "units/biped_definitions.h"
#include "creatures/creature_definitions.h"
#include "bitmaps/bitmap_group.h"
#include "bitmaps/bitmaps.h"
#include "cache/cache_files.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "port/xbox_tu15_string_ids.h"
#include "objects/object_scenario_definitions.h"
#include "models/render_model_definitions.h"
#include "structures/structure_bsp_definitions.h"
#include "scenario/scenario.h"
#include "scenario/scenario_kill_trigger_volumes.h"
#include "creatures/creatures.h"
#include "devices/devices.h"
#include "devices/device_controls.h"
#include "devices/device_light_fixtures.h"
#include "devices/device_machines.h"
#include "items/equipment.h"
#include "items/weapon_scenario_definitions.h"
#include "objects/crates.h"
#include "objects/scenery_definitions.h"
#include "scenario/scenario_lights.h"
#include "sound/sound_scenery.h"
#include "units/bipeds.h"
#include "units/vehicles.h"
#include "ai/squads.h"
#include "hs/hs.h"
#include "hs/hs_runtime.h"
#include "interface/user_interface.h"
#include "interface/user_interface_widget_group.h"
#include "interface/user_interface_widget_window.h"
#include "interface/user_interface_widget_list.h"
#include "interface/user_interface_widget_button.h"
#include "interface/user_interface_text_block.h"
#include "interface/user_interface_bitmap_block.h"
#include "interface/user_interface_hud_block.h"
#include "interface/user_interface_player_widget.h"
#include "interface/user_interface_model_block.h"
#include "tag_files/tag_group_tags.h"

#include <stddef.h>

#define OPENH2_RAW_WIN32_FILE_IO
#include <xtl.h>
#include <zlib.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

/* ---------- MCC H2C v13 binary format constants */

enum
{
	k_mcc_map_header_size = 0x380,
	k_mcc_map_version = 13,
	k_mcc_game_id_halo2 = 0x201,
	k_mcc_shared_map_vaddr_base = 0x03200000u,
	k_xbox_physical_tag_base = 0x80061000u,
	k_mcc_bitmap_group_size = 0x50,
	k_mcc_bitmap_data_size = 0xA8,
	k_mcc_wgit_header_size = 0x70,
	k_mcc_shad_header_size = 0x5C,
	k_mcc_lsnd_header_size = 0x34,
	k_mcc_snd_header_size = 0x1C,
	k_mcc_max_debug_tags = 32768,
	k_mcc_max_debug_name_buf = 2560000,
	k_mcc_max_string_id_count = 65536,
	k_mcc_max_string_id_buf = 524288,
	k_mcc_tag_arena_reserve = 0x00800000u, /* 8 MB conversion arena for adapted structs */
	k_mcc_max_virtual_tag_size = 0x08000000u /* 128 MB safety cap inside expanded native physical arena */
};

#pragma pack(push, 1)
struct s_mcc_chunk_entry
{
	uint32_t compressed_size;
	uint32_t file_offset;
};

struct s_mcc_map_header
{
	uint32_t header_signature;        /* 0x000 'head' */
	int32_t  version;                 /* 0x004 13 */
	uint32_t uncompressed_size;       /* 0x008 */
	uint8_t  engine;                  /* 0x00C (0x01 for H2C) */
	uint8_t  engine_pad_00d[3];       /* 0x00D..0x00F */
	uint32_t tags_offset;             /* 0x010 */
	uint32_t tags_size;               /* 0x014 */
	int16_t  scenario_type;           /* 0x018 (verified vs 1.3248.0.0 cache_file_header.h) */
	uint8_t  pad_01a[2];              /* 0x01A..0x01B */
	uint16_t flags;                   /* 0x01C bit0=compressed, bit2=shared_tags, bit4=suppresses_callbacks */
	uint8_t  uses_shared_map_flags;   /* 0x01E */
	uint8_t  reserved_01f;            /* 0x01F */
	uint32_t tag_name_count;          /* 0x020 */
	uint32_t tag_name_data_offset;    /* 0x024 */
	uint32_t tag_name_data_size;      /* 0x028 */
	uint32_t tag_name_index_offset;   /* 0x02C */
	uint32_t string_id_count;         /* 0x030 */
	uint32_t string_id_data_offset;   /* 0x034 */
	uint32_t string_id_data_size;     /* 0x038 */
	uint32_t string_id_index_offset;  /* 0x03C */
	uint8_t  pad_040[0x04];           /* 0x040..0x043 */
	int32_t  minor_version_number;    /* 0x044 */
	uint8_t  pad_048[0x48];           /* 0x048..0x08F */
	char     build_number[32];        /* 0x090 */
	char     name[32];                /* 0x0B0 */
	char     tag_path[256];           /* 0x0D0 */
	uint8_t  pad_1d0[0x100];          /* 0x1D0..0x2CF */
	uint32_t tags_virtual_base;       /* 0x2D0 */
	uint32_t tags_header_size;        /* 0x2D4 */
	uint32_t tag_data_size;           /* 0x2D8 */
	uint8_t  pad_2dc[0x08];           /* 0x2DC..0x2E3 */
	uint32_t language_packs_offset;   /* 0x2E4 */
	uint32_t language_packs_size;     /* 0x2E8 */
	uint32_t custom_sound_gestalt_idx;/* 0x2EC */
	uint32_t geometry_data_offset;    /* 0x2F0 */
	uint32_t geometry_data_size;      /* 0x2F4 */
	uint8_t  pad_2f8[0x04];           /* 0x2F8..0x2FB */
	uint32_t checksum;                /* 0x2FC */
	uint8_t  pad_300[0x08];           /* 0x300..0x307 */
	uint32_t chunk_max_size;          /* 0x308 0x40000 */
	uint32_t data_start;              /* 0x30C 0x380 */
	uint32_t chunk_table_offset;      /* 0x310 */
	uint32_t chunk_count;             /* 0x314 */
	uint8_t  pad_318[0x64];           /* 0x318..0x37B */
	uint32_t footer_signature;        /* 0x37C 'foot' */
};

struct s_mcc_tags_header
{
	uint32_t tag_groups_off;
	uint32_t tag_group_count;
	uint32_t tag_instances_off;
	uint32_t scenario_tag_index;
	uint32_t game_globals_tag_index;
	uint32_t tags_checksum;
	uint32_t tag_count;
	uint32_t signature; /* 'tags' */
};

struct s_mcc_tag_instance
{
	uint32_t group_tag;
	uint32_t tag_index;
	uint32_t address;
	uint32_t size;
};

struct s_mcc_bitmap_data
{
	uint32_t signature;          /* 0x00 'bitm' */
	int16_t  width;              /* 0x04 */
	int16_t  height;             /* 0x06 */
	int8_t   depth;              /* 0x08 */
	uint8_t  more_flags;         /* 0x09 */
	int16_t  type;               /* 0x0A */
	int16_t  format;             /* 0x0C */
	uint16_t flags;              /* 0x0E */
	int16_t  reg_x;              /* 0x10 */
	int16_t  reg_y;              /* 0x12 */
	int16_t  mipmap_count;       /* 0x14 */
	uint8_t  lod_bias;           /* 0x16 */
	uint8_t  usage;              /* 0x17 */
	uint32_t unknown18;          /* 0x18 */
	uint32_t owner_tag_index;    /* 0x1C */
	uint32_t reserved_20[6];     /* 0x20..0x37 */
	uint32_t tex_offset[3];      /* 0x38..0x43 */
	int32_t  cache_block[3];     /* 0x44..0x4F */
	uint32_t tex_comp_size[3];   /* 0x50..0x5B */
	uint8_t  rest[0x4C];         /* 0x5C..0xA7 */
};
#pragma pack(pop)

static_assert(sizeof(s_mcc_map_header) == k_mcc_map_header_size, "s_mcc_map_header size mismatch");
static_assert(sizeof(s_mcc_bitmap_data) == k_mcc_bitmap_data_size, "s_mcc_bitmap_data size mismatch");

struct s_xbox_vehicle_phantom_shape_definition
{
	c_list_shape list_shape;
	long multisphere_count;
	unsigned long flags;
	long pad[2];
	real_rectangle3d aabb_phantom_rectange;
	c_multi_sphere_shape multisphere_shapes[4];
};

static_assert(sizeof(vehicle_definition) == 0x300, "vehicle_definition size mismatch");
static_assert(offsetof(vehicle_definition, vehicle.physics.phantom_shapes) == 0x2F8, "vehicle_definition phantom_shapes offset mismatch");
static_assert(sizeof(biped_definition) == 0x314, "biped_definition size mismatch");
static_assert(offsetof(biped_definition, biped.physics.dead_spheres) == 0x284, "biped_definition dead_spheres offset mismatch");
static_assert(offsetof(biped_definition, biped.physics.pills) == 0x28C, "biped_definition pills offset mismatch");
static_assert(offsetof(biped_definition, biped.physics.spheres) == 0x294, "biped_definition spheres offset mismatch");
static_assert(offsetof(creature_definition, creature.physics.dead_spheres) == 0xF4, "creature_definition dead_spheres offset mismatch");
static_assert(offsetof(creature_definition, creature.physics.pills) == 0xFC, "creature_definition pills offset mismatch");
static_assert(offsetof(creature_definition, creature.physics.spheres) == 0x104, "creature_definition spheres offset mismatch");
static_assert(sizeof(hs_syntax_node) == 20, "hs_syntax_node size mismatch");
static_assert(offsetof(scenario, hs_string_constants) == 0x1B0, "scenario hs_string_constants offset mismatch");
static_assert(offsetof(scenario, hs_scripts) == 0x1B8, "scenario hs_scripts offset mismatch");
static_assert(offsetof(scenario, hs_globals) == 0x1C0, "scenario hs_globals offset mismatch");
static_assert(offsetof(scenario, hs_syntax_datums) == 0x238, "scenario hs_syntax_datums offset mismatch");
static_assert(sizeof(collision_model_definition) == 0x34, "collision_model_definition size mismatch");
static_assert(offsetof(collision_model_definition, flags) == 0x10, "collision_model_definition flags offset mismatch");
static_assert(offsetof(collision_model_definition, materials) == 0x14, "collision_model_definition materials offset mismatch");
static_assert(offsetof(collision_model_definition, regions) == 0x1C, "collision_model_definition regions offset mismatch");
static_assert(offsetof(collision_model_definition, pathfinding_spheres) == 0x24, "collision_model_definition pathfinding_spheres offset mismatch");
static_assert(offsetof(collision_model_definition, nodes) == 0x2C, "collision_model_definition nodes offset mismatch");
static_assert(sizeof(collision_model_region) == 0x0C, "collision_model_region size mismatch");
static_assert(offsetof(collision_model_region, permutations) == 0x04, "collision_model_region permutations offset mismatch");
static_assert(sizeof(collision_model_permutation) == 0x14, "collision_model_permutation size mismatch");
static_assert(offsetof(collision_model_permutation, bsps) == 0x04, "collision_model_permutation bsps offset mismatch");
static_assert(offsetof(collision_model_permutation, bsp_physics) == 0x0C, "collision_model_permutation bsp_physics offset mismatch");
static_assert(sizeof(collision_model_bsp) == 0x44, "collision_model_bsp size mismatch");
static_assert(offsetof(collision_model_bsp, bsp) == 0x04, "collision_model_bsp bsp offset mismatch");
static_assert(sizeof(collision_model_pathfinding_sphere) == 0x14, "collision_model_pathfinding_sphere size mismatch");
static_assert(sizeof(bsp3d_node) == 8, "bsp3d_node size mismatch");
static_assert(sizeof(real_plane3d) == 16, "real_plane3d size mismatch");
static_assert(sizeof(collision_leaf) == 4, "collision_leaf size mismatch");
static_assert(sizeof(bsp2d_reference) == 4, "bsp2d_reference size mismatch");
static_assert(sizeof(bsp2d_node) == 16, "bsp2d_node size mismatch");
static_assert(sizeof(collision_surface) == 8, "collision_surface size mismatch");
static_assert(sizeof(collision_edge) == 12, "collision_edge size mismatch");
static_assert(sizeof(collision_vertex) == 16, "collision_vertex size mismatch");

struct s_mcc_bitmap_resource
{
	uint32_t tex_offset;
	uint32_t tex_comp_size;
	int16_t  width;
	int16_t  height;
	int16_t  format;
	int16_t  mipmap_count;
	float    hud_draw_scale; /* 0.5f for MCC 2x HD HUD bitmaps, 1.0f otherwise */
	float    ui_draw_scale;  /* 0.5f for MCC 2x HD wgit/menu UI bitmaps, 1.0f otherwise */
};

struct s_mcc_virtual_region
{
	long voffset;
	std::vector<uint8_t> data;
};

struct s_mcc_sound_chunk_desc
{
	uint32_t dat_offset;
	uint32_t dat_size;
	uint32_t uncompressed_size;
	uint32_t sample_rate_hz;
	uint8_t  mcc_compression; /* 1=xbox_adpcm, 3=pcm16le, 4=wma, 5=opus */
	uint8_t  mcc_encoding;    /* 0=mono, 1=stereo, 2=codec, 3=4ch */
	uint8_t  dat_file_id;     /* e_mcc_sound_dat_file */
	uint8_t  pad;
};

/* Static zeroed sentinel assigned to MCC bitmap_data::hardware_format alongside
 * hardware_format_lruv_age = LONG_MAX so Halo 2's texture cache fast path succeeds
 * immediately for HUD/UI/water checks while rasterizer_native reads textures.dat.
 * Sized >= max(sizeof(D3DBaseTexture), 32) so bink magic inspection is memory-safe.
 */
static uint32_t const k_mcc_dummy_hw_texture[8] = { 0 };
static_assert(sizeof(k_mcc_dummy_hw_texture) >= sizeof(D3DBaseTexture), "k_mcc_dummy_hw_texture too small");

struct s_mcc_state
{
	bool active;
	bool map_open;
	char root_dir[512];
	char maps_dir[512];
	char fonts_dir[512];
	char textures_dat_path[512];
	HANDLE textures_dat_handle;
	CRITICAL_SECTION io_lock;
	bool lock_init;

	/* Cached shared maps */
	std::vector<uint8_t> ui_shared_raw;
	std::vector<uint8_t> mp_shared_raw;
	std::vector<uint8_t> sp_shared_raw;

	/* Raw map-local resource/geometry section [0, mh->tags_offset) containing 'blkh' geometry blocks */
	std::vector<uint8_t> active_map_resources;

	/* Active synthesized v8 virtual map image */
	s_cache_file_header v8_header;
	std::vector<uint8_t> v8_tags_header_block;
	std::vector<uint8_t> v8_tag_data_block;
	std::vector<uint8_t> v8_string_id_index;
	std::vector<uint8_t> v8_string_id_data;
	std::vector<uint8_t> v8_tag_name_index;
	std::vector<uint8_t> v8_tag_name_data;
	std::vector<uint8_t> v8_bsp_block;
	std::vector<uint8_t> v8_lang_block;

	long off_tags_header;
	long off_tag_data;
	long off_string_id_index;
	long off_string_id_data;
	long off_tag_name_index;
	long off_tag_name_data;
	long off_lang_block;
	long off_bsp_block;

	uint32_t loaded_tag_count;
	std::unordered_map<uint32_t, s_mcc_bitmap_resource> bitmap_resources;
	/* Persistent MCC multiplayer map preview bitmaps loaded from MCC mainmenu.map (survive map open/close). */
	bool mp_previews_loaded;
	std::unordered_map<std::string, bitmap_data> mp_preview_bitmaps;
	std::unordered_map<uintptr_t, s_mcc_bitmap_resource> preview_bitmap_resources;
	std::unordered_map<std::string, HANDLE> sound_dat_handles;
	std::vector<s_mcc_sound_chunk_desc> sound_chunks;
	std::unordered_map<uint32_t, uint32_t> xbox_to_mcc_sid;
	std::unordered_map<uint32_t, uint32_t> mcc_to_xbox_sid;
};

static s_mcc_state g_mcc = {};

static void ensure_mcc_lock(void)
{
	if (!g_mcc.lock_init)
	{
		InitializeCriticalSection(&g_mcc.io_lock);
		g_mcc.lock_init = true;
	}
}

static bool dir_has_mcc_halo2(char const *dir)
{
	if (!dir || !dir[0]) return false;
	char probe[600];
	_snprintf_s(probe, sizeof(probe), _TRUNCATE, "%s\\h2_maps_win64_dx11\\mainmenu.map", dir);
	DWORD attrs = GetFileAttributesA(probe);
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void extract_vdf_paths(char const *vdf_path, std::vector<std::string> &out_paths)
{
	FILE *f = NULL;
	if (fopen_s(&f, vdf_path, "rb") != 0 || !f) return;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 1024 * 1024) { fclose(f); return; }
	std::string text((size_t)sz, '\0');
	fread(&text[0], 1, (size_t)sz, f);
	fclose(f);

	size_t pos = 0;
	while ((pos = text.find("\"path\"", pos)) != std::string::npos)
	{
		pos += 6;
		size_t q1 = text.find('"', pos);
		if (q1 == std::string::npos) break;
		size_t q2 = text.find('"', q1 + 1);
		if (q2 == std::string::npos) break;
		std::string raw = text.substr(q1 + 1, q2 - q1 - 1);
		std::string clean;
		for (size_t i = 0; i < raw.size(); i++)
		{
			if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\')
			{
				clean.push_back('\\');
				i++;
			}
			else clean.push_back(raw[i]);
		}
		out_paths.push_back(clean);
		pos = q2 + 1;
	}
}

static bool normalize_mcc_halo2_root(char const *input, char *out, size_t out_size);

bool mcc_content_auto_detect(char *out_halo2_dir, size_t out_size)
{
	if (!out_halo2_dir || out_size == 0) return false;
	out_halo2_dir[0] = '\0';

	/* 1. Explicit FaberOnline / user environment overrides first */
	char const *env_vars[] = { "HALO_MCC_H2_MAPS", "HALO_MCC_ROOT" };
	for (size_t e = 0; e < sizeof(env_vars) / sizeof(env_vars[0]); e++)
	{
		char env_val[600] = "";
		DWORD n = GetEnvironmentVariableA(env_vars[e], env_val, (DWORD)sizeof(env_val));
		if (n > 0 && n < sizeof(env_val))
		{
			char norm[600] = "";
			if (normalize_mcc_halo2_root(env_val, norm, sizeof(norm)))
			{
				_snprintf_s(out_halo2_dir, out_size, _TRUNCATE, "%s", norm);
				return true;
			}
			char sub_h2[640] = "";
			_snprintf_s(sub_h2, sizeof(sub_h2), _TRUNCATE, "%s\\halo2", env_val);
			if (normalize_mcc_halo2_root(sub_h2, norm, sizeof(norm)))
			{
				_snprintf_s(out_halo2_dir, out_size, _TRUNCATE, "%s", norm);
				return true;
			}
		}
	}

	/* 2. Sibling GAME MAPS folder candidates relative to exe */
	{
		char exe_dir[512] = "";
		DWORD en = GetModuleFileNameA(NULL, exe_dir, (DWORD)sizeof(exe_dir));
		if (en > 0 && en < sizeof(exe_dir))
		{
			char *sl = strrchr(exe_dir, '\\');
			if (sl) *sl = '\0';
			char const *rel_cands[] = {
				"..\\..\\GAME MAPS\\mcc_maps",
				"..\\..\\GAME MAPS\\mcc_h2_maps",
				"..\\GAME MAPS\\mcc_maps",
				"GAME MAPS\\mcc_maps"
			};
			for (size_t r = 0; r < sizeof(rel_cands) / sizeof(rel_cands[0]); r++)
			{
				char cand[640] = "";
				char norm[640] = "";
				_snprintf_s(cand, sizeof(cand), _TRUNCATE, "%s\\%s", exe_dir, rel_cands[r]);
				if (normalize_mcc_halo2_root(cand, norm, sizeof(norm)))
				{
					_snprintf_s(out_halo2_dir, out_size, _TRUNCATE, "%s", norm);
					return true;
				}
			}
		}
	}

	char const *direct_candidates[] = {
		"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Halo The Master Chief Collection\\halo2",
		"C:\\Program Files\\Steam\\steamapps\\common\\Halo The Master Chief Collection\\halo2",
		"D:\\SteamLibrary\\steamapps\\common\\Halo The Master Chief Collection\\halo2",
		"E:\\SteamLibrary\\steamapps\\common\\Halo The Master Chief Collection\\halo2",
		"C:\\XboxGames\\Halo- The Master Chief Collection\\Content\\halo2",
		"C:\\XboxGames\\Halo The Master Chief Collection\\Content\\halo2",
		"D:\\XboxGames\\Halo- The Master Chief Collection\\Content\\halo2",
		"D:\\XboxGames\\Halo The Master Chief Collection\\Content\\halo2",
		"E:\\XboxGames\\Halo- The Master Chief Collection\\Content\\halo2",
		"E:\\XboxGames\\Halo The Master Chief Collection\\Content\\halo2"
	};
	for (size_t i = 0; i < sizeof(direct_candidates) / sizeof(direct_candidates[0]); i++)
	{
		if (dir_has_mcc_halo2(direct_candidates[i]))
		{
			_snprintf_s(out_halo2_dir, out_size, _TRUNCATE, "%s", direct_candidates[i]);
			return true;
		}
	}

	/* Query Steam registry path and scan libraryfolders.vdf */
	HKEY hkey = NULL;
	char steam_path[512] = "";
	DWORD steam_len = sizeof(steam_path);
	DWORD type = 0;
	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", 0, KEY_READ, &hkey) == ERROR_SUCCESS ||
		RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", 0, KEY_READ, &hkey) == ERROR_SUCCESS)
	{
		RegQueryValueExA(hkey, "InstallPath", NULL, &type, (LPBYTE)steam_path, &steam_len);
		RegCloseKey(hkey);
	}

	if (steam_path[0])
	{
		char vdf[600];
		_snprintf_s(vdf, sizeof(vdf), _TRUNCATE, "%s\\steamapps\\libraryfolders.vdf", steam_path);
		std::vector<std::string> libs;
		libs.push_back(steam_path);
		extract_vdf_paths(vdf, libs);
		for (auto const &lib : libs)
		{
			char cand[600];
			_snprintf_s(cand, sizeof(cand), _TRUNCATE, "%s\\steamapps\\common\\Halo The Master Chief Collection\\halo2", lib.c_str());
			if (dir_has_mcc_halo2(cand))
			{
				_snprintf_s(out_halo2_dir, out_size, _TRUNCATE, "%s", cand);
				return true;
			}
		}
	}

	return false;
}

static bool normalize_mcc_halo2_root(char const *input, char *out, size_t out_size)
{
	if (!input || !input[0] || !out || out_size == 0) return false;
	out[0] = '\0';

	char stripped[512] = "";
	mcc_strip_maps_subdir(input, stripped, sizeof(stripped));

	/* 1. Try raw trimmed path first */
	char trimmed[512] = "";
	size_t len = strlen(input);
	while (len > 0 && (input[len - 1] == '\\' || input[len - 1] == '/'))
	{
		if (len == 3 && input[1] == ':') break;
		len--;
	}
	if (len >= sizeof(trimmed)) len = sizeof(trimmed) - 1;
	memcpy(trimmed, input, len);
	trimmed[len] = '\0';

	if (dir_has_mcc_halo2(trimmed))
	{
		_snprintf_s(out, out_size, _TRUNCATE, "%s", trimmed);
		return true;
	}
	/* 2. Try stripping trailing \h2_maps_win64_dx11 */
	if (stripped[0] && dir_has_mcc_halo2(stripped))
	{
		_snprintf_s(out, out_size, _TRUNCATE, "%s", stripped);
		return true;
	}
	/* 3. Try appending \halo2 if caller passed MCC root */
	char sub[512] = "";
	_snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s\\halo2", trimmed);
	if (dir_has_mcc_halo2(sub))
	{
		_snprintf_s(out, out_size, _TRUNCATE, "%s", sub);
		return true;
	}
	return false;
}

bool mcc_content_initialize(char const *halo2_dir)
{
	ensure_mcc_lock();
	mcc_content_shutdown();

	char normalized_dir[512] = "";
	if (!halo2_dir || !normalize_mcc_halo2_root(halo2_dir, normalized_dir, sizeof(normalized_dir)))
	{
		port_log("mcc_content: invalid MCC halo2 dir '%s'", halo2_dir ? halo2_dir : "<null>");
		return false;
	}
	if (_stricmp(normalized_dir, halo2_dir) != 0)
	{
		port_log("mcc_content: normalized MCC dir '%s' -> '%s'", halo2_dir, normalized_dir);
	}
	halo2_dir = normalized_dir;

	_snprintf_s(g_mcc.root_dir, sizeof(g_mcc.root_dir), _TRUNCATE, "%s", halo2_dir);
	_snprintf_s(g_mcc.maps_dir, sizeof(g_mcc.maps_dir), _TRUNCATE, "%s\\h2_maps_win64_dx11", halo2_dir);
	_snprintf_s(g_mcc.fonts_dir, sizeof(g_mcc.fonts_dir), _TRUNCATE, "%s\\h2_fonts", halo2_dir);
	_snprintf_s(g_mcc.textures_dat_path, sizeof(g_mcc.textures_dat_path), _TRUNCATE, "%s\\textures.dat", g_mcc.maps_dir);

	g_mcc.textures_dat_handle = CreateFileA(
		g_mcc.textures_dat_path,
		GENERIC_READ,
		FILE_SHARE_READ,
		NULL,
		OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
		NULL);

	g_mcc.active = true;
	port_log("mcc_content: ACTIVE root='%s' (textures.dat=%s)",
		g_mcc.root_dir,
		g_mcc.textures_dat_handle != INVALID_HANDLE_VALUE ? "open" : "missing");
	return true;
}

void mcc_content_shutdown(void)
{
	mcc_content_close_map();
	if (g_mcc.textures_dat_handle && g_mcc.textures_dat_handle != INVALID_HANDLE_VALUE)
	{
		CloseHandle(g_mcc.textures_dat_handle);
	}
	g_mcc.textures_dat_handle = INVALID_HANDLE_VALUE;
	for (auto &kv : g_mcc.sound_dat_handles)
	{
		if (kv.second && kv.second != INVALID_HANDLE_VALUE) CloseHandle(kv.second);
	}
	g_mcc.sound_dat_handles.clear();
	g_mcc.ui_shared_raw.clear();
	g_mcc.mp_shared_raw.clear();
	g_mcc.sp_shared_raw.clear();
	g_mcc.active = false;
}

bool mcc_content_is_active(void) { return g_mcc.active; }
bool mcc_content_is_map_open(void) { return g_mcc.active && g_mcc.map_open; }
char const *mcc_content_get_root_dir(void) { return g_mcc.root_dir; }
char const *mcc_content_get_maps_dir(void) { return g_mcc.maps_dir; }
char const *mcc_content_get_fonts_dir(void) { return g_mcc.fonts_dir; }
uint32_t mcc_content_get_loaded_tag_count(void) { return g_mcc.loaded_tag_count; }
uint32_t mcc_content_get_registered_bitmap_count(void) { return (uint32_t)g_mcc.bitmap_resources.size(); }

int mcc_content_list_maps(void)
{
	if (!g_mcc.active)
	{
		port_log("mcc_content_list_maps: MCC content not active");
		return 0;
	}
	char pattern[600];
	_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*.map", g_mcc.maps_dir);
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pattern, &fd);
	if (h == INVALID_HANDLE_VALUE) return 0;

	std::vector<std::pair<std::string, uint64_t>> maps;
	do
	{
		if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
		{
			uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
			maps.push_back({ fd.cFileName, sz });
		}
	} while (FindNextFileA(h, &fd));
	FindClose(h);

	std::sort(maps.begin(), maps.end());
	port_log("MCC Halo 2 Classic maps (%u found in %s):", (unsigned)maps.size(), g_mcc.maps_dir);
	for (auto const &m : maps)
	{
		port_log("  %-28s %7.2f MB", m.first.c_str(), (double)m.second / (1024.0 * 1024.0));
	}
	return (int)maps.size();
}

static bool checked_add_u32(uint32_t a, uint32_t b, uint32_t *out)
{
	uint64_t sum = (uint64_t)a + (uint64_t)b;
	if (sum > 0xFFFFFFFFULL) return false;
	if (out) *out = (uint32_t)sum;
	return true;
}

static bool checked_mul_u32(uint32_t a, uint32_t b, uint32_t *out)
{
	uint64_t prod = (uint64_t)a * (uint64_t)b;
	if (prod > 0xFFFFFFFFULL) return false;
	if (out) *out = (uint32_t)prod;
	return true;
}

static bool range_in_bounds(uint64_t off, uint64_t sz, uint64_t total)
{
	return off <= total && sz <= total - off;
}

static uint32_t const k_mcc_max_chunk_count = 16384u;
static uint32_t const k_mcc_max_chunk_size = 4u * 1024u * 1024u;
static uint32_t const k_mcc_max_decompressed_size = 512u * 1024u * 1024u;
static uint32_t const k_mcc_max_comp_read_size = 64u * 1024u * 1024u;

bool mcc_content_resolve_font_path(char const *xbox_path, char *out_host_path, size_t out_size)
{
	if (!g_mcc.active || !xbox_path || !out_host_path || out_size == 0) return false;

	char norm[512];
	_snprintf_s(norm, sizeof(norm), _TRUNCATE, "%s", xbox_path);
	for (char *ch = norm; *ch; ch++)
	{
		if (*ch == '/') *ch = '\\';
	}

	char const *p = norm;
	if ((p[0] == 'd' || p[0] == 'D') && p[1] == ':') p += 2;
	while (*p == '\\') p++;

	char const *sub = NULL;
	if (_strnicmp(p, "maps\\fonts\\", 11) == 0) sub = p + 11;
	else if (_strnicmp(p, "maps\\fonts", 10) == 0 && p[10] == '\0') sub = "";
	else if (_strnicmp(p, "fonts\\", 6) == 0) sub = p + 6;
	else if (_strnicmp(p, "fonts", 5) == 0 && p[5] == '\0') sub = "";
	else return false;

	if (sub[0])
	{
		if (strstr(sub, "..") != NULL || strchr(sub, ':') != NULL || strchr(sub, '\\') != NULL || strchr(sub, '/') != NULL)
		{
			return false;
		}
		_snprintf_s(out_host_path, out_size, _TRUNCATE, "%s\\%s", g_mcc.fonts_dir, sub);
	}
	else
	{
		_snprintf_s(out_host_path, out_size, _TRUNCATE, "%s", g_mcc.fonts_dir);
	}
	return true;
}

static bool extract_short_map_name(char const *scenario_or_path, char *out_name, size_t out_size)
{
	if (!scenario_or_path || !scenario_or_path[0]) return false;
	char const *base = strrchr(scenario_or_path, '\\');
	char const *fbase = strrchr(scenario_or_path, '/');
	if (fbase > base) base = fbase;
	base = base ? base + 1 : scenario_or_path;
	_snprintf_s(out_name, out_size, _TRUNCATE, "%s", base);
	size_t l = strlen(out_name);
	if (l > 4 && _stricmp(out_name + l - 4, ".map") == 0) out_name[l - 4] = '\0';
	return out_name[0] != '\0';
}

bool mcc_content_has_map(char const *scenario_or_short_name)
{
	if (!g_mcc.active) return false;
	char short_name[128];
	if (!extract_short_map_name(scenario_or_short_name, short_name, sizeof(short_name))) return false;
	char full[600];
	_snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s.map", g_mcc.maps_dir, short_name);
	DWORD attrs = GetFileAttributesA(full);
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool decompress_mcc_map_file(char const *full_path, std::vector<uint8_t> &out_data)
{
	HANDLE h = CreateFileA(full_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE)
	{
		port_log("mcc_content: cannot open '%s' (err=%lu)", full_path, GetLastError());
		return false;
	}

	LARGE_INTEGER fsz;
	if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < k_mcc_map_header_size)
	{
		CloseHandle(h);
		return false;
	}

	s_mcc_map_header hdr;
	DWORD got = 0;
	if (!ReadFile(h, &hdr, sizeof(hdr), &got, NULL) || got != sizeof(hdr))
	{
		CloseHandle(h);
		return false;
	}

	if (hdr.header_signature != k_cache_file_header_signature ||
		hdr.footer_signature != k_cache_file_footer_signature ||
		hdr.version != k_mcc_map_version)
	{
		port_log("mcc_content: invalid v13 header in '%s' (sig=0x%08X ver=%d foot=0x%08X)",
			full_path, hdr.header_signature, hdr.version, hdr.footer_signature);
		CloseHandle(h);
		return false;
	}

	if (hdr.chunk_count > k_mcc_max_chunk_count ||
		hdr.chunk_max_size > k_mcc_max_chunk_size ||
		hdr.uncompressed_size > k_mcc_max_decompressed_size)
	{
		port_log("mcc_content: v13 header exceeds safety caps in '%s'", full_path);
		CloseHandle(h);
		return false;
	}

	/* Uncompressed MCC v13 map fast-path (matches 1.3248.0.0 cache_file_header.h is_compressed()). */
	if (!mcc_header_is_compressed(hdr.flags, hdr.chunk_count))
	{
		if (fsz.QuadPart > (LONGLONG)k_mcc_max_decompressed_size)
		{
			port_log("mcc_content: uncompressed v13 map exceeds size cap in '%s'", full_path);
			CloseHandle(h);
			return false;
		}
		DWORD flat_size = (DWORD)fsz.QuadPart;
		out_data.clear();
		out_data.resize(flat_size);
		LARGE_INTEGER zero = {};
		SetFilePointerEx(h, zero, NULL, FILE_BEGIN);
		if (!ReadFile(h, out_data.data(), flat_size, &got, NULL) || got != flat_size)
		{
			port_log("mcc_content: short read on uncompressed v13 map '%s' (got=%lu need=%lu)",
				full_path, (unsigned long)got, (unsigned long)flat_size);
			CloseHandle(h);
			out_data.clear();
			return false;
		}
		CloseHandle(h);
		if (!range_in_bounds(hdr.tags_offset, hdr.tags_size, out_data.size()))
		{
			port_log("mcc_content: short uncompressed map '%s' (got=0x%X need=0x%llX)",
				full_path, (unsigned)out_data.size(), (unsigned long long)hdr.tags_offset + (unsigned long long)hdr.tags_size);
			out_data.clear();
			return false;
		}
		return true;
	}

	std::vector<s_mcc_chunk_entry> chunks(hdr.chunk_count);
	if (hdr.chunk_count > 0)
	{
		uint32_t tbl_bytes_u32 = 0;
		if (!checked_mul_u32(hdr.chunk_count, (uint32_t)sizeof(s_mcc_chunk_entry), &tbl_bytes_u32))
		{
			CloseHandle(h);
			return false;
		}
		OVERLAPPED ov = {};
		ov.Offset = hdr.chunk_table_offset;
		DWORD tbl_bytes = (DWORD)tbl_bytes_u32;
		if (!ReadFile(h, chunks.data(), tbl_bytes, &got, &ov) || got != tbl_bytes)
		{
			CloseHandle(h);
			return false;
		}
	}

	out_data.clear();
	out_data.reserve(std::min<uint32_t>(hdr.uncompressed_size, k_mcc_max_decompressed_size));
	out_data.resize(k_mcc_map_header_size);
	memcpy(out_data.data(), &hdr, k_mcc_map_header_size);

	std::vector<uint8_t> comp_buf;
	uint32_t init_dec = hdr.chunk_max_size ? hdr.chunk_max_size : 0x40000u;
	if (init_dec > k_mcc_max_chunk_size) init_dec = k_mcc_max_chunk_size;
	std::vector<uint8_t> dec_buf(init_dec);

	for (uint32_t i = 0; i < hdr.chunk_count; i++)
	{
		/* MCC v13 stores compressed_size as signed int32: negative means uncompressed raw bytes of length -scsz. */
		int32_t scsz = (int32_t)chunks[i].compressed_size;
		uint32_t coff = chunks[i].file_offset;
		if (scsz == 0) continue;

		if (scsz < 0)
		{
			uint64_t raw_sz64 = (uint64_t)(-(int64_t)scsz);
			if (raw_sz64 > k_mcc_max_comp_read_size || raw_sz64 > k_mcc_max_decompressed_size - out_data.size())
			{
				CloseHandle(h);
				return false;
			}
			uint32_t raw_sz = (uint32_t)raw_sz64;
			comp_buf.resize(raw_sz);
			OVERLAPPED ov = {};
			ov.Offset = coff;
			if (!ReadFile(h, comp_buf.data(), raw_sz, &got, &ov) || got != raw_sz)
			{
				CloseHandle(h);
				return false;
			}
			out_data.insert(out_data.end(), comp_buf.data(), comp_buf.data() + raw_sz);
			continue;
		}

		uint32_t csz = (uint32_t)scsz;
		if (csz > k_mcc_max_comp_read_size)
		{
			CloseHandle(h);
			return false;
		}
		comp_buf.resize(csz);
		OVERLAPPED ov = {};
		ov.Offset = coff;
		if (!ReadFile(h, comp_buf.data(), csz, &got, &ov) || got != csz)
		{
			CloseHandle(h);
			return false;
		}

		uLongf dest_len = (uLongf)dec_buf.size();
		int zres = uncompress(dec_buf.data(), &dest_len, comp_buf.data(), csz);
		if (zres == Z_OK)
		{
			if ((uint64_t)dest_len > k_mcc_max_decompressed_size - out_data.size())
			{
				CloseHandle(h);
				return false;
			}
			out_data.insert(out_data.end(), dec_buf.data(), dec_buf.data() + dest_len);
		}
		else if (zres == Z_BUF_ERROR)
		{
			uint64_t grown = (uint64_t)csz * 8ULL + 65536ULL;
			if (grown > k_mcc_max_chunk_size) grown = k_mcc_max_chunk_size;
			dec_buf.resize((size_t)grown);
			dest_len = (uLongf)dec_buf.size();
			if (uncompress(dec_buf.data(), &dest_len, comp_buf.data(), csz) == Z_OK)
			{
				if ((uint64_t)dest_len > k_mcc_max_decompressed_size - out_data.size())
				{
					CloseHandle(h);
					return false;
				}
				out_data.insert(out_data.end(), dec_buf.data(), dec_buf.data() + dest_len);
			}
			else
			{
				CloseHandle(h);
				return false;
			}
		}
		else
		{
			/* Positive-size chunks are strictly zlib-compressed (1.3248.0.0 cache_file_compress_windows.cpp).
			 * Never splice raw compressed bytes into the decompressed map stream.
			 */
			port_log("mcc_content: zlib error %d decompressing chunk %u/%u (csz=%u) in '%s'",
				zres, i, hdr.chunk_count, csz, full_path);
			CloseHandle(h);
			out_data.clear();
			return false;
		}
	}

	CloseHandle(h);
	if (!range_in_bounds(hdr.tags_offset, hdr.tags_size, out_data.size()))
	{
		port_log("mcc_content: short decompressed map '%s' (got=0x%X need=0x%llX)",
			full_path, (unsigned)out_data.size(), (unsigned long long)hdr.tags_offset + (unsigned long long)hdr.tags_size);
		return false;
	}
	return true;
}

static bool load_shared_map_cached(int scenario_type, std::vector<uint8_t> const **out_shared)
{
	*out_shared = NULL;
	if (scenario_type == _scenario_type_multiplayer)
	{
		if (g_mcc.mp_shared_raw.empty())
		{
			char path[600];
			_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\shared.map", g_mcc.maps_dir);
			if (!decompress_mcc_map_file(path, g_mcc.mp_shared_raw)) return false;
			port_log("mcc_content: cached shared.map (%u bytes decompressed)", (unsigned)g_mcc.mp_shared_raw.size());
		}
		*out_shared = &g_mcc.mp_shared_raw;
		return true;
	}
	if (scenario_type == _scenario_type_solo)
	{
		if (g_mcc.sp_shared_raw.empty())
		{
			char path[600];
			_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\single_player_shared.map", g_mcc.maps_dir);
			if (!decompress_mcc_map_file(path, g_mcc.sp_shared_raw)) return false;
			port_log("mcc_content: cached single_player_shared.map (%u bytes decompressed)", (unsigned)g_mcc.sp_shared_raw.size());
		}
		*out_shared = &g_mcc.sp_shared_raw;
		return true;
	}
	return false;
}

static inline uint32_t align_up_u32(uint32_t v, uint32_t a)
{
	return (v + (a - 1)) & ~(a - 1);
}

static inline long round_512(long v)
{
	return (v + 511) & ~511;
}

static bool is_valid_mcc_tag_ptr(
	uint32_t ptr,
	uint32_t shared_data_end,
	uint32_t map_vstart,
	uint32_t map_vend,
	uint32_t min_valid_low,
	uint32_t const *aligned_short_sids = NULL,
	size_t aligned_short_sid_count = 0,
	bool check_string_ids = true)
{
	if ((ptr & 3u) != 0) return false;
	if (check_string_ids)
	{
		if (aligned_short_sids && aligned_short_sid_count > 0)
		{
			/* Exact map string_id match: avoids 32 KB dead zones at 0x0100xxxx..0x0700xxxx on campaign maps. */
			if (mcc_is_aligned_short_string_id(ptr, aligned_short_sids, aligned_short_sid_count)) return false;
		}
		else
		{
			/* Fallback heuristic when a map has no valid string_id table. */
			if ((ptr & 0xFF000000u) != 0 && (ptr & 0x00FF0000u) == 0 && (ptr & 0x0000FFFFu) < 0x8000u) return false;
		}
	}
	if (shared_data_end > 0)
	{
		if (ptr >= min_valid_low && ptr < shared_data_end) return true;
		if (ptr >= map_vstart && ptr < map_vend) return true;
		return false;
	}
	return ptr >= min_valid_low && ptr < map_vend;
}

static uint32_t rebase_mcc_ptr(uint32_t ptr, uint32_t shared_end_aligned, uint32_t map_vbase)
{
	if (shared_end_aligned > 0)
	{
		if (ptr >= map_vbase)
		{
			return k_xbox_physical_tag_base + shared_end_aligned + (ptr - map_vbase);
		}
		return k_xbox_physical_tag_base + ptr;
	}
	return k_xbox_physical_tag_base + ptr;
}

/* Rebase tag_block / tag_data pointers inside a contiguous tag slice without shifting offsets.
 * Validates both (count/size) and target alignment/range against actual tag extents.
 */
static void rebase_tag_pointers_in_slice(
	uint8_t *dst_base,
	uint32_t slice_start_off,
	uint32_t slice_size,
	uint32_t shared_data_end,
	uint32_t shared_end_aligned,
	uint32_t map_vbase,
	uint32_t map_vstart,
	uint32_t map_vend,
	uint32_t min_valid_low,
	uint8_t const *skip_word,
	uint32_t skip_word_count,
	uint32_t const *aligned_short_sids,
	size_t aligned_short_sid_count)
{
	if (slice_size < 8) return;
	uint32_t limit = slice_start_off + slice_size - 8;
	for (uint32_t off = slice_start_off; off <= limit; off += 4)
	{
		if (skip_word)
		{
			uint32_t w0 = off >> 2;
			uint32_t w1 = (off + 4) >> 2;
			if (w0 < skip_word_count && skip_word[w0]) continue;
			if (w1 < skip_word_count && skip_word[w1]) continue;
		}
		uint32_t count_or_sz = 0;
		uint32_t ptr = 0;
		memcpy(&count_or_sz, dst_base + off, 4);
		memcpy(&ptr, dst_base + off + 4, 4);
		if (count_or_sz == 0 || count_or_sz > 0x00400000u) continue;
		if (!is_valid_mcc_tag_ptr(ptr, shared_data_end, map_vstart, map_vend, min_valid_low, aligned_short_sids, aligned_short_sid_count, true)) continue;

		uint32_t rebased = rebase_mcc_ptr(ptr, shared_end_aligned, map_vbase);
		memcpy(dst_base + off + 4, &rebased, 4);
	}
}

bool mcc_content_open_map(char const *scenario_name, void *out_v8_header)
{
	if (!g_mcc.active || !scenario_name) return false;
	mcc_content_close_map();

	char short_name[128];
	if (!extract_short_map_name(scenario_name, short_name, sizeof(short_name))) return false;

	char full_path[600];
	_snprintf_s(full_path, sizeof(full_path), _TRUNCATE, "%s\\%s.map", g_mcc.maps_dir, short_name);

	std::vector<uint8_t> map_raw;
	if (!decompress_mcc_map_file(full_path, map_raw))
	{
		return false;
	}

	s_mcc_map_header const *mh = (s_mcc_map_header const *)map_raw.data();
	s_mcc_tags_header const *mth = (s_mcc_tags_header const *)(map_raw.data() + mh->tags_offset);
	if (mth->signature != k_cache_file_tags_header_signature)
	{
		port_log("mcc_content: invalid tags signature in '%s'", short_name);
		return false;
	}

	/* Check if this map depends on shared.map / single_player_shared.map */
	bool uses_shared = false;
	uint32_t map_vbase = 0;
	uint32_t min_map_addr = 0xFFFFFFFFu;
	uint32_t max_map_end = 0;
	s_mcc_tag_instance const *minst = (s_mcc_tag_instance const *)(map_raw.data() + mh->tags_offset + mth->tag_instances_off);
	for (uint32_t i = 0; i < mth->tag_count; i++)
	{
		if (minst[i].address != 0)
		{
			if (minst[i].address < min_map_addr) min_map_addr = minst[i].address;
			uint32_t end = minst[i].address + minst[i].size;
			if (end > max_map_end) max_map_end = end;
		}
	}

	std::vector<uint8_t> const *shared_raw = NULL;
	uint32_t shared_tags_sz = 0;
	uint32_t shared_end_aligned = 0;
	uint32_t shared_inst_end = 0;
	uint32_t shared_tag_count = 0;
	uint32_t shared_inst_off = 0;
	bool relocate_tag_inst = false;
	uint32_t extra_inst_bytes = 0;

	/* Respect header flags bit 2 (_cache_file_shared_tags_bit), uses_shared_map_flags, and tags_virtual_base
	 * from 1.3248.0.0 cache_file_header.h / cache_files.cpp.
	 */
	uint32_t effective_vbase = mcc_resolve_map_vbase(mh->tags_virtual_base, k_mcc_shared_map_vaddr_base);
	if (mcc_should_use_shared_map(mh->flags, mh->uses_shared_map_flags, mh->scenario_type, min_map_addr, effective_vbase))
	{
		if (load_shared_map_cached(mh->scenario_type, &shared_raw) && shared_raw)
		{
			s_mcc_map_header const *sh = (s_mcc_map_header const *)shared_raw->data();
			s_mcc_tags_header const *sth = (s_mcc_tags_header const *)(shared_raw->data() + sh->tags_offset);
			if (mth->tag_count >= sth->tag_count && mth->tag_count <= k_mcc_max_debug_tags)
			{
				uint32_t merged_bytes = 0;
				uint32_t merged_end = 0;
				if (checked_mul_u32(mth->tag_count, 16u, &merged_bytes) &&
					checked_add_u32(sth->tag_instances_off, merged_bytes, &merged_end))
				{
					uses_shared = true;
					map_vbase = effective_vbase;
					shared_tags_sz = sh->tags_size;
					shared_end_aligned = align_up_u32(shared_tags_sz, 0x1000u);
					shared_tag_count = sth->tag_count;
					shared_inst_off = sth->tag_instances_off;
					shared_inst_end = align_up_u32(sth->tag_instances_off + sth->tag_count * 16u, 0x1000u);
					if (merged_end > shared_inst_end)
					{
						relocate_tag_inst = true;
						extra_inst_bytes = align_up_u32(merged_bytes, 16u) + 16u;
					}
				}
			}
		}
	}

	uint32_t self_inst_bytes = 0;
	uint32_t self_inst_end_raw = 0;
	uint32_t data_base_size = 0;
	uint32_t data_base_plus_extra = 0;
	uint32_t data_base_plus_reserve = 0;
	if (mth->tag_count > k_mcc_max_debug_tags ||
		!checked_mul_u32(mth->tag_count, 16u, &self_inst_bytes) ||
		!checked_add_u32(mth->tag_instances_off, self_inst_bytes, &self_inst_end_raw) ||
		self_inst_end_raw > mh->tags_size)
	{
		port_log("mcc_content: invalid tag instance table in '%s'", short_name);
		return false;
	}
	uint32_t self_inst_end = align_up_u32(self_inst_end_raw, 0x1000u);
	if (self_inst_end > mh->tags_size)
	{
		port_log("mcc_content: aligned tag instance header exceeds tags_size in '%s'", short_name);
		return false;
	}
	uint32_t hdr_block_size = uses_shared ? shared_inst_end : self_inst_end;
	if (uses_shared)
	{
		if (!checked_add_u32(shared_end_aligned, mh->tags_size, &data_base_size)) return false;
	}
	else
	{
		data_base_size = mh->tags_size;
	}
	if (!checked_add_u32(data_base_size, extra_inst_bytes, &data_base_plus_extra) ||
		!checked_add_u32(data_base_plus_extra, k_mcc_tag_arena_reserve, &data_base_plus_reserve))
	{
		port_log("mcc_content: tag buffer size overflow for '%s'", short_name);
		return false;
	}
	uint32_t total_tags_size = align_up_u32(data_base_plus_reserve, 0x1000u);
	if (total_tags_size > k_mcc_max_virtual_tag_size || hdr_block_size >= total_tags_size)
	{
		port_log("mcc_content: tag buffer too large for '%s' (0x%X)", short_name, total_tags_size);
		return false;
	}

	/* Build unified virtual tag buffer matching Xbox 0x80061000 address layout */
	std::vector<uint8_t> unified(total_tags_size, 0);
	uint32_t arena_start_off = align_up_u32(data_base_size, 16u);

	if (uses_shared)
	{
		s_mcc_map_header const *sh = (s_mcc_map_header const *)shared_raw->data();
		memcpy(unified.data(), shared_raw->data() + sh->tags_offset, shared_tags_sz);
		memcpy(unified.data() + shared_end_aligned, map_raw.data() + mh->tags_offset, mh->tags_size);

		/* Merge active map's non-null tag instances into the shared instance table.
		 * If a modded map adds tags beyond shared_inst_end, relocate the merged table past data_base_size.
		 */
		s_mcc_tags_header *uth = (s_mcc_tags_header *)unified.data();
		s_mcc_tag_instance *uinst = NULL;
		if (relocate_tag_inst)
		{
			uint32_t reloc_inst_off = align_up_u32(data_base_size, 16u);
			uinst = (s_mcc_tag_instance *)(unified.data() + reloc_inst_off);
			memcpy(uinst, unified.data() + shared_inst_off, shared_tag_count * 16u);
			uth->tag_instances_off = reloc_inst_off;
			arena_start_off = align_up_u32(reloc_inst_off + mth->tag_count * 16u, 16u);
		}
		else
		{
			uinst = (s_mcc_tag_instance *)(unified.data() + uth->tag_instances_off);
		}
		uth->tag_count = mth->tag_count;
		uth->scenario_tag_index = mth->scenario_tag_index;
		uth->game_globals_tag_index = mth->game_globals_tag_index;
		uth->tags_checksum = mth->tags_checksum;
		for (uint32_t i = 0; i < mth->tag_count; i++)
		{
			if (minst[i].address != 0)
			{
				uinst[i] = minst[i];
			}
		}
	}
	else
	{
		memcpy(unified.data(), map_raw.data() + mh->tags_offset, mh->tags_size);
	}

	/* Rebase tags header */
	s_mcc_tags_header *uth = (s_mcc_tags_header *)unified.data();
	uint32_t tag_count = uth->tag_count;
	uint32_t tag_inst_off = uth->tag_instances_off;
	uint32_t tag_groups_off = uth->tag_groups_off;
	s_mcc_tag_instance *uinst = (s_mcc_tag_instance *)(unified.data() + tag_inst_off);

	/* Track original tag address ranges BEFORE rebasing for arena conversion */
	struct s_orig_tag_info
	{
		uint32_t group_tag;
		uint32_t tag_index;
		uint32_t orig_addr;
		uint32_t unified_off;
		uint32_t size;
	};
	std::vector<s_orig_tag_info> orig_tags;
	orig_tags.reserve(tag_count);
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info ti = {};
		ti.group_tag = uinst[i].group_tag;
		ti.tag_index = uinst[i].tag_index;
		ti.orig_addr = uinst[i].address;
		ti.size = uinst[i].size;
		if (ti.orig_addr != 0)
		{
			if (uses_shared && ti.orig_addr >= map_vbase)
				ti.unified_off = shared_end_aligned + (ti.orig_addr - map_vbase);
			else
				ti.unified_off = ti.orig_addr;
		}
		orig_tags.push_back(ti);
	}

	/* Snapshot raw MCC bitmap_data descriptors BEFORE pointer rebasing so textures.dat offsets are never touched. */
	struct s_raw_bitm_snapshot
	{
		uint32_t grp_off;
		uint32_t bm_count;
		uint32_t bm_src_off;
		std::vector<s_mcc_bitmap_data> entries;
	};
	std::unordered_map<uint32_t, s_raw_bitm_snapshot> raw_bitm_snaps;
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.group_tag != BITMAP_GROUP_TAG || ti.orig_addr == 0 || ti.size < k_mcc_bitmap_group_size) continue;
		if (ti.unified_off + 0x4C > data_base_size) continue;
		uint32_t bm_count = 0, bm_ptr = 0;
		memcpy(&bm_count, unified.data() + ti.unified_off + 0x44, 4);
		memcpy(&bm_ptr, unified.data() + ti.unified_off + 0x48, 4);
		if (bm_count == 0 || bm_count > 4096 || bm_ptr == 0) continue;
		uint32_t bm_src_off = (uses_shared && bm_ptr >= map_vbase) ? (shared_end_aligned + (bm_ptr - map_vbase)) : bm_ptr;
		if (bm_src_off + bm_count * k_mcc_bitmap_data_size > data_base_size) continue;
		s_raw_bitm_snapshot snap;
		snap.grp_off = ti.unified_off;
		snap.bm_count = bm_count;
		snap.bm_src_off = bm_src_off;
		snap.entries.resize(bm_count);
		memcpy(snap.entries.data(), unified.data() + bm_src_off, bm_count * k_mcc_bitmap_data_size);
		raw_bitm_snaps[i] = std::move(snap);
	}

	/* Snapshot raw MCC matg.language_packs (at +0x188, 9 x 28 bytes) BEFORE rebasing. */
	struct s_raw_lang_pack
	{
		uint32_t ptr_refs;
		uint32_t ptr_data;
		uint32_t num_strings;
		uint32_t data_size;
		uint32_t ref_file_off;
		uint32_t data_file_off;
		uint32_t loaded_flag;
	};
	static_assert(sizeof(s_raw_lang_pack) == 28, "c_language_pack size mismatch");
	uint32_t glob_abs = uth->game_globals_tag_index & 0xFFFFu;
	uint32_t glob_unified_off = 0;
	bool has_lang_packs = false;
	s_raw_lang_pack saved_langs[9] = {};
	if (glob_abs < tag_count && orig_tags[glob_abs].orig_addr != 0 && orig_tags[glob_abs].size >= 0x284)
	{
		glob_unified_off = orig_tags[glob_abs].unified_off;
		if (glob_unified_off + 0x188 + sizeof(saved_langs) <= data_base_size)
		{
			memcpy(saved_langs, unified.data() + glob_unified_off + 0x188, sizeof(saved_langs));
			has_lang_packs = true;
		}
	}

	/* Snapshot raw MCC jmad c_model_animation[] arrays AND animation_tag_data payloads BEFORE pointer rebasing
	 * so c_animation_data_sizes and quantized frames are never corrupted.
	 */
	struct s_raw_jmad_anims
	{
		uint32_t anim_count;
		std::vector<uint8_t> raw_entries; /* anim_count * 0x60 un-rebased */
	};
	std::unordered_map<uint32_t, s_raw_jmad_anims> raw_jmad_anims;
	std::unordered_map<uint64_t, std::vector<uint8_t>> raw_anim_payloads;
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.group_tag != 'jmad' || ti.orig_addr == 0 || ti.size < 0xAC) continue;
		if (ti.unified_off + 0x34 > data_base_size) continue;
		uint32_t ac = 0, ap = 0;
		memcpy(&ac, unified.data() + ti.unified_off + 0x2C, 4);
		memcpy(&ap, unified.data() + ti.unified_off + 0x30, 4);
		if (ac == 0 || ac > 4096 || ap == 0) continue;
		uint32_t a_off = (uses_shared && ap >= map_vbase) ? (shared_end_aligned + (ap - map_vbase)) : ap;
		if (a_off + ac * 0x60u > data_base_size) continue;
		s_raw_jmad_anims rja;
		rja.anim_count = ac;
		rja.raw_entries.resize(ac * 0x60u);
		memcpy(rja.raw_entries.data(), unified.data() + a_off, ac * 0x60u);
		raw_jmad_anims[i] = std::move(rja);
		for (uint32_t j = 0; j < ac; j++)
		{
			uint32_t dsz = 0, dptr = 0;
			memcpy(&dsz, unified.data() + a_off + j * 0x60u + 0x28, 4);
			memcpy(&dptr, unified.data() + a_off + j * 0x60u + 0x2C, 4);
			if (dsz == 0 || dsz > 0x00400000u || dptr == 0) continue;
			uint32_t doff = (uses_shared && dptr >= map_vbase) ? (shared_end_aligned + (dptr - map_vbase)) : dptr;
			if (doff + dsz > data_base_size) continue;
			uint64_t key = ((uint64_t)i << 32) | (uint64_t)j;
			std::vector<uint8_t> buf(dsz);
			memcpy(buf.data(), unified.data() + doff, dsz);
			raw_anim_payloads[key] = std::move(buf);
		}
	}

	/* Build skip_word mask for raw non-pointer payloads (matg.language_packs, bitm bitmap_data[],
	 * jmad c_model_animation[] & animation payloads, unic tags, sbsp/ltmp handled separately).
	 */
	uint32_t skip_word_count = (data_base_size + 3u) >> 2;
	std::vector<uint8_t> skip_word(skip_word_count, 0);
	auto mark_skip = [&](uint32_t unified_off, uint32_t byte_len)
	{
		if (byte_len == 0 || unified_off >= data_base_size) return;
		uint32_t end_off = unified_off + byte_len;
		if (end_off > data_base_size || end_off < unified_off) end_off = data_base_size;
		uint32_t w_start = unified_off >> 2;
		uint32_t w_end = (end_off + 3u) >> 2;
		if (w_end > skip_word_count) w_end = skip_word_count;
		memset(skip_word.data() + w_start, 1, w_end - w_start);
	};

	auto resolve_mcc_off = [&](uint32_t ptr) -> uint32_t
	{
		return (uses_shared && ptr >= map_vbase) ? (shared_end_aligned + (ptr - map_vbase)) : ptr;
	};

	if (has_lang_packs)
	{
		mark_skip(glob_unified_off + 0x188u, (uint32_t)sizeof(saved_langs));
	}
	for (auto const &kv : raw_bitm_snaps)
	{
		mark_skip(kv.second.bm_src_off, kv.second.bm_count * k_mcc_bitmap_data_size);
	}
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.orig_addr == 0 || ti.size == 0) continue;
		if (ti.group_tag == 'unic' && ti.size > 0x10u)
		{
			mark_skip(ti.unified_off + 0x10u, ti.size - 0x10u);
		}
		else if (ti.group_tag == 'sbsp' || ti.group_tag == 'ltmp')
		{
			mark_skip(ti.unified_off, ti.size);
		}
		else if (ti.group_tag == 'ugh!' || ti.group_tag == 'snd!')
		{
			mark_skip(ti.unified_off, ti.size);
		}
		else if (ti.group_tag == 'sncl' && ti.size > 8u)
		{
			mark_skip(ti.unified_off + 8u, ti.size - 8u);
		}
		else if (ti.group_tag == 'pmov' && ti.size >= 0x14u && ti.unified_off + 0x14u <= data_base_size)
		{
			uint32_t mcnt = 0, mptr = 0;
			memcpy(&mcnt, unified.data() + ti.unified_off + 0x0Cu, 4);
			memcpy(&mptr, unified.data() + ti.unified_off + 0x10u, 4);
			if (mcnt > 0 && mcnt <= 64u && mptr != 0)
			{
				uint32_t moff = resolve_mcc_off(mptr);
				if (moff + mcnt * 20u <= data_base_size)
				{
					for (uint32_t m = 0; m < mcnt; m++)
					{
						uint32_t ctrl_off = moff + m * 20u;
						mark_skip(ctrl_off + 0u, 4u);  /* m_type, m_pad */
						mark_skip(ctrl_off + 12u, 8u); /* m_constant_parameters, m_used_particle_states */
						uint32_t pcnt = 0, pptr = 0;
						memcpy(&pcnt, unified.data() + ctrl_off + 4u, 4);
						memcpy(&pptr, unified.data() + ctrl_off + 8u, 4);
						if (pcnt > 0 && pcnt <= 32u && pptr != 0)
						{
							uint32_t poff = resolve_mcc_off(pptr);
							if (poff + pcnt * 20u <= data_base_size)
							{
								for (uint32_t p = 0; p < pcnt; p++)
								{
									/* Leave [+12..+19] (m_function.m_data) un-skipped so its pointer gets rebased */
									mark_skip(poff + p * 20u, 12u);
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'effe' && ti.size >= sizeof(effect_definition) && ti.unified_off + sizeof(effect_definition) <= data_base_size)
		{
			auto skip_particle_system_block = [&](uint32_t ps_cnt, uint32_t ps_ptr)
			{
				if (ps_cnt == 0 || ps_cnt > 128u || ps_ptr == 0) return;
				uint32_t ps_off = resolve_mcc_off(ps_ptr);
				const uint32_t ps_stride = (uint32_t)sizeof(c_particle_system_definition);
				if (ps_off + ps_cnt * ps_stride > data_base_size) return;
				for (uint32_t s = 0; s < ps_cnt; s++)
				{
					uint32_t s_off = ps_off + s * ps_stride;
					uint32_t em_cnt = 0, em_ptr = 0;
					memcpy(&em_cnt, unified.data() + s_off + (uint32_t)offsetof(c_particle_system_definition, m_emitters), 4);
					memcpy(&em_ptr, unified.data() + s_off + (uint32_t)offsetof(c_particle_system_definition, m_emitters) + 4u, 4);
					if (em_cnt == 0 || em_cnt > 64u || em_ptr == 0) continue;
					uint32_t em_off = resolve_mcc_off(em_ptr);
					const uint32_t em_stride = (uint32_t)sizeof(c_particle_emitter_definition);
					if (em_off + em_cnt * em_stride > data_base_size) continue;
					for (uint32_t e = 0; e < em_cnt; e++)
					{
						uint32_t e_off = em_off + e * em_stride;
						/* Leave ONLY each c_particle_property's [+8..+15] m_function.m_data un-skipped */
						static uint32_t const k_em_props[9] = {
							(uint32_t)offsetof(c_particle_emitter_definition, m_emission_rate),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_lifespan),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_velocity),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_angular_velocity),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_size),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_tint),
							(uint32_t)offsetof(c_particle_emitter_definition, m_particle_alpha),
							(uint32_t)offsetof(c_particle_emitter_definition, m_emission_radius),
							(uint32_t)offsetof(c_particle_emitter_definition, m_emission_angle)
						};
						for (int k = 0; k < 9; k++)
						{
							mark_skip(e_off + k_em_props[k], 8u);
						}
						mark_skip(e_off + (uint32_t)offsetof(c_particle_emitter_definition, m_emission_shape), 4u);
						mark_skip(e_off + (uint32_t)offsetof(c_particle_emitter_definition, m_translational_offset), 28u);
					}
				}
			};
			uint32_t ev_cnt = 0, ev_ptr = 0;
			memcpy(&ev_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(effect_definition, events), 4);
			memcpy(&ev_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(effect_definition, events) + 4u, 4);
			if (ev_cnt > 0 && ev_cnt <= 64u && ev_ptr != 0)
			{
				uint32_t ev_off = resolve_mcc_off(ev_ptr);
				const uint32_t ev_stride = (uint32_t)sizeof(effect_event_definition);
				if (ev_off + ev_cnt * ev_stride <= data_base_size)
				{
					for (uint32_t v = 0; v < ev_cnt; v++)
					{
						uint32_t v_off = ev_off + v * ev_stride;
						uint32_t ps_cnt = 0, ps_ptr = 0;
						memcpy(&ps_cnt, unified.data() + v_off + (uint32_t)offsetof(effect_event_definition, particle_systems), 4);
						memcpy(&ps_ptr, unified.data() + v_off + (uint32_t)offsetof(effect_event_definition, particle_systems) + 4u, 4);
						skip_particle_system_block(ps_cnt, ps_ptr);
					}
				}
			}
		}
		else if (ti.group_tag == 'prt3' && ti.size >= sizeof(c_particle_definition) && ti.unified_off + sizeof(c_particle_definition) <= data_base_size)
		{
			static uint32_t const k_prt_props[5] = {
				(uint32_t)offsetof(c_particle_definition, m_color),
				(uint32_t)offsetof(c_particle_definition, m_alpha),
				(uint32_t)offsetof(c_particle_definition, m_scale),
				(uint32_t)offsetof(c_particle_definition, m_rotation),
				(uint32_t)offsetof(c_particle_definition, m_frame_index)
			};
			for (int k = 0; k < 5; k++)
			{
				mark_skip(ti.unified_off + k_prt_props[k], 8u);
			}
		}
		else if (ti.group_tag == 'scnr' && ti.size >= sizeof(scenario) && ti.unified_off + sizeof(scenario) <= data_base_size)
		{
			auto skip_scnr_pair = [&](uint32_t field_off, uint32_t elem_size)
			{
				uint32_t cnt_or_sz = 0, raw_ptr = 0;
				memcpy(&cnt_or_sz, unified.data() + ti.unified_off + field_off, 4);
				memcpy(&raw_ptr, unified.data() + ti.unified_off + field_off + 4u, 4);
				if (cnt_or_sz > 0 && raw_ptr != 0)
				{
					uint64_t byte_len64 = (uint64_t)cnt_or_sz * (uint64_t)elem_size;
					uint32_t off = resolve_mcc_off(raw_ptr);
					if (byte_len64 > 0 && byte_len64 <= (uint64_t)(data_base_size - (off < data_base_size ? off : data_base_size)))
					{
						mark_skip(off, (uint32_t)byte_len64);
					}
				}
			};
			auto skip_scnr_with_inner_block = [&](
				uint32_t block_field_off,
				uint32_t elem_size,
				uint32_t inner_tb_off,
				uint32_t inner_elem_size,
				uint32_t max_elems,
				uint32_t max_inner)
			{
				uint32_t cnt = 0, raw_ptr = 0;
				memcpy(&cnt, unified.data() + ti.unified_off + block_field_off, 4);
				memcpy(&raw_ptr, unified.data() + ti.unified_off + block_field_off + 4u, 4);
				if (cnt > 0 && cnt <= max_elems && raw_ptr != 0)
				{
					uint32_t arr_off = resolve_mcc_off(raw_ptr);
					uint64_t arr_bytes64 = (uint64_t)cnt * (uint64_t)elem_size;
					if (arr_off < data_base_size && arr_bytes64 <= (uint64_t)(data_base_size - arr_off))
					{
						for (uint32_t q = 0; q < cnt; q++)
						{
							uint32_t e_off = arr_off + q * elem_size;
							mcc_mark_skip_around_inner_block(skip_word.data(), skip_word_count, e_off, elem_size, inner_tb_off);
							uint32_t in_cnt = 0, in_ptr = 0;
							memcpy(&in_cnt, unified.data() + e_off + inner_tb_off, 4);
							memcpy(&in_ptr, unified.data() + e_off + inner_tb_off + 4u, 4);
							if (in_cnt > 0 && in_cnt <= max_inner && in_ptr != 0)
							{
								uint32_t in_off = resolve_mcc_off(in_ptr);
								uint64_t in_bytes64 = (uint64_t)in_cnt * (uint64_t)inner_elem_size;
								if (in_off < data_base_size && in_bytes64 <= (uint64_t)(data_base_size - in_off))
								{
									mark_skip(in_off, (uint32_t)in_bytes64);
								}
							}
						}
					}
				}
			};
			/* Protect scenario::next_object_identifier_salts inside the scenario header itself */
			mark_skip(ti.unified_off + (uint32_t)offsetof(scenario, next_object_identifier_salts),
				(uint32_t)sizeof(((scenario *)0)->next_object_identifier_salts));

			/* Object placement arrays containing an inner pathfinding_object_indices tag_block */
			{
				constexpr uint32_t k_scen_pf_off = (uint32_t)(offsetof(s_scenario_scenery, scenery) + offsetof(s_scenario_scenery_datum, pathfinding_object_indices));
				constexpr uint32_t k_scen_id_off = (uint32_t)(offsetof(s_scenario_scenery, object) + offsetof(s_scenario_object_datum, object_identifier));
				static_assert(k_scen_id_off + sizeof(c_object_identifier) <= k_scen_pf_off, "s_scenario_scenery object_identifier must precede pathfinding_object_indices");
				static_assert((k_scen_pf_off % 4u) == 0u && (sizeof(s_scenario_scenery) % 4u) == 0u, "s_scenario_scenery alignment");
				skip_scnr_with_inner_block(
					(uint32_t)offsetof(scenario, scenery),
					(uint32_t)sizeof(s_scenario_scenery),
					k_scen_pf_off,
					(uint32_t)sizeof(pathfinding_object_index_list),
					8192u,
					64u);
			}
			{
				constexpr uint32_t k_mach_pf_off = (uint32_t)(offsetof(s_scenario_machine, machine) + offsetof(s_scenario_machine_datum, pathfinding_object_indices));
				constexpr uint32_t k_mach_id_off = (uint32_t)(offsetof(s_scenario_machine, object) + offsetof(s_scenario_object_datum, object_identifier));
				static_assert(k_mach_id_off + sizeof(c_object_identifier) <= k_mach_pf_off, "s_scenario_machine object_identifier must precede pathfinding_object_indices");
				static_assert((k_mach_pf_off % 4u) == 0u && (sizeof(s_scenario_machine) % 4u) == 0u, "s_scenario_machine alignment");
				skip_scnr_with_inner_block(
					(uint32_t)offsetof(scenario, machines),
					(uint32_t)sizeof(s_scenario_machine),
					k_mach_pf_off,
					(uint32_t)sizeof(pathfinding_object_index_list),
					4096u,
					64u);
			}

			/* Flat object placement arrays (zero inner tag_blocks; protects c_object_identifier from false rebasing) */
			skip_scnr_pair((uint32_t)offsetof(scenario, bipeds), (uint32_t)sizeof(s_scenario_biped));
			skip_scnr_pair((uint32_t)offsetof(scenario, vehicles), (uint32_t)sizeof(s_scenario_vehicle));
			skip_scnr_pair((uint32_t)offsetof(scenario, equipment), (uint32_t)sizeof(s_scenario_equipment));
			skip_scnr_pair((uint32_t)offsetof(scenario, weapons), (uint32_t)sizeof(s_scenario_weapon));
			skip_scnr_pair((uint32_t)offsetof(scenario, controls), (uint32_t)sizeof(s_scenario_control));
			skip_scnr_pair((uint32_t)offsetof(scenario, light_fixtures), (uint32_t)sizeof(s_scenario_light_fixture));
			skip_scnr_pair((uint32_t)offsetof(scenario, sound_scenery), (uint32_t)sizeof(s_scenario_sound_scenery));
			skip_scnr_pair((uint32_t)offsetof(scenario, lights), (uint32_t)sizeof(s_scenario_light));
			skip_scnr_pair((uint32_t)offsetof(scenario, crates), (uint32_t)sizeof(s_scenario_crate));
			skip_scnr_pair((uint32_t)offsetof(scenario, creatures), (uint32_t)sizeof(s_scenario_creature));

			skip_scnr_pair((uint32_t)offsetof(scenario, hs_syntax_data), 1u);
			skip_scnr_pair((uint32_t)offsetof(scenario, hs_string_constants), 1u);
			skip_scnr_pair((uint32_t)offsetof(scenario, hs_scripts), 40u);
			skip_scnr_pair((uint32_t)offsetof(scenario, hs_globals), 40u);
			skip_scnr_pair((uint32_t)offsetof(scenario, hs_syntax_datums), 20u);
			/* Flat non-pointer scenario palette & metadata blocks */
			skip_scnr_pair((uint32_t)offsetof(scenario, scenery_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, biped_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, vehicle_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, equipment_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, weapon_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, machine_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, control_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, light_fixture_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, sound_scenery_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, lights_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, crate_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, creature_palette), (uint32_t)sizeof(scenario_object_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, device_groups), (uint32_t)sizeof(scenario_device_group));
			skip_scnr_pair((uint32_t)offsetof(scenario, starting_profiles), (uint32_t)sizeof(scenario_starting_profile));
			skip_scnr_pair((uint32_t)offsetof(scenario, netgame_equipment), (uint32_t)sizeof(scenario_netgame_equipment));
			skip_scnr_pair((uint32_t)offsetof(scenario, starting_equipment), (uint32_t)sizeof(scenario_starting_equipment));
			skip_scnr_pair((uint32_t)offsetof(scenario, bsp_switch_trigger_volumes), (uint32_t)sizeof(scenario_bsp_switch_trigger_volume));
			skip_scnr_pair((uint32_t)offsetof(scenario, bsp_switch_transition_volumes), (uint32_t)sizeof(s_scenario_bsp_switch_transition_volume));
			/* port: protect scenario::decals (16B: short type, char yaw, char pitch, real_point3d pos) from false rebasing */
			skip_scnr_pair((uint32_t)offsetof(scenario, decals), 16u);
			skip_scnr_pair((uint32_t)offsetof(scenario, decal_palette), (uint32_t)sizeof(scenario_decal_palette_entry));
			skip_scnr_pair((uint32_t)offsetof(scenario, ai_style_palette), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, ai_character_palette), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, cutscene_flags), (uint32_t)sizeof(scenario_cutscene_flag));
			skip_scnr_pair((uint32_t)offsetof(scenario, cutscene_camera_points), (uint32_t)sizeof(scenario_cutscene_camera_point));
			skip_scnr_pair((uint32_t)offsetof(scenario, cutscene_chapter_titles), (uint32_t)sizeof(scenario_cutscene_title));
			skip_scnr_pair((uint32_t)offsetof(scenario, decorator_palette), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, ai_mission_dialogue), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, screen_effect_references), (uint32_t)sizeof(s_scenario_screen_effect_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, object_names), (uint32_t)sizeof(scenario_object_name));
			skip_scnr_pair((uint32_t)offsetof(scenario, trigger_volumes), (uint32_t)sizeof(scenario_trigger_volume));
			static_assert(sizeof(s_scenario_kill_trigger_volume) == 2, "s_scenario_kill_trigger_volume size mismatch");
			skip_scnr_pair((uint32_t)offsetof(scenario, kill_trigger_volumes), (uint32_t)sizeof(s_scenario_kill_trigger_volume));
			skip_scnr_pair((uint32_t)offsetof(scenario, sky_references), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, detail_object_collection_palette), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, hs_references), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, structure_bsp_references), (uint32_t)sizeof(scenario_structure_bsp_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, shared_references), (uint32_t)sizeof(tag_reference));
			skip_scnr_pair((uint32_t)offsetof(scenario, ai_squad_groups), (uint32_t)sizeof(squad_group_definition));
			/* ai_squads: protect all scalar/non-pointer fields and each starting_locations payload,
			 * while leaving each squad_definition::starting_locations tag_block un-skipped so its pointer rebases.
			 */
			{
				uint32_t sq_cnt = 0, sq_ptr = 0;
				memcpy(&sq_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(scenario, ai_squads), 4);
				memcpy(&sq_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(scenario, ai_squads) + 4u, 4);
				if (sq_cnt > 0 && sq_cnt <= 2048u && sq_ptr != 0)
				{
					uint32_t sq_off = resolve_mcc_off(sq_ptr);
					const uint32_t sq_stride = (uint32_t)sizeof(squad_definition);
					const uint32_t sl_field = (uint32_t)offsetof(squad_definition, starting_locations);
					if (sq_off < data_base_size && sq_off + sq_cnt * sq_stride <= data_base_size)
					{
						for (uint32_t q = 0; q < sq_cnt; q++)
						{
							uint32_t e_off = sq_off + q * sq_stride;
							if (sl_field > 0) mark_skip(e_off, sl_field);
							if (sl_field + 8u < sq_stride) mark_skip(e_off + sl_field + 8u, sq_stride - (sl_field + 8u));
							uint32_t sl_cnt = 0, sl_ptr = 0;
							memcpy(&sl_cnt, unified.data() + e_off + sl_field, 4);
							memcpy(&sl_ptr, unified.data() + e_off + sl_field + 4u, 4);
							if (sl_cnt > 0 && sl_cnt <= 256u && sl_ptr != 0)
							{
								uint32_t sl_off = resolve_mcc_off(sl_ptr);
								uint32_t sl_bytes = sl_cnt * (uint32_t)sizeof(actor_starting_location_definition);
								if (sl_off < data_base_size && sl_off + sl_bytes <= data_base_size)
								{
									mark_skip(sl_off, sl_bytes);
								}
							}
						}
					}
				}
			}
			skip_scnr_pair((uint32_t)offsetof(scenario, players), (uint32_t)sizeof(scenario_player));
			skip_scnr_pair((uint32_t)offsetof(scenario, netgame_flags), (uint32_t)sizeof(scenario_netpoint));

			/* Name-based MCC -> Xbox HaloScript function & external-global index remapping */
			uint32_t str_sz = 0, str_ptr = 0, sy_cnt = 0, sy_ptr = 0;
			memcpy(&str_sz, unified.data() + ti.unified_off + offsetof(scenario, hs_string_constants), 4);
			memcpy(&str_ptr, unified.data() + ti.unified_off + offsetof(scenario, hs_string_constants) + 4u, 4);
			memcpy(&sy_cnt, unified.data() + ti.unified_off + offsetof(scenario, hs_syntax_datums), 4);
			memcpy(&sy_ptr, unified.data() + ti.unified_off + offsetof(scenario, hs_syntax_datums) + 4u, 4);

			if (str_sz > 0 && str_ptr != 0 && sy_cnt > 0 && sy_ptr != 0)
			{
				uint32_t str_off = resolve_mcc_off(str_ptr);
				uint32_t sy_off = resolve_mcc_off(sy_ptr);
				if (str_off < data_base_size && str_off + str_sz <= data_base_size &&
					sy_off < data_base_size && sy_off + sy_cnt * sizeof(hs_syntax_node) <= data_base_size)
				{
					std::unordered_map<std::string, short> xbox_fn_by_name;
					xbox_fn_by_name.reserve((size_t)hs_function_table_count);
					for (long fi = 0; fi < hs_function_table_count; fi++)
					{
						if (hs_function_table[fi] && hs_function_table[fi]->name)
						{
							xbox_fn_by_name[hs_function_table[fi]->name] = (short)fi;
						}
					}

					std::unordered_map<std::string, short> xbox_glob_by_name;
					xbox_glob_by_name.reserve((size_t)k_hs_external_global_count);
					for (short gi = 0; gi < k_hs_external_global_count; gi++)
					{
						if (hs_external_globals[gi] && hs_external_globals[gi]->name)
						{
							xbox_glob_by_name[hs_external_globals[gi]->name] = gi;
						}
					}

					char const *str_base = (char const *)(unified.data() + str_off);
					hs_syntax_node *nodes = (hs_syntax_node *)(unified.data() + sy_off);
					std::unordered_map<short, short> mcc_to_xbox_fn;
					uint32_t unmapped_fn = 0;
					std::vector<std::string> unmapped_fn_names;

					for (uint32_t ni = 0; ni < sy_cnt; ni++)
					{
						hs_syntax_node const &nd = nodes[ni];
						if (nd.identifier == 0) continue;
						if (TEST_BIT(nd.flags, _hs_syntax_node_primitive_bit) && nd.type == _hs_function_name)
						{
							if (nd.source_offset >= 0 && (uint32_t)nd.source_offset < str_sz)
							{
								char const *s = str_base + nd.source_offset;
								size_t max_len = (size_t)(str_sz - (uint32_t)nd.source_offset);
								size_t slen = strnlen(s, max_len);
								std::string nm(s, slen);
								auto fit = xbox_fn_by_name.find(nm);
								if (fit != xbox_fn_by_name.end())
								{
									mcc_to_xbox_fn[nd.function_index] = fit->second;
								}
								else
								{
									unmapped_fn++;
									if (unmapped_fn_names.size() < 5 && std::find(unmapped_fn_names.begin(), unmapped_fn_names.end(), nm) == unmapped_fn_names.end())
									{
										unmapped_fn_names.push_back(nm);
									}
								}
							}
						}
					}

					auto default_hs_val = [](short hs_type) -> unsigned long
					{
						if (hs_type >= _hs_type_object_list ||
							hs_type == _hs_type_ai ||
							hs_type == _hs_type_trigger_volume ||
							hs_type == _hs_type_cutscene_flag ||
							hs_type == _hs_type_cutscene_camera_point ||
							hs_type == _hs_type_cutscene_title ||
							hs_type == _hs_type_cutscene_recording ||
							hs_type == _hs_type_device_group ||
							hs_type == _hs_type_point_ref ||
							hs_type == _hs_type_unit_seat_mapping ||
							hs_type == _hs_type_ai_command_list ||
							hs_type == _hs_type_starting_profile ||
							hs_type == _hs_type_conversation)
						{
							return (unsigned long)NONE;
						}
						return 0u;
					};

					uint32_t remapped_fn = 0;
					uint32_t remapped_glob = 0;
					uint32_t neutralized_fn = 0;
					uint32_t neutralized_sig = 0;
					uint32_t neutralized_glob = 0;
					uint32_t neutralized_init = 0;

					auto neutralize_node = [&](hs_syntax_node &nd, short target_type)
					{
						short safe_type = hs_type_valid(target_type) ? target_type : _hs_type_void;
						nd.type = safe_type;
						nd.flags = (word)(1u << _hs_syntax_node_primitive_bit);
						nd.constant_type = safe_type;
						nd.data = default_hs_val(safe_type);
					};

					auto validate_call_signature = [&](hs_syntax_node const &call_nd, short xbox_fn) -> bool
					{
						if (xbox_fn < 0 || xbox_fn >= hs_function_table_count) return false;
						hs_function_definition const *fdef = hs_function_table[xbox_fn];
						if (!fdef || !fdef->evaluate) return false;
						if (!hs_type_valid(call_nd.type)) return false;
						if (fdef->return_type != _hs_passthrough && fdef->return_type != _hs_special_form)
						{
							if (!hs_type_valid(fdef->return_type) || !hs_can_cast(fdef->return_type, call_nd.type))
							{
								return false;
							}
						}
						if (!TEST_BIT(fdef->flags, _hs_function_flag_internal) && fdef->return_type != _hs_special_form &&
							fdef->formal_parameter_count >= 0 && fdef->formal_parameter_count <= 32)
						{
							uint32_t head_idx = (uint32_t)(call_nd.data & 0xFFFFu);
							if (head_idx >= sy_cnt) return false;
							long arg_datum = nodes[head_idx].next_node_index;
							short arg_count = 0;
							while (arg_datum != NONE)
							{
								uint32_t arg_idx = (uint32_t)(arg_datum & 0xFFFFu);
								if (arg_idx >= sy_cnt || arg_count >= fdef->formal_parameter_count) return false;
								hs_syntax_node const &arg_nd = nodes[arg_idx];
								short expected = fdef->formal_parameters[arg_count];
								if (!hs_type_valid(arg_nd.type) || !hs_type_valid(expected)) return false;
								if (arg_nd.type != expected && !hs_can_cast(arg_nd.type, expected)) return false;
								arg_count++;
								arg_datum = arg_nd.next_node_index;
							}
							if (arg_count != fdef->formal_parameter_count) return false;
						}
						return true;
					};

					for (uint32_t ni = 0; ni < sy_cnt; ni++)
					{
						hs_syntax_node &nd = nodes[ni];
						if (nd.identifier == 0) continue;
						bool is_prim = TEST_BIT(nd.flags, _hs_syntax_node_primitive_bit);
						bool is_script = TEST_BIT(nd.flags, _hs_syntax_node_script_bit);
						bool is_var = TEST_BIT(nd.flags, _hs_syntax_node_variable_bit);
						if ((is_prim && nd.type == _hs_function_name) || (!is_prim && !is_script))
						{
							auto mit = mcc_to_xbox_fn.find(nd.function_index);
							if (mit != mcc_to_xbox_fn.end())
							{
								if (!is_prim && !is_script && !validate_call_signature(nd, mit->second))
								{
									neutralize_node(nd, nd.type);
									neutralized_sig++;
								}
								else
								{
									nd.function_index = mit->second;
									remapped_fn++;
								}
							}
							else if (!is_prim && !is_script)
							{
								/* Neutralize unmapped post-Sep-27 call to a safe type-preserving identity-cast constant */
								neutralize_node(nd, nd.type);
								neutralized_fn++;
							}
						}
						else if (is_prim && is_var && TEST_BIT(nd.data, HS_GLOBAL_DESIGNATOR_EXTERNAL_BIT))
						{
							bool mapped = false;
							if (nd.source_offset >= 0 && (uint32_t)nd.source_offset < str_sz)
							{
								char const *s = str_base + nd.source_offset;
								size_t max_len = (size_t)(str_sz - (uint32_t)nd.source_offset);
								size_t slen = strnlen(s, max_len);
								std::string nm(s, slen);
								auto git = xbox_glob_by_name.find(nm);
								if (git != xbox_glob_by_name.end())
								{
									short gtype = hs_external_globals[git->second]->type;
									if (hs_type_valid(gtype) && hs_type_valid(nd.type) && hs_can_cast(gtype, nd.type))
									{
										nd.data = (unsigned long)((uint32_t)git->second | (1u << HS_GLOBAL_DESIGNATOR_EXTERNAL_BIT));
										remapped_glob++;
										mapped = true;
									}
								}
							}
							if (!mapped)
							{
								neutralize_node(nd, nd.type);
								neutralized_glob++;
							}
						}
					}

					/* Validate scnr.hs_globals initializer root node types against Xbox hs_can_cast */
					{
						uint32_t hg_cnt = 0, hg_ptr = 0;
						memcpy(&hg_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(scenario, hs_globals), 4);
						memcpy(&hg_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(scenario, hs_globals) + 4u, 4);
						if (hg_cnt > 0 && hg_cnt <= MAXIMUM_NUMBER_OF_HS_GLOBALS && hg_ptr != 0)
						{
							uint32_t hg_off = resolve_mcc_off(hg_ptr);
							if (hg_off < data_base_size && hg_off + hg_cnt * (uint32_t)sizeof(hs_global_internal) <= data_base_size)
							{
								hs_global_internal const *hgs = (hs_global_internal const *)(unified.data() + hg_off);
								for (uint32_t gi = 0; gi < hg_cnt; gi++)
								{
									long init_datum = hgs[gi].initialization_expression_index;
									if (init_datum == NONE) continue;
									uint32_t root_idx = (uint32_t)(init_datum & 0xFFFFu);
									if (root_idx >= sy_cnt) continue;
									hs_syntax_node &root_nd = nodes[root_idx];
									short gtype = hgs[gi].type;
									bool ok = hs_type_valid(gtype) &&
										(root_nd.type == _hs_passthrough ||
										 (hs_type_valid(root_nd.type) && hs_can_cast(root_nd.type, gtype)));
									if (!ok)
									{
										neutralize_node(root_nd, gtype);
										neutralized_init++;
									}
								}
							}
						}
					}

					port_log("mcc_content: remapped HS syntax (fn_map=%u, fn_nodes=%u, fn_neut=%u, sig_neut=%u, ext_globals=%u, glob_neut=%u, init_neut=%u, unmapped_fn=%u)",
						(unsigned)mcc_to_xbox_fn.size(), remapped_fn, neutralized_fn, neutralized_sig, remapped_glob, neutralized_glob, neutralized_init, unmapped_fn);
					if (!unmapped_fn_names.empty())
					{
						std::string joined;
						for (size_t k = 0; k < unmapped_fn_names.size(); k++)
						{
							if (k > 0) joined += ", ";
							joined += unmapped_fn_names[k];
						}
						port_log("mcc_content: unmapped HS functions (first %u): %s", (unsigned)unmapped_fn_names.size(), joined.c_str());
					}
				}
			}
		}
		else if (ti.group_tag == 'vehi' && ti.size >= sizeof(vehicle_definition) && ti.unified_off + 0x300u <= data_base_size)
		{
			uint32_t ps_cnt = 0, ps_ptr = 0;
			memcpy(&ps_cnt, unified.data() + ti.unified_off + 0x2F8u, 4);
			memcpy(&ps_ptr, unified.data() + ti.unified_off + 0x2FCu, 4);
			if (ps_cnt > 0 && ps_cnt <= 16u && ps_ptr != 0)
			{
				uint32_t ps_off = resolve_mcc_off(ps_ptr);
				if (ps_off + ps_cnt * 0x310u <= data_base_size)
				{
					mark_skip(ps_off, ps_cnt * 0x310u);
				}
			}
		}
		else if ((ti.group_tag == 'bipd' && ti.size >= sizeof(biped_definition)) ||
				 (ti.group_tag == 'crea' && ti.size >= sizeof(creature_definition)))
		{
			uint32_t ds_off = (ti.group_tag == 'bipd') ? 0x284u : 0xF4u;
			static struct { uint32_t rel; uint32_t stride; } const k_char_blks[3] = {
				{ 0u,  0xA0u }, /* dead_spheres */
				{ 8u,  0x60u }, /* pills */
				{ 16u, 0xA0u }  /* spheres */
			};
			if (ti.unified_off + ds_off + 24u <= data_base_size)
			{
				for (int k = 0; k < 3; k++)
				{
					uint32_t cnt = 0, ptr = 0;
					memcpy(&cnt, unified.data() + ti.unified_off + ds_off + k_char_blks[k].rel, 4);
					memcpy(&ptr, unified.data() + ti.unified_off + ds_off + k_char_blks[k].rel + 4u, 4);
					if (cnt > 0 && cnt <= 64u && ptr != 0)
					{
						uint32_t off = resolve_mcc_off(ptr);
						if (off + cnt * k_char_blks[k].stride <= data_base_size)
						{
							mark_skip(off, cnt * k_char_blks[k].stride);
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'coll' && ti.size >= sizeof(collision_model_definition) && ti.unified_off + sizeof(collision_model_definition) <= data_base_size)
		{
			mcc_mark_skip_collision_model(
				unified.data(),
				data_base_size,
				ti.unified_off,
				ti.size,
				uses_shared,
				map_vbase,
				shared_end_aligned,
				skip_word.data(),
				skip_word_count);
		}
		else if (ti.group_tag == 'wgit' && ti.size >= 0x40u && ti.unified_off + 0x40u <= data_base_size)
		{
			/* port: normalize MCC 2x-authored wgit dialog coordinates (mp_menu, dialog_pause, change_teams, etc.)
			 * back to Xbox 640x480 logical space so Escape menus match Xbox Halo 2 layout cleanly. */
			uint32_t pcnt = 0, pva = 0;
			memcpy(&pcnt, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes), 4);
			memcpy(&pva, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes) + 4u, 4);
			if (pcnt > 0 && pcnt <= 64u && pva >= k_xbox_physical_tag_base)
			{
				uint32_t p_base = pva - k_xbox_physical_tag_base;
				uint32_t p_stride = (uint32_t)sizeof(s_window_pane_reference);
				if (p_base + pcnt * p_stride <= data_base_size)
				{
					uint32_t b0c = 0, b0va = 0;
					memcpy(&b0c, unified.data() + p_base + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks), 4);
					memcpy(&b0va, unified.data() + p_base + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks) + 4u, 4);
					bool is_2x_dialog = false;
					if (b0c > 0 && b0va >= k_xbox_physical_tag_base)
					{
						uint32_t b0_off = b0va - k_xbox_physical_tag_base;
						if (b0_off + (uint32_t)sizeof(s_bitmap_block_reference) <= data_base_size)
						{
							int16_t bx = 0, by = 0;
							memcpy(&bx, unified.data() + b0_off + (uint32_t)offsetof(s_bitmap_block_reference, top_left), 2);
							memcpy(&by, unified.data() + b0_off + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, 2);
							/* Exact MCC 2x dialog frame signatures verified against Xbox shared.map */
							if ((bx <= -260 && bx >= -620) && (by >= 160 && by <= 260))
							{
								is_2x_dialog = true;
							}
						}
					}
					if (is_2x_dialog)
					{
						for (uint32_t pi = 0; pi < pcnt; pi++)
						{
							uint32_t p_off = p_base + pi * p_stride;
							uint32_t bc = 0, bva = 0;
							memcpy(&bc, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks), 4);
							memcpy(&bva, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks) + 4u, 4);
							if (bc > 0 && bc <= 64u && bva >= k_xbox_physical_tag_base)
							{
								uint32_t b_base = bva - k_xbox_physical_tag_base;
								uint32_t b_stride = (uint32_t)sizeof(s_bitmap_block_reference);
								if (b_base + bc * b_stride <= data_base_size)
								{
									for (uint32_t bi = 0; bi < bc; bi++)
									{
										uint32_t bo = b_base + bi * b_stride;
										int16_t bx = 0, by = 0;
										memcpy(&bx, unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left), 2);
										memcpy(&by, unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, 2);
										/* Keep offscreen sentinels (e.g. rank_icons at x=9120) and 1x live_icons_sm (110,95) untouched */
										if (bx > -2000 && bx < 2000 && by > -2000 && by < 2000 && !(bx == 110 && by == 95))
										{
											bx = (int16_t)(bx / 2);
											by = (int16_t)(by / 2);
											memcpy(unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left), &bx, 2);
											memcpy(unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, &by, 2);
										}
									}
								}
							}
							uint32_t lc = 0, lva = 0;
							memcpy(&lc, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, lists), 4);
							memcpy(&lva, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, lists) + 4u, 4);
							if (lc > 0 && lc <= 16u && lva >= k_xbox_physical_tag_base)
							{
								uint32_t l_base = lva - k_xbox_physical_tag_base;
								uint32_t l_stride = (uint32_t)sizeof(s_list_reference);
								if (l_base + lc * l_stride <= data_base_size)
								{
									for (uint32_t li = 0; li < lc; li++)
									{
										uint32_t lo = l_base + li * l_stride;
										int16_t lx = 0, ly = 0;
										memcpy(&lx, unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left), 2);
										memcpy(&ly, unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left) + 2u, 2);
										/* Only halve lists authored at 2x (leaves confirmation_dialog 1x list at (-106,-20) untouched) */
										if (lx < -150 || lx > 150 || ly > 35 || ly < -35)
										{
											lx = (int16_t)(lx / 2);
											ly = (int16_t)(ly / 2);
											memcpy(unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left), &lx, 2);
											memcpy(unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left) + 2u, &ly, 2);
										}
									}
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'phmo' && ti.size >= 0x110u && ti.unified_off + 0x110u <= data_base_size)
		{
			static struct { uint32_t off; uint32_t stride; } const k_phmo_blks[] = {
				{ 0x38u, 0xA0u },  /* rigid_bodies */
				{ 0x48u, 0xA0u },  /* spheres */
				{ 0x50u, 0xC0u },  /* multi_spheres */
				{ 0x58u, 0x60u },  /* pills */
				{ 0x60u, 0xB0u },  /* boxes */
				{ 0x68u, 0x70u },  /* triangles */
				{ 0x70u, 0x120u }, /* polyhedra */
				{ 0x90u, 0x68u },  /* lists */
				{ 0x98u, 0x10u },  /* list_shapes */
				{ 0xA0u, 0x28u },  /* mopps */
				{ 0x108u, 0x40u }  /* phantoms */
			};
			for (size_t k = 0; k < sizeof(k_phmo_blks) / sizeof(k_phmo_blks[0]); k++)
			{
				uint32_t cnt = 0, ptr = 0;
				memcpy(&cnt, unified.data() + ti.unified_off + k_phmo_blks[k].off, 4);
				memcpy(&ptr, unified.data() + ti.unified_off + k_phmo_blks[k].off + 4u, 4);
				if (cnt > 0 && cnt <= 65536u && ptr != 0)
				{
					uint32_t off = resolve_mcc_off(ptr);
					if (off + cnt * k_phmo_blks[k].stride <= data_base_size)
					{
						mark_skip(off, cnt * k_phmo_blks[k].stride);
					}
				}
			}
			/* mopp_codes tag_data at +0xA8 */
			uint32_t mopp_sz = 0, mopp_ptr = 0;
			memcpy(&mopp_sz, unified.data() + ti.unified_off + 0xA8u, 4);
			memcpy(&mopp_ptr, unified.data() + ti.unified_off + 0xACu, 4);
			if (mopp_sz > 0 && mopp_sz <= 0x01000000u && mopp_ptr != 0)
			{
				uint32_t off = resolve_mcc_off(mopp_ptr);
				if (off + mopp_sz <= data_base_size)
				{
					mark_skip(off, mopp_sz);
				}
			}
		}
		else if (ti.group_tag == 'jmad' && ti.size >= 0xACu)
		{
			auto skip_jmad_leaf_block = [&](uint32_t field_off, uint32_t elem_size, uint32_t max_cnt)
			{
				if (ti.unified_off + field_off + 8u > data_base_size) return;
				uint32_t cnt = 0, ptr = 0;
				memcpy(&cnt, unified.data() + ti.unified_off + field_off, 4);
				memcpy(&ptr, unified.data() + ti.unified_off + field_off + 4u, 4);
				if (cnt > 0 && cnt <= max_cnt && ptr != 0)
				{
					uint32_t off = resolve_mcc_off(ptr);
					uint64_t bytes64 = (uint64_t)cnt * (uint64_t)elem_size;
					if (off < data_base_size && bytes64 > 0 && bytes64 <= (uint64_t)(data_base_size - off))
					{
						mark_skip(off, (uint32_t)bytes64);
					}
				}
			};

			/* Protect scalar/bitvector header spans so node flags & arm bitvectors are never falsely rebased. */
			mark_skip(ti.unified_off + 0x00u, 0x0Cu); /* parent_tag_reference, inheritance_flags, flags, codec_version */
			mark_skip(ti.unified_off + 0x5Cu, 0x40u); /* runtime_data.left_arm_bit_vector + right_arm_bit_vector */

			/* Protect flat leaf payloads (leave header tag_block fields un-skipped so their pointers rebase). */
			skip_jmad_leaf_block(0x0Cu, 32u, 512u);       /* node_list (animation_graph_node) */
			skip_jmad_leaf_block(0x14u, 12u, 1024u);      /* sound_references */
			skip_jmad_leaf_block(0x1Cu, 12u, 1024u);      /* effect_references */
			skip_jmad_leaf_block(0x24u, 28u, 256u);       /* blend_screens */
			skip_jmad_leaf_block(0x3Cu, 40u, 256u);       /* suspensions */
			skip_jmad_leaf_block(0x44u, 20u, 256u);       /* object_overlays */
			skip_jmad_leaf_block(0x54u, 8u, 256u);        /* weapon_block */
			skip_jmad_leaf_block(0x9Cu, 1u, 0x00400000u); /* last_import_results */
			skip_jmad_leaf_block(0xA4u, 60u, 512u);       /* additional_node_data */

			/* inheritence_block (s_animation_inheritence, stride 32): leave header & inner tag_blocks un-skipped. */
			if (ti.unified_off + 0x54u <= data_base_size)
			{
				uint32_t ic = 0, ip = 0;
				memcpy(&ic, unified.data() + ti.unified_off + 0x4Cu, 4);
				memcpy(&ip, unified.data() + ti.unified_off + 0x50u, 4);
				if (ic > 0 && ic <= 64u && ip != 0)
				{
					uint32_t i_off = resolve_mcc_off(ip);
					if (i_off < data_base_size && (uint64_t)ic * 32u <= (uint64_t)(data_base_size - i_off))
					{
						for (uint32_t k = 0; k < ic; k++)
						{
							uint32_t e_off = i_off + k * 32u;
							mark_skip(e_off + 0x00u, 8u); /* inherited_tag_reference */
							mark_skip(e_off + 0x18u, 8u); /* z_scale, inheritance_flags */

							uint32_t rc = 0, rp = 0;
							memcpy(&rc, unified.data() + e_off + 0x08u, 4);
							memcpy(&rp, unified.data() + e_off + 0x0Cu, 4);
							if (rc > 0 && rc <= 512u && rp != 0)
							{
								uint32_t r_off = resolve_mcc_off(rp);
								if (r_off < data_base_size && (uint64_t)rc * 2u <= (uint64_t)(data_base_size - r_off))
									mark_skip(r_off, rc * 2u);
							}

							uint32_t fc = 0, fp = 0;
							memcpy(&fc, unified.data() + e_off + 0x10u, 4);
							memcpy(&fp, unified.data() + e_off + 0x14u, 4);
							if (fc > 0 && fc <= 512u && fp != 0)
							{
								uint32_t f_off = resolve_mcc_off(fp);
								if (f_off < data_base_size && (uint64_t)fc * 4u <= (uint64_t)(data_base_size - f_off))
									mark_skip(f_off, fc * 4u);
							}
						}
					}
				}
			}

			uint32_t ac = 0, ap = 0;
			if (ti.unified_off + 0x34u <= data_base_size)
			{
				memcpy(&ac, unified.data() + ti.unified_off + 0x2C, 4);
				memcpy(&ap, unified.data() + ti.unified_off + 0x30, 4);
				if (ac > 0 && ac <= 4096 && ap != 0)
				{
					uint32_t a_off = (uses_shared && ap >= map_vbase) ? (shared_end_aligned + (ap - map_vbase)) : ap;
					if (a_off + ac * 0x60u <= data_base_size)
					{
						mark_skip(a_off, ac * 0x60u);
						for (uint32_t j = 0; j < ac; j++)
						{
							uint32_t ae_off = a_off + j * 0x60u;
							uint32_t dsz = 0, dptr = 0;
							memcpy(&dsz, unified.data() + ae_off + 0x28, 4);
							memcpy(&dptr, unified.data() + ae_off + 0x2C, 4);
							if (dsz > 0 && dsz <= 0x00400000u && dptr != 0)
							{
								uint32_t doff = (uses_shared && dptr >= map_vbase) ? (shared_end_aligned + (dptr - map_vbase)) : dptr;
								if (doff + dsz <= data_base_size) mark_skip(doff, dsz);
							}

							/* Protect animation flat leaf blocks; their pointers in a_off are rebased explicitly in arena conversion. */
							static struct { uint32_t off; uint32_t esz; uint32_t max_cnt; } const k_anim_leaves[] = {
								{ 0x40u, 4u, 4096u }, /* frame_events */
								{ 0x48u, 8u, 4096u }, /* sound_events */
								{ 0x50u, 4u, 4096u }, /* effect_events */
								{ 0x58u, 28u, 512u }  /* object_space_nodes */
							};
							for (size_t li = 0; li < sizeof(k_anim_leaves) / sizeof(k_anim_leaves[0]); li++)
							{
								uint32_t lc = 0, lp = 0;
								memcpy(&lc, unified.data() + ae_off + k_anim_leaves[li].off, 4);
								memcpy(&lp, unified.data() + ae_off + k_anim_leaves[li].off + 4u, 4);
								if (lc > 0 && lc <= k_anim_leaves[li].max_cnt && lp != 0)
								{
									uint32_t loff = resolve_mcc_off(lp);
									uint64_t lbytes64 = (uint64_t)lc * (uint64_t)k_anim_leaves[li].esz;
									if (loff < data_base_size && lbytes64 > 0 && lbytes64 <= (uint64_t)(data_base_size - loff))
										mark_skip(loff, (uint32_t)lbytes64);
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'mode' && ti.size >= sizeof(render_model_definition) && ti.unified_off + sizeof(render_model_definition) <= data_base_size)
		{
			/* Protect non-pointer blocks inside render_model_definition so adjacent short/word/string_id
			 * fields (especially render_model_permutation::section_indices) are never falsely rebased.
			 */
			auto skip_mode_block = [&](uint32_t field_off, uint32_t elem_size, uint32_t max_cnt)
			{
				uint32_t cnt = 0, ptr = 0;
				memcpy(&cnt, unified.data() + ti.unified_off + field_off, 4);
				memcpy(&ptr, unified.data() + ti.unified_off + field_off + 4u, 4);
				if (cnt > 0 && cnt <= max_cnt && ptr != 0)
				{
					uint32_t off = resolve_mcc_off(ptr);
					uint32_t byte_len = cnt * elem_size;
					if (byte_len > 0 && off < data_base_size && off + byte_len <= data_base_size)
					{
						mark_skip(off, byte_len);
					}
				}
			};

			/* Scalar non-pointer spans inside render_model_definition header */
			mark_skip(ti.unified_off + (uint32_t)offsetof(render_model_definition, section_group_indices), 12u);
			mark_skip(ti.unified_off + (uint32_t)offsetof(render_model_definition, dont_draw_over_cosine_angle), 4u);

			skip_mode_block((uint32_t)offsetof(render_model_definition, compression_info), (uint32_t)sizeof(geometry_compression_info), 64u);
			skip_mode_block((uint32_t)offsetof(render_model_definition, invalid_section_pair_bits), 4u, 65536u);
			skip_mode_block((uint32_t)offsetof(render_model_definition, nodes), (uint32_t)sizeof(render_model_node), 512u);

			/* regions: leave permutations tag_block un-skipped so its pointer gets rebased */
			{
				uint32_t rcnt = 0, rptr = 0;
				memcpy(&rcnt, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, regions), 4);
				memcpy(&rptr, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, regions) + 4u, 4);
				if (rcnt > 0 && rcnt <= 64u && rptr != 0)
				{
					uint32_t r_off = resolve_mcc_off(rptr);
					uint32_t r_stride = (uint32_t)sizeof(render_model_region);
					if (r_off < data_base_size && r_off + rcnt * r_stride <= data_base_size)
					{
						for (uint32_t r = 0; r < rcnt; r++)
						{
							uint32_t reg_off = r_off + r * r_stride;
							mark_skip(reg_off, 8u); /* name, unknown04 */
							uint32_t pcnt = 0, pptr = 0;
							memcpy(&pcnt, unified.data() + reg_off + (uint32_t)offsetof(render_model_region, permutations), 4);
							memcpy(&pptr, unified.data() + reg_off + (uint32_t)offsetof(render_model_region, permutations) + 4u, 4);
							if (pcnt > 0 && pcnt <= 256u && pptr != 0)
							{
								uint32_t p_off = resolve_mcc_off(pptr);
								uint32_t p_bytes = pcnt * (uint32_t)sizeof(render_model_permutation);
								if (p_off < data_base_size && p_off + p_bytes <= data_base_size)
								{
									mark_skip(p_off, p_bytes);
								}
							}
						}
					}
				}
			}

			/* sections: leave section_info.compression_info tag_block (+0x1C..+0x23) and block_info (+0x38..) for their own handling */
			{
				uint32_t scnt = 0, sptr = 0;
				memcpy(&scnt, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, sections), 4);
				memcpy(&sptr, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, sections) + 4u, 4);
				if (scnt > 0 && scnt <= 4096u && sptr != 0)
				{
					uint32_t s_off = resolve_mcc_off(sptr);
					uint32_t s_stride = (uint32_t)sizeof(render_model_section);
					if (s_off < data_base_size && s_off + scnt * s_stride <= data_base_size)
					{
						for (uint32_t s = 0; s < scnt; s++)
						{
							uint32_t sec_off = s_off + s * s_stride;
							mark_skip(sec_off, 0x1Cu);
							uint32_t cc = 0, cp = 0;
							memcpy(&cc, unified.data() + sec_off + 0x1Cu, 4);
							memcpy(&cp, unified.data() + sec_off + 0x20u, 4);
							if (cc > 0 && cc <= 16u && cp != 0)
							{
								uint32_t c_off = resolve_mcc_off(cp);
								uint32_t c_bytes = cc * (uint32_t)sizeof(geometry_compression_info);
								if (c_off < data_base_size && c_off + c_bytes <= data_base_size)
								{
									mark_skip(c_off, c_bytes);
								}
							}
							mark_skip(sec_off + 0x24u, 0x14u);
						}
					}
				}
			}

			/* section_groups: leave section_groups itself un-skipped so compound_nodes pointers get rebased */
			{
				uint32_t sg_cnt = 0, sg_ptr = 0;
				memcpy(&sg_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, section_groups), 4);
				memcpy(&sg_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, section_groups) + 4u, 4);
				if (sg_cnt > 0 && sg_cnt <= 64u && sg_ptr != 0)
				{
					uint32_t sg_off = resolve_mcc_off(sg_ptr);
					uint32_t sg_stride = (uint32_t)sizeof(render_model_section_group);
					if (sg_off < data_base_size && sg_off + sg_cnt * sg_stride <= data_base_size)
					{
						for (uint32_t g = 0; g < sg_cnt; g++)
						{
							uint32_t g_off = sg_off + g * sg_stride;
							uint32_t cn_cnt = 0, cn_ptr = 0;
							memcpy(&cn_cnt, unified.data() + g_off + (uint32_t)offsetof(render_model_section_group, compound_nodes), 4);
							memcpy(&cn_ptr, unified.data() + g_off + (uint32_t)offsetof(render_model_section_group, compound_nodes) + 4u, 4);
							if (cn_cnt > 0 && cn_cnt <= 1024u && cn_ptr != 0)
							{
								uint32_t cn_off = resolve_mcc_off(cn_ptr);
								uint32_t cn_bytes = cn_cnt * (uint32_t)sizeof(render_model_compound_node);
								if (cn_off < data_base_size && cn_off + cn_bytes <= data_base_size)
								{
									mark_skip(cn_off, cn_bytes);
								}
							}
						}
					}
				}
			}

			/* marker_groups: leave marker_groups itself un-skipped so markers pointers get rebased */
			{
				uint32_t mg_cnt = 0, mg_ptr = 0;
				memcpy(&mg_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, marker_groups), 4);
				memcpy(&mg_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, marker_groups) + 4u, 4);
				if (mg_cnt > 0 && mg_cnt <= 512u && mg_ptr != 0)
				{
					uint32_t mg_off = resolve_mcc_off(mg_ptr);
					uint32_t mg_stride = (uint32_t)sizeof(render_model_marker_group);
					if (mg_off < data_base_size && mg_off + mg_cnt * mg_stride <= data_base_size)
					{
						for (uint32_t g = 0; g < mg_cnt; g++)
						{
							uint32_t g_off = mg_off + g * mg_stride;
							uint32_t m_cnt = 0, m_ptr = 0;
							memcpy(&m_cnt, unified.data() + g_off + (uint32_t)offsetof(render_model_marker_group, markers), 4);
							memcpy(&m_ptr, unified.data() + g_off + (uint32_t)offsetof(render_model_marker_group, markers) + 4u, 4);
							if (m_cnt > 0 && m_cnt <= 1024u && m_ptr != 0)
							{
								uint32_t m_off = resolve_mcc_off(m_ptr);
								uint32_t m_bytes = m_cnt * (uint32_t)sizeof(render_model_marker);
								if (m_off < data_base_size && m_off + m_bytes <= data_base_size)
								{
									mark_skip(m_off, m_bytes);
								}
							}
						}
					}
				}
			}

			/* materials: leave materials itself un-skipped so properties pointers get rebased */
			{
				uint32_t mat_cnt = 0, mat_ptr = 0;
				memcpy(&mat_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, materials), 4);
				memcpy(&mat_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(render_model_definition, materials) + 4u, 4);
				if (mat_cnt > 0 && mat_cnt <= 1024u && mat_ptr != 0)
				{
					uint32_t mat_off = resolve_mcc_off(mat_ptr);
					uint32_t mat_stride = (uint32_t)sizeof(geometry_material);
					if (mat_off < data_base_size && mat_off + mat_cnt * mat_stride <= data_base_size)
					{
						for (uint32_t m = 0; m < mat_cnt; m++)
						{
							uint32_t m_off = mat_off + m * mat_stride;
							uint32_t p_cnt = 0, p_ptr = 0;
							memcpy(&p_cnt, unified.data() + m_off + (uint32_t)offsetof(geometry_material, properties), 4);
							memcpy(&p_ptr, unified.data() + m_off + (uint32_t)offsetof(geometry_material, properties) + 4u, 4);
							if (p_cnt > 0 && p_cnt <= 64u && p_ptr != 0)
							{
								uint32_t p_off = resolve_mcc_off(p_ptr);
								uint32_t p_bytes = p_cnt * (uint32_t)sizeof(geometry_material_property);
								if (p_off < data_base_size && p_off + p_bytes <= data_base_size)
								{
									mark_skip(p_off, p_bytes);
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'wgit' && ti.size >= 0x40u && ti.unified_off + 0x40u <= data_base_size)
		{
			/* Protect non-pointer header spans and leaf widget arrays inside wgit while leaving
			 * every tag_block header un-skipped so deduplicated cross-tag UI blocks rebase cleanly.
			 */
			auto skip_ui_blk = [&](uint32_t base_off, uint32_t field_off, uint32_t elem_size, uint32_t max_cnt)
			{
				if (base_off + field_off + 8u > data_base_size) return;
				uint32_t cnt = 0, ptr = 0;
				memcpy(&cnt, unified.data() + base_off + field_off, 4);
				memcpy(&ptr, unified.data() + base_off + field_off + 4u, 4);
				if (cnt > 0 && cnt <= max_cnt && ptr != 0)
				{
					uint32_t off = resolve_mcc_off(ptr);
					uint32_t bytes = cnt * elem_size;
					if (bytes > 0 && off < data_base_size && off + bytes <= data_base_size)
					{
						mark_skip(off, bytes);
					}
				}
			};
			mark_skip(ti.unified_off + 0x00u, 0x20u); /* flags, screen_id, button_key_type, text_color, string_list */
			mark_skip(ti.unified_off + 0x28u, 0x08u); /* shape_group_index, unknown2A, header_string_id */
			if (ti.size >= k_mcc_wgit_header_size && ti.unified_off + k_mcc_wgit_header_size <= data_base_size)
			{
				mark_skip(ti.unified_off + 0x40u, k_mcc_wgit_header_size - 0x40u);
			}
			skip_ui_blk(ti.unified_off, (uint32_t)offsetof(s_user_interface_screen_widget_definition, local_bitmaps), (uint32_t)sizeof(tag_reference), 256u);

			uint32_t pcnt = 0, pptr = 0;
			memcpy(&pcnt, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes), 4);
			memcpy(&pptr, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes) + 4u, 4);
			if (pcnt > 0 && pcnt <= 64u && pptr != 0)
			{
				uint32_t p_base = resolve_mcc_off(pptr);
				uint32_t p_stride = (uint32_t)sizeof(s_window_pane_reference);
				if (p_base < data_base_size && p_base + pcnt * p_stride <= data_base_size)
				{
					for (uint32_t pi = 0; pi < pcnt; pi++)
					{
						uint32_t p_off = p_base + pi * p_stride;
						mark_skip(p_off, 0x04u); /* unknown0, animation_index */
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, buttons),       (uint32_t)sizeof(s_button_widget_reference), 256u);
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, lists),         (uint32_t)sizeof(s_list_reference),          64u);
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, text_blocks),   (uint32_t)sizeof(s_text_block_reference),    256u);
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks), (uint32_t)sizeof(s_bitmap_block_reference),  256u);
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, hud_blocks),    (uint32_t)sizeof(s_hud_block_reference),     256u);
						skip_ui_blk(p_off, (uint32_t)offsetof(s_window_pane_reference, player_blocks), (uint32_t)sizeof(s_player_block_reference),  64u);

						/* model_scene_blocks: leave objects/lights tag_blocks un-skipped */
						uint32_t mcnt = 0, mptr = 0;
						memcpy(&mcnt, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, model_scene_blocks), 4);
						memcpy(&mptr, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, model_scene_blocks) + 4u, 4);
						if (mcnt > 0 && mcnt <= 64u && mptr != 0)
						{
							uint32_t m_base = resolve_mcc_off(mptr);
							uint32_t m_stride = (uint32_t)sizeof(s_ui_model_scene_reference);
							if (m_base < data_base_size && m_base + mcnt * m_stride <= data_base_size)
							{
								for (uint32_t mi = 0; mi < mcnt; mi++)
								{
									uint32_t m_off = m_base + mi * m_stride;
									mark_skip(m_off, (uint32_t)offsetof(s_ui_model_scene_reference, objects));
									uint32_t after_lights = (uint32_t)offsetof(s_ui_model_scene_reference, lights) + 8u;
									if (after_lights < m_stride)
									{
										mark_skip(m_off + after_lights, m_stride - after_lights);
									}
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'skin' && ti.size >= sizeof(s_list_item_skin_definition) && ti.unified_off + sizeof(s_list_item_skin_definition) <= data_base_size)
		{
			auto skip_ui_blk = [&](uint32_t base_off, uint32_t field_off, uint32_t elem_size, uint32_t max_cnt)
			{
				if (base_off + field_off + 8u > data_base_size) return;
				uint32_t cnt = 0, ptr = 0;
				memcpy(&cnt, unified.data() + base_off + field_off, 4);
				memcpy(&ptr, unified.data() + base_off + field_off + 4u, 4);
				if (cnt > 0 && cnt <= max_cnt && ptr != 0)
				{
					uint32_t off = resolve_mcc_off(ptr);
					uint32_t bytes = cnt * elem_size;
					if (bytes > 0 && off < data_base_size && off + bytes <= data_base_size)
					{
						mark_skip(off, bytes);
					}
				}
			};
			mark_skip(ti.unified_off, (uint32_t)offsetof(s_list_item_skin_definition, item_animations));
			uint32_t acnt = 0, aptr = 0;
			memcpy(&acnt, unified.data() + ti.unified_off + (uint32_t)offsetof(s_list_item_skin_definition, item_animations), 4);
			memcpy(&aptr, unified.data() + ti.unified_off + (uint32_t)offsetof(s_list_item_skin_definition, item_animations) + 4u, 4);
			if (acnt > 0 && acnt <= 64u && aptr != 0)
			{
				uint32_t a_base = resolve_mcc_off(aptr);
				uint32_t a_stride = (uint32_t)sizeof(s_single_animation_reference);
				if (a_base < data_base_size && a_base + acnt * a_stride <= data_base_size)
				{
					for (uint32_t ai = 0; ai < acnt; ai++)
					{
						uint32_t a_off = a_base + ai * a_stride;
						mark_skip(a_off, (uint32_t)offsetof(s_single_animation_reference, keyframes));
						skip_ui_blk(a_off, (uint32_t)offsetof(s_single_animation_reference, keyframes), (uint32_t)sizeof(s_animation_keyframe_reference), 256u);
					}
				}
			}
			skip_ui_blk(ti.unified_off, (uint32_t)offsetof(s_list_item_skin_definition, text_blocks),   (uint32_t)sizeof(s_text_block_reference),   256u);
			skip_ui_blk(ti.unified_off, (uint32_t)offsetof(s_list_item_skin_definition, bitmap_blocks), (uint32_t)sizeof(s_bitmap_block_reference), 256u);
			skip_ui_blk(ti.unified_off, (uint32_t)offsetof(s_list_item_skin_definition, hud_blocks),    (uint32_t)sizeof(s_hud_block_reference),    256u);
			skip_ui_blk(ti.unified_off, (uint32_t)offsetof(s_list_item_skin_definition, player_blocks), (uint32_t)sizeof(s_player_block_reference), 64u);
		}
		else if (ti.group_tag == 'wigl' && ti.size >= sizeof(s_user_interface_shared_globals) && ti.unified_off + sizeof(s_user_interface_shared_globals) <= data_base_size)
		{
			mark_skip(ti.unified_off + 0x00u, 0x88u);
			mark_skip(ti.unified_off + 0x90u, 0x90u);
			mark_skip(ti.unified_off + 0x140u, 0x18u);
			if (sizeof(s_user_interface_shared_globals) > 0x160u)
			{
				mark_skip(ti.unified_off + 0x160u, (uint32_t)sizeof(s_user_interface_shared_globals) - 0x160u);
			}
			uint32_t scnt = 0, sptr = 0;
			memcpy(&scnt, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_shared_globals, list_item_skins), 4);
			memcpy(&sptr, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_shared_globals, list_item_skins) + 4u, 4);
			if (scnt > 0 && scnt <= 256u && sptr != 0)
			{
				uint32_t s_off = resolve_mcc_off(sptr);
				uint32_t s_bytes = scnt * (uint32_t)sizeof(tag_reference);
				if (s_off < data_base_size && s_off + s_bytes <= data_base_size)
				{
					mark_skip(s_off, s_bytes);
				}
			}
		}
	}

	/* Protect ALL geometry_block_info metadata and geometry_block_resource[] arrays in mode/PRTM/DECR/weat
	 * so resource_data_offset fields are never mistaken for tag pointers (while leaving resources.address rebased).
	 */
	uint32_t protected_geo_blocks = 0;
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.orig_addr == 0 || ti.size < 0x24u || ti.unified_off + ti.size > data_base_size) continue;
		if (ti.group_tag != 'mode' && ti.group_tag != 'PRTM' && ti.group_tag != 'DECR' && ti.group_tag != 'weat') continue;

		uint8_t const *tb = unified.data() + ti.unified_off;
		for (uint32_t rel = 0; rel + 0x24u <= ti.size; rel += 4u)
		{
			uint32_t owner = 0;
			memcpy(&owner, tb + rel + 0x18u, 4);
			if (owner != ti.tag_index) continue;
			uint32_t boff = 0, bsz = 0, ssz = 0, rsz = 0, rcnt = 0, rptr = 0;
			memcpy(&boff, tb + rel + 0x00u, 4);
			memcpy(&bsz,  tb + rel + 0x04u, 4);
			memcpy(&ssz,  tb + rel + 0x08u, 4);
			memcpy(&rsz,  tb + rel + 0x0Cu, 4);
			memcpy(&rcnt, tb + rel + 0x10u, 4);
			memcpy(&rptr, tb + rel + 0x14u, 4);
			if (bsz >= 12u && ssz > 0u && ssz < 0x10000u && rsz < bsz && bsz == ssz + rsz + 12u &&
				rcnt >= 1u && rcnt <= 256u && (rptr & 3u) == 0u)
			{
				mark_skip(ti.unified_off + rel, 16u);         /* boff, bsz, ssz, rsz */
				/* leave rel + 0x10 (resources tag_block) UN-SKIPPED so rptr gets rebased */
				mark_skip(ti.unified_off + rel + 0x18u, 12u); /* owner, section_off, runtime_idx */
				uint32_t r_off = (uses_shared && rptr >= map_vbase) ? (shared_end_aligned + (rptr - map_vbase)) : rptr;
				if (r_off + rcnt * 16u <= data_base_size)
				{
					mark_skip(r_off, rcnt * 16u);
					if (ti.group_tag == 'mode' && ssz == 120u)
					{
						/* MCC PC geometry_section is 4 bytes longer than Xbox (0x48 vs 0x44), shifting
						 * render_model_section_data fields after geometry_section (including node_map
						 * at Xbox +0x64 vs MCC +0x68) by +4. Keep section_data_size=120 so on-disk blkh
						 * block_get_total_size/resource_data_base stay exact, and remap locators >= 0x48.
						 */
						for (uint32_t ri = 0; ri < rcnt; ri++)
						{
							uint32_t res_off = r_off + ri * 16u;
							int16_t ploc = 0;
							memcpy(&ploc, unified.data() + res_off + 4u, 2);
							if (ploc >= 0x48 && ploc <= 0x6C)
							{
								ploc = (int16_t)(ploc - 4);
								memcpy(unified.data() + res_off + 4u, &ploc, 2);
							}
						}
					}
				}
				protected_geo_blocks++;
			}
		}
	}

	/* Build exact sorted list of 4-byte-aligned short string_ids (len 1..7) from the map's
	 * string_id table so rebase_tag_pointers_in_slice() never creates 32 KB dead zones at
	 * 0x0100xxxx..0x0700xxxx on large campaign maps (e.g. 03a_oldmombasa hlmt 4437 @ 0x01005074).
	 */
	std::vector<uint32_t> aligned_short_sids;
	{
		uint32_t sid_count_scan = std::min<uint32_t>(mh->string_id_count, k_mcc_max_string_id_count);
		uint32_t sid_data_scan = std::min<uint32_t>(mh->string_id_data_size, k_mcc_max_string_id_buf);
		uint32_t sid_idx_bytes = 0;
		if (sid_count_scan > 0 && sid_data_scan > 0 &&
			checked_mul_u32(sid_count_scan, 4u, &sid_idx_bytes) &&
			range_in_bounds(mh->string_id_index_offset, sid_idx_bytes, map_raw.size()) &&
			range_in_bounds(mh->string_id_data_offset, sid_data_scan, map_raw.size()))
		{
			aligned_short_sids.resize((size_t)((sid_count_scan + 3u) >> 2));
			uint32_t const *sid_indices = (uint32_t const *)(map_raw.data() + mh->string_id_index_offset);
			char const *sid_data = (char const *)(map_raw.data() + mh->string_id_data_offset);
			size_t sid_found = mcc_collect_aligned_short_string_ids(
				sid_count_scan,
				sid_indices,
				sid_data,
				sid_data_scan,
				aligned_short_sids.data(),
				aligned_short_sids.size());
			aligned_short_sids.resize(sid_found);
		}
	}

	/* Rebase tag_data pointers inside the non-header data region (skipping raw payloads & sbsp/ltmp) */
	uint32_t shared_data_end = uses_shared ? shared_tags_sz : 0;
	uint32_t map_vstart = uses_shared ? (map_vbase + self_inst_end) : self_inst_end;
	uint32_t map_vend = uses_shared ? (map_vbase + mh->tags_size) : mh->tags_size;
	uint32_t min_valid_low = uses_shared ? shared_inst_end : self_inst_end;

	if (uses_shared)
	{
		/* Keep shared and map-local pointer rebase ranges strictly disjoint so small integer fields
		 * (e.g. c_object_identifier origin/type words inside map-local scnr) are never mistaken for
		 * shared.map pointers and falsely rebased by +0x80061000.
		 */
		rebase_tag_pointers_in_slice(unified.data(), shared_inst_end, shared_tags_sz - shared_inst_end,
			shared_data_end, shared_end_aligned, map_vbase, 0, 0, shared_inst_end,
			skip_word.data(), skip_word_count, aligned_short_sids.data(), aligned_short_sids.size());
		rebase_tag_pointers_in_slice(unified.data(), shared_end_aligned + self_inst_end, mh->tags_size - self_inst_end,
			0, shared_end_aligned, map_vbase, map_vstart, map_vend, map_vstart,
			skip_word.data(), skip_word_count, aligned_short_sids.data(), aligned_short_sids.size());
	}
	else
	{
		/* MCC standalone maps deduplicate identical tag_block payloads across tags of the same
		 * group (e.g. hlmt/jmad), so valid pointers can target other tags within
		 * [self_inst_end, mh->tags_size). False rebasing of scalar fields is prevented by the
		 * per-group skip_word masks above; sbsp/ltmp use their own strict loop below.
		 */
		rebase_tag_pointers_in_slice(unified.data(), self_inst_end, mh->tags_size - self_inst_end,
			0, 0, 0, self_inst_end, mh->tags_size, self_inst_end,
			skip_word.data(), skip_word_count, aligned_short_sids.data(), aligned_short_sids.size());
	}

	/* Dedicated strict self-tag rebasing for sbsp & ltmp (also skips collision_bsp raw leaf arrays). */
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if ((ti.group_tag != 'sbsp' && ti.group_tag != 'ltmp') || ti.orig_addr == 0 || ti.size < 8) continue;
		if (ti.unified_off + ti.size > data_base_size) continue;

		uint32_t local_words = (ti.size + 3u) >> 2;
		std::vector<uint8_t> self_skip(local_words, 0);
		auto mark_self_skip = [&](uint32_t rel_off, uint32_t byte_len)
		{
			if (byte_len == 0 || rel_off >= ti.size) return;
			uint32_t end_rel = rel_off + byte_len;
			if (end_rel > ti.size || end_rel < rel_off) end_rel = ti.size;
			uint32_t ws = rel_off >> 2;
			uint32_t we = (end_rel + 3u) >> 2;
			if (we > local_words) we = local_words;
			memset(self_skip.data() + ws, 1, we - ws);
		};

		if (ti.group_tag == 'sbsp' && ti.size >= 0x1C)
		{
			static uint32_t const k_col_elem_sizes[8] = { 8, 16, 4, 4, 16, 8, 12, 16 };
			uint32_t cb_count = 0, cb_ptr = 0;
			memcpy(&cb_count, unified.data() + ti.unified_off + 0x14, 4);
			memcpy(&cb_ptr, unified.data() + ti.unified_off + 0x18, 4);
			if (cb_count > 0 && cb_count <= 64 && cb_ptr >= ti.orig_addr && cb_ptr < ti.orig_addr + ti.size)
			{
				uint32_t cb_rel = cb_ptr - ti.orig_addr;
				for (uint32_t c = 0; c < cb_count; c++)
				{
					uint32_t entry_rel = cb_rel + c * 0x44u;
					if (entry_rel + 0x40u > ti.size) break;
					for (uint32_t k = 0; k < 8; k++)
					{
						uint32_t lc = 0, lp = 0;
						memcpy(&lc, unified.data() + ti.unified_off + entry_rel + k * 8u, 4);
						memcpy(&lp, unified.data() + ti.unified_off + entry_rel + k * 8u + 4u, 4);
						if (lc > 0 && lc <= 0x00400000u && lp >= ti.orig_addr && lp < ti.orig_addr + ti.size)
						{
							mark_self_skip(lp - ti.orig_addr, lc * k_col_elem_sizes[k]);
						}
					}
				}
			}

			/* Protect instanced_geometry_definitions collision_bsp leaf arrays and bsp_physics */
			if (ti.size >= 0x140u)
			{
				uint32_t ig_cnt = 0, ig_ptr = 0;
				memcpy(&ig_cnt, unified.data() + ti.unified_off + 0x138u, 4);
				memcpy(&ig_ptr, unified.data() + ti.unified_off + 0x13Cu, 4);
				if (ig_cnt > 0 && ig_cnt <= 4096u && ig_ptr >= ti.orig_addr && ig_ptr < ti.orig_addr + ti.size)
				{
					uint32_t ig_base_rel = ig_ptr - ti.orig_addr;
					for (uint32_t g = 0; g < ig_cnt; g++)
					{
						uint32_t ig_rel = ig_base_rel + g * 0xC8u;
						if (ig_rel + 0xC8u > ti.size) break;
						for (uint32_t k = 0; k < 8; k++)
						{
							uint32_t lc = 0, lp = 0;
							memcpy(&lc, unified.data() + ti.unified_off + ig_rel + 0x70u + k * 8u, 4);
							memcpy(&lp, unified.data() + ti.unified_off + ig_rel + 0x70u + k * 8u + 4u, 4);
							if (lc > 0 && lc <= 0x00400000u && lp >= ti.orig_addr && lp < ti.orig_addr + ti.size)
							{
								mark_self_skip(lp - ti.orig_addr, lc * k_col_elem_sizes[k]);
							}
						}
						uint32_t bp_cnt = 0, bp_ptr = 0;
						memcpy(&bp_cnt, unified.data() + ti.unified_off + ig_rel + 0xB0u, 4);
						memcpy(&bp_ptr, unified.data() + ti.unified_off + ig_rel + 0xB4u, 4);
						if (bp_cnt > 0 && bp_cnt <= 64u && bp_ptr >= ti.orig_addr && bp_ptr < ti.orig_addr + ti.size)
						{
							mark_self_skip(bp_ptr - ti.orig_addr, bp_cnt * 0xA0u);
						}
					}
				}
			}

			/* Protect cluster leaf arrays (portal_indices, instanced_geometry_indices, index_reorder_table,
			 * collision_mopp_code) and cluster_portals[].vertices so short/word indices are never falsely rebased. */
			if (ti.size >= sizeof(structure_bsp))
			{
				uint32_t cl_cnt = 0, cl_ptr = 0;
				uint32_t cp_cnt = 0, cp_ptr = 0;
				memcpy(&cl_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(structure_bsp, clusters), 4);
				memcpy(&cl_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(structure_bsp, clusters) + 4u, 4);
				if (cl_cnt > 0 && cl_cnt <= 1024u && cl_ptr >= ti.orig_addr && cl_ptr < ti.orig_addr + ti.size)
				{
					uint32_t cl_base_rel = cl_ptr - ti.orig_addr;
					for (uint32_t c = 0; c < cl_cnt; c++)
					{
						uint32_t c_rel = cl_base_rel + c * (uint32_t)sizeof(structure_cluster);
						if (c_rel + sizeof(structure_cluster) > ti.size) break;
						auto skip_cl_blk = [&](uint32_t f_off, uint32_t esz)
						{
							uint32_t cnt = 0, ptr = 0;
							memcpy(&cnt, unified.data() + ti.unified_off + c_rel + f_off, 4);
							memcpy(&ptr, unified.data() + ti.unified_off + c_rel + f_off + 4u, 4);
							if (cnt > 0 && cnt <= 0x00400000u && ptr >= ti.orig_addr && ptr < ti.orig_addr + ti.size)
								mark_self_skip(ptr - ti.orig_addr, cnt * esz);
						};
						skip_cl_blk((uint32_t)offsetof(structure_cluster, portal_indices), sizeof(short));
						skip_cl_blk((uint32_t)offsetof(structure_cluster, instanced_geometry_indices), sizeof(word));
						skip_cl_blk((uint32_t)offsetof(structure_cluster, index_reorder_table), sizeof(word));
						skip_cl_blk((uint32_t)offsetof(structure_cluster, collision_mopp_code), 1u);
					}
				}
				memcpy(&cp_cnt, unified.data() + ti.unified_off + (uint32_t)offsetof(structure_bsp, cluster_portals), 4);
				memcpy(&cp_ptr, unified.data() + ti.unified_off + (uint32_t)offsetof(structure_bsp, cluster_portals) + 4u, 4);
				if (cp_cnt > 0 && cp_cnt <= 2048u && cp_ptr >= ti.orig_addr && cp_ptr < ti.orig_addr + ti.size)
				{
					uint32_t cp_base_rel = cp_ptr - ti.orig_addr;
					for (uint32_t p = 0; p < cp_cnt; p++)
					{
						uint32_t p_rel = cp_base_rel + p * (uint32_t)sizeof(cluster_portal);
						if (p_rel + sizeof(cluster_portal) > ti.size) break;
						uint32_t v_cnt = 0, v_ptr = 0;
						memcpy(&v_cnt, unified.data() + ti.unified_off + p_rel + (uint32_t)offsetof(cluster_portal, vertices), 4);
						memcpy(&v_ptr, unified.data() + ti.unified_off + p_rel + (uint32_t)offsetof(cluster_portal, vertices) + 4u, 4);
						if (v_cnt > 0 && v_cnt <= 1024u && v_ptr >= ti.orig_addr && v_ptr < ti.orig_addr + ti.size)
							mark_self_skip(v_ptr - ti.orig_addr, v_cnt * sizeof(real_point3d));
					}
				}
				/* port: protect instanced_geometry_instances (float world transforms/bounds), runtime_decals,
				 * markers, environment_objects, and transparent_planes from heuristic pointer rebasing. */
				auto skip_sbsp_flat_blk = [&](uint32_t field_off, uint32_t elem_sz, uint32_t max_cnt)
				{
					uint32_t bcnt = 0, bptr = 0;
					memcpy(&bcnt, unified.data() + ti.unified_off + field_off, 4);
					memcpy(&bptr, unified.data() + ti.unified_off + field_off + 4u, 4);
					if (bcnt > 0 && bcnt <= max_cnt && bptr >= ti.orig_addr && bptr < ti.orig_addr + ti.size)
					{
						uint64_t bytes64 = (uint64_t)bcnt * (uint64_t)elem_sz;
						uint32_t rel = bptr - ti.orig_addr;
						if (bytes64 > 0 && rel + bytes64 <= ti.size)
							mark_self_skip(rel, (uint32_t)bytes64);
					}
				};
				skip_sbsp_flat_blk((uint32_t)offsetof(structure_bsp, instanced_geometry_instances), (uint32_t)sizeof(structure_instanced_geometry_instance), 4096u);
				skip_sbsp_flat_blk((uint32_t)offsetof(structure_bsp, runtime_decals), 16u, 8192u);
				skip_sbsp_flat_blk((uint32_t)offsetof(structure_bsp, markers), 60u, 2048u);
				skip_sbsp_flat_blk((uint32_t)offsetof(structure_bsp, environment_objects), 104u, 4096u);
				skip_sbsp_flat_blk((uint32_t)offsetof(structure_bsp, transparent_planes), 20u, 8192u);
			}
		}

		/* Also protect geometry_block_info & geometry_block_resource[] inside sbsp/ltmp */
		if (ti.size >= 0x24u)
		{
			uint8_t const *tb = unified.data() + ti.unified_off;
			for (uint32_t rel = 0; rel + 0x24u <= ti.size; rel += 4u)
			{
				uint32_t owner = 0;
				memcpy(&owner, tb + rel + 0x18u, 4);
				if (owner != ti.tag_index) continue;
				uint32_t bsz = 0, ssz = 0, rsz = 0, rcnt = 0, rptr = 0;
				memcpy(&bsz,  tb + rel + 0x04u, 4);
				memcpy(&ssz,  tb + rel + 0x08u, 4);
				memcpy(&rsz,  tb + rel + 0x0Cu, 4);
				memcpy(&rcnt, tb + rel + 0x10u, 4);
				memcpy(&rptr, tb + rel + 0x14u, 4);
				if (bsz >= 12u && ssz > 0u && ssz < 0x10000u && rsz < bsz && bsz == ssz + rsz + 12u &&
					rcnt >= 1u && rcnt <= 256u && (rptr & 3u) == 0u)
				{
					mark_self_skip(rel, 16u);
					/* leave rel + 0x10 (resources tag_block) UN-SKIPPED */
					mark_self_skip(rel + 0x18u, 12u);
					if (rptr >= ti.orig_addr && rptr < ti.orig_addr + ti.size)
					{
						mark_self_skip(rptr - ti.orig_addr, rcnt * 16u);
					}
					protected_geo_blocks++;
				}
			}
		}

		uint32_t limit = ti.size - 8;
		for (uint32_t rel = 0; rel <= limit; rel += 4)
		{
			uint32_t w0 = rel >> 2;
			uint32_t w1 = (rel + 4) >> 2;
			if (self_skip[w0] || self_skip[w1]) continue;
			uint32_t cnt = 0, ptr = 0;
			memcpy(&cnt, unified.data() + ti.unified_off + rel, 4);
			memcpy(&ptr, unified.data() + ti.unified_off + rel + 4, 4);
			if (cnt == 0 || cnt > 0x00400000u) continue;
			if ((ptr & 3u) != 0) continue;
			if (ptr < ti.orig_addr || ptr >= ti.orig_addr + ti.size) continue;
			uint32_t rebased = rebase_mcc_ptr(ptr, shared_end_aligned, map_vbase);
			memcpy(unified.data() + ti.unified_off + rel + 4, &rebased, 4);
		}

		/* Compact MCC 52-byte c_decorator_cache_block arrays in sbsp->decorator_placement->m_cache_blocks
		 * to Xbox 44-byte stride (after strict self-tag rebasing so dp_ptr, cb_ptr, and resources ptr are valid).
		 */
		if (ti.group_tag == 'sbsp' && ti.size >= 0x23Cu)
		{
			uint32_t sbsp_rebased_base = rebase_mcc_ptr(ti.orig_addr, shared_end_aligned, map_vbase);
			uint32_t dp_cnt = 0, dp_ptr = 0;
			memcpy(&dp_cnt, unified.data() + ti.unified_off + 0x234u, 4);
			memcpy(&dp_ptr, unified.data() + ti.unified_off + 0x238u, 4);
			if (dp_cnt > 0 && dp_cnt <= 256u && dp_ptr >= sbsp_rebased_base && dp_ptr < sbsp_rebased_base + ti.size)
			{
				uint32_t dp_rel = dp_ptr - sbsp_rebased_base;
				if ((size_t)dp_cnt <= (ti.size - dp_rel) / 0x30u)
				{
					uint32_t compacted_total = 0;
					for (uint32_t di = 0; di < dp_cnt; ++di)
					{
						uint32_t def_rel = dp_rel + di * 0x30u;
						uint32_t cb_cnt = 0, cb_ptr = 0;
						memcpy(&cb_cnt, unified.data() + ti.unified_off + def_rel + 0x10u, 4);
						memcpy(&cb_ptr, unified.data() + ti.unified_off + def_rel + 0x14u, 4);
						if (cb_cnt > 0 && cb_cnt <= 4096u && cb_ptr >= sbsp_rebased_base && cb_ptr < sbsp_rebased_base + ti.size)
						{
							uint32_t cb_rel = cb_ptr - sbsp_rebased_base;
							compacted_total += mcc_compact_decorator_cache_blocks(
								unified.data() + ti.unified_off + cb_rel,
								cb_cnt,
								(size_t)(ti.size - cb_rel));
						}
					}
					if (compacted_total > 0)
					{
						port_log("mcc_content: compacted %u sbsp decorator cache blocks (52B -> 44B) in tag %u",
							compacted_total, i);
					}
				}
			}
		}
	}

	/* Conversion arena at end of unified tag buffer for structs whose MCC size differs from Xbox */
	uint32_t arena_cursor = arena_start_off;
	auto arena_alloc = [&](uint32_t sz) -> uint32_t
	{
		if (sz > k_mcc_max_virtual_tag_size) return 0;
		uint32_t aligned = align_up_u32(sz, 16u);
		if (aligned < sz || aligned > total_tags_size - arena_cursor) return 0;
		uint32_t off = arena_cursor;
		arena_cursor += aligned;
		return off;
	};

	g_mcc.bitmap_resources.clear();
	g_mcc.sound_chunks.clear();
	uint32_t converted_bitms = 0;
	uint32_t converted_lsnds = 0;
	uint32_t converted_jmads = 0;
	uint32_t converted_ughs = 0;
	uint32_t converted_snds = 0;
	uint32_t converted_sncls = 0;
	uint32_t converted_vehis = 0;
	uint32_t converted_chars = 0;
	uint32_t converted_phmos = 0;
	uint32_t converted_sound_chunks = 0;
	uint32_t actual_sh_chks = 0;
	uint32_t actual_loc_chks = 0;

	/* Pre-scan primary (shared/sole) and local ugh! tags so snd! conversion is order-independent
	 * and dual-ugh! maps merge local sounds into g_sound_gestalt cleanly.
	 */
	struct s_mcc_platform_codec { uint8_t sample_rate; uint8_t encoding; uint8_t compression; };
	auto resolve_ugh_off = [&](uint32_t ptr) -> uint32_t
	{
		if (ptr >= k_xbox_physical_tag_base) return ptr - k_xbox_physical_tag_base;
		return (uses_shared && ptr >= map_vbase) ? (shared_end_aligned + (ptr - map_vbase)) : ptr;
	};
	auto read_ugh_blk = [&](uint32_t ugh_off, uint32_t blk_idx, uint32_t elem_sz, uint32_t max_cnt, uint32_t *out_cnt, uint32_t *out_off) -> bool
	{
		*out_cnt = 0;
		*out_off = 0;
		if (ugh_off + (blk_idx + 1u) * 8u > data_base_size) return false;
		uint32_t cnt = 0, ptr = 0;
		memcpy(&cnt, unified.data() + ugh_off + blk_idx * 8u, 4);
		memcpy(&ptr, unified.data() + ugh_off + blk_idx * 8u + 4u, 4);
		if (cnt == 0 || cnt > max_cnt || ptr == 0) return false;
		uint32_t off = resolve_ugh_off(ptr);
		if (off + cnt * elem_sz > data_base_size || off + cnt * elem_sz < off) return false;
		*out_cnt = cnt;
		*out_off = off;
		return true;
	};
	auto read_ugh_lang_chunks = [&](uint32_t ugh_off, uint32_t lang_idx, uint32_t *out_cnt, uint32_t *out_off) -> bool
	{
		*out_cnt = 0;
		*out_off = 0;
		uint32_t lch_cnt = 0, lch_off = 0;
		if (!read_ugh_blk(ugh_off, 12u, 8u, 16u, &lch_cnt, &lch_off)) return false;
		if (lang_idx >= lch_cnt) return false;
		uint32_t cc = 0, cp = 0;
		memcpy(&cc, unified.data() + lch_off + lang_idx * 8u, 4);
		memcpy(&cp, unified.data() + lch_off + lang_idx * 8u + 4u, 4);
		if (cc == 0 || cc > 131072u || cp == 0) return false;
		uint32_t c_src_off = resolve_ugh_off(cp);
		if (c_src_off + cc * 16u > data_base_size || c_src_off + cc * 16u < c_src_off) return false;
		*out_cnt = cc;
		*out_off = c_src_off;
		return true;
	};

	uint32_t primary_ugh_idx = UINT32_MAX;
	uint32_t local_ugh_idx = UINT32_MAX;
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.group_tag != 'ugh!' || ti.orig_addr == 0 || ti.size < 0x78u || ti.unified_off + 0x78u > data_base_size) continue;
		if (uses_shared && ti.orig_addr >= map_vbase)
		{
			if (local_ugh_idx == UINT32_MAX) local_ugh_idx = i;
		}
		else
		{
			if (primary_ugh_idx == UINT32_MAX) primary_ugh_idx = i;
		}
	}
	if (primary_ugh_idx == UINT32_MAX && local_ugh_idx != UINT32_MAX)
	{
		primary_ugh_idx = local_ugh_idx;
		local_ugh_idx = UINT32_MAX;
	}

	std::vector<s_mcc_platform_codec> primary_ugh_codecs;
	std::vector<s_mcc_platform_codec> local_ugh_codecs;
	uint32_t sh_pb_cnt = 0, sh_pb_off = 0;
	uint32_t sh_sc_cnt = 0, sh_sc_off = 0;
	uint32_t sh_imp_cnt = 0, sh_imp_off = 0;
	uint32_t sh_prp_cnt = 0, sh_prp_off = 0;
	uint32_t sh_pr_cnt = 0, sh_pr_off = 0;
	uint32_t sh_perm_cnt = 0, sh_perm_off = 0;
	uint32_t sh_flag_bytes = 0, sh_flag_off = 0;
	uint32_t sh_chk_cnt = 0, sh_chk_off = 0;
	uint32_t sh_chk1_cnt = 0, sh_chk1_off = 0;
	uint32_t sh_promo_cnt = 0, sh_promo_off = 0;
	uint32_t loc_pr_cnt = 0, loc_pr_off = 0;
	uint32_t loc_perm_cnt = 0, loc_perm_off = 0;
	uint32_t loc_chk_cnt = 0, loc_chk_off = 0;
	uint32_t loc_chk1_cnt = 0, loc_chk1_off = 0;

	if (primary_ugh_idx != UINT32_MAX)
	{
		uint32_t pu_off = orig_tags[primary_ugh_idx].unified_off;
		uint32_t c_cnt = 0, c_off = 0;
		if (read_ugh_blk(pu_off, 0u, 3u, 64u, &c_cnt, &c_off))
		{
			primary_ugh_codecs.resize(c_cnt);
			memcpy(primary_ugh_codecs.data(), unified.data() + c_off, c_cnt * 3u);
		}
		read_ugh_blk(pu_off, 1u, 56u, 16384u, &sh_pb_cnt, &sh_pb_off);
		read_ugh_blk(pu_off, 2u, 20u, 16384u, &sh_sc_cnt, &sh_sc_off);
		read_ugh_blk(pu_off, 3u, 4u, 65536u, &sh_imp_cnt, &sh_imp_off);
		read_ugh_blk(pu_off, 4u, 10u, 16384u, &sh_prp_cnt, &sh_prp_off);
		read_ugh_blk(pu_off, 5u, 12u, 65536u, &sh_pr_cnt, &sh_pr_off);
		read_ugh_blk(pu_off, 6u, 16u, 65536u, &sh_perm_cnt, &sh_perm_off);
		read_ugh_blk(pu_off, 11u, 1u, 131072u, &sh_flag_bytes, &sh_flag_off);
		read_ugh_lang_chunks(pu_off, 0u, &sh_chk_cnt, &sh_chk_off);
		read_ugh_lang_chunks(pu_off, 1u, &sh_chk1_cnt, &sh_chk1_off);
		read_ugh_blk(pu_off, 13u, 28u, 4096u, &sh_promo_cnt, &sh_promo_off);
	}
	if (local_ugh_idx != UINT32_MAX)
	{
		uint32_t lu_off = orig_tags[local_ugh_idx].unified_off;
		uint32_t c_cnt = 0, c_off = 0;
		if (read_ugh_blk(lu_off, 0u, 3u, 64u, &c_cnt, &c_off))
		{
			local_ugh_codecs.resize(c_cnt);
			memcpy(local_ugh_codecs.data(), unified.data() + c_off, c_cnt * 3u);
		}
		read_ugh_blk(lu_off, 5u, 12u, 65536u, &loc_pr_cnt, &loc_pr_off);
		read_ugh_blk(lu_off, 6u, 16u, 65536u, &loc_perm_cnt, &loc_perm_off);
		read_ugh_lang_chunks(lu_off, 0u, &loc_chk_cnt, &loc_chk_off);
		read_ugh_lang_chunks(lu_off, 1u, &loc_chk1_cnt, &loc_chk1_off);
	}

	auto convert_mcc_sphere_to_xbox = [](uint8_t const *src, s_physics_model_sphere *dst)
	{
		memset(dst, 0, sizeof(*dst));
		memcpy(dst, src, 0x20u);
		dst->sphere_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		memcpy(&dst->sphere_shape.m_radius, src + 0x38u, 4);
		dst->transform_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		dst->transform_shape.m_childShape = &dst->sphere_shape;
		memcpy(&dst->transform_shape.m_transform, src + 0x60u, 64);
	};

	auto convert_mcc_pill_to_xbox = [](uint8_t const *src, s_physics_model_pill *dst)
	{
		memset(dst, 0, sizeof(*dst));
		memcpy(dst, src, 0x20u);
		dst->pill_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		memcpy(&dst->pill_shape.m_radius, src + 0x38u, 4);
		memcpy(&dst->pill_shape.m_vertexA, src + 0x40u, 16);
		memcpy(&dst->pill_shape.m_vertexB, src + 0x50u, 16);
	};

	/* port: convert MCC phmo rigid_bodies (0xA0 -> 0x90), boxes (0xB0), and polyhedra (0x120) to Xbox layouts.
	 * Verified against MCC containment.map Warthog phmo: mass at +0x40, COM at +0x50, inertia_tensor at +0x60..+0x8F. */
	auto convert_mcc_rigid_body_to_xbox = [](uint8_t const *src, s_physics_model_rigid_body *dst)
	{
		memset(dst, 0, sizeof(*dst));
		memcpy(dst, src, 0x38u);
		dst->shape = NULL;
		memcpy(&dst->mass, src + 0x40u, 4);
		memcpy(&dst->center_of_mass, src + 0x50u, 16);
		memcpy(&dst->inertia_tensor, src + 0x60u, 48);
		memcpy(&dst->bounding_sphere_pad, src + 0x90u, 16);
	};

	auto convert_mcc_box_to_xbox = [](uint8_t const *src, s_physics_model_box *dst)
	{
		memset(dst, 0, sizeof(*dst));
		memcpy(dst, src, 0x20u);
		dst->box_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		memcpy(&dst->box_shape.m_halfExtents, src + 0x40u, 16);
		dst->transform_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		dst->transform_shape.m_childShape = &dst->box_shape;
		memcpy(&dst->transform_shape.m_transform, src + 0x70u, 64);
	};

	auto convert_mcc_polyhedron_to_xbox = [](uint8_t const *src, s_physics_model_polyhedron *dst)
	{
		memset(dst, 0, sizeof(*dst));
		memcpy(dst, src, 0x20u);
		dst->polyhedron_shape.m_referenceCount = k_minimum_physics_model_shape_reference_count;
		memcpy(&dst->polyhedron_shape.m_aabbHalfExtents, src + 0x40u, 16);
		memcpy(&dst->polyhedron_shape.m_aabbCenter, src + 0x50u, 16);
	};

	/* Convert MCC tag instances to Xbox 02.09.27.09809 layouts in arena where needed */
	for (uint32_t i = 0; i < tag_count; i++)
	{
		s_orig_tag_info const &ti = orig_tags[i];
		if (ti.orig_addr == 0 || ti.unified_off >= data_base_size)
		{
			uinst[i].address = 0;
			continue;
		}

		uint32_t rebased_tag_va = k_xbox_physical_tag_base + ti.unified_off;
		uint32_t rebased_tag_size = ti.size;

		if (ti.group_tag == BITMAP_GROUP_TAG && ti.size >= k_mcc_bitmap_group_size)
		{
			/* Convert MCC bitmap_group (0x50 -> 0x4C) and bitmap_data[] (0xA8 -> 0x74) into arena */
			uint32_t grp_off = arena_alloc(sizeof(bitmap_group));
			if (grp_off != 0)
			{
				uint8_t const *src_grp = unified.data() + ti.unified_off;
				bitmap_group *dst_grp = (bitmap_group *)(unified.data() + grp_off);
				memcpy(dst_grp, src_grp, 0x44); /* 0x00..0x43 identical */
				/* Read MCC bitmaps tag_block at +0x44 (already rebased to Xbox VA) */
				uint32_t bm_count = 0;
				uint32_t bm_va = 0;
				memcpy(&bm_count, src_grp + 0x44, 4);
				memcpy(&bm_va, src_grp + 0x48, 4);
				dst_grp->bitmaps.count = (long)bm_count;
				dst_grp->bitmaps.address = NULL;

				auto snap_it = raw_bitm_snaps.find(i);
				if (snap_it != raw_bitm_snaps.end() && !snap_it->second.entries.empty())
				{
					s_raw_bitm_snapshot const &snap = snap_it->second;
					uint32_t bm_count = snap.bm_count;
					dst_grp->bitmaps.count = (long)bm_count;
					uint32_t dst_arr_off = arena_alloc(bm_count * sizeof(bitmap_data));
					if (dst_arr_off != 0)
					{
						dst_grp->bitmaps.address = (void *)(uintptr_t)(k_xbox_physical_tag_base + dst_arr_off);
						for (uint32_t j = 0; j < bm_count; j++)
						{
							s_mcc_bitmap_data const *sbm = &snap.entries[j];
							bitmap_data *dbm = (bitmap_data *)(unified.data() + dst_arr_off + j * sizeof(bitmap_data));
							memset(dbm, 0, sizeof(*dbm));
							/* Copy identical 0x00..0x1B header */
							memcpy(dbm, sbm, 0x1C);
							dbm->pixels_offset[0] = NONE;
							dbm->pixels_offset[1] = NONE;
							dbm->pixels_offset[2] = NONE;
							dbm->cache_block_index[0] = NONE;
							dbm->cache_block_index[1] = NONE;
							dbm->cache_block_index[2] = NONE;
							dbm->pixels_size[0] = 0;
							dbm->pixels_size[1] = 0;
							dbm->pixels_size[2] = 0;
							dbm->base_address = NULL;
							dbm->hardware_format = (void *)&k_mcc_dummy_hw_texture;
							dbm->hardware_format_lruv_age = LONG_MAX;
							dbm->tag_index = (long)ti.tag_index;
							/* Mark cached; leave _bitmap_linear_bit unchanged so Halo 2 UI UV scaling stays normalized [0,1]. */
							dbm->flags |= (word)(1u << _bitmap_cached_bit);
							dbm->flags &= (word)~(1u << _bitmap_swizzled_bit);

							/* port: preserve true physical pixel dimensions in dbm->width/height so
							 * linear HUD UV scaling and textures.dat decode always match physical texels.
							 * Record draw-time logical HUD scale (0.5f for MCC 2x HD HUD bitmaps) separately
							 * so custom 1x/2x HUDs and stock Xbox HUDs never shear or mutate tag storage. */
							float hud_draw_scale = 1.0f;
							float ui_draw_scale = 1.0f;
							{
								char const *bm_tname = NULL;
								auto lookup_tn = [](std::vector<uint8_t> const &raw_vec, uint32_t idx) -> char const *
								{
									if (raw_vec.size() < k_mcc_map_header_size) return NULL;
									s_mcc_map_header const *h = (s_mcc_map_header const *)raw_vec.data();
									if (idx >= h->tag_name_count) return NULL;
									uint32_t ioff = h->tag_name_index_offset + idx * 4u;
									if (ioff + 4u > raw_vec.size()) return NULL;
									uint32_t noff = 0xFFFFFFFFu;
									memcpy(&noff, raw_vec.data() + ioff, 4);
									if (noff == 0xFFFFFFFFu || noff >= h->tag_name_data_size) return NULL;
									uint32_t pos = h->tag_name_data_offset + noff;
									if (pos >= raw_vec.size()) return NULL;
									return (char const *)(raw_vec.data() + pos);
								};
								if (uses_shared && shared_raw && ti.orig_addr < map_vbase)
									bm_tname = lookup_tn(*shared_raw, i);
								if (!bm_tname || !bm_tname[0])
									bm_tname = lookup_tn(map_raw, i);
								if ((!bm_tname || !bm_tname[0]) && uses_shared && shared_raw)
									bm_tname = lookup_tn(*shared_raw, i);
								if (mcc_content_is_new_hud_bitmap_tag(bm_tname) && sbm->width >= 16 && sbm->height >= 8)
								{
									hud_draw_scale = 0.5f;
								}
								if (bm_tname && _strnicmp(bm_tname, "ui\\", 3) == 0 && sbm->width >= 8 && sbm->height >= 4)
								{
									/* port: verified 2x HD MCC UI bitmaps vs Xbox TU1.5 (exclude confirmed 1x tags) */
									bool is_1x =
										_strnicmp(bm_tname, "ui\\global_bitmaps\\rank_icons", 28) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\global_bitmaps", 32) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\null", 22) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\y_menu_list\\", 26) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\playlist_entries\\", 31) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\variants\\lock", 27) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\matchmaking\\", 26) == 0 ||
										_strnicmp(bm_tname, "ui\\player_skins\\ymenu_yourself", 30) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\misc\\loading_screen\\sweep", 36) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\game_shell\\xbox_live\\message_send\\friend_grid", 56) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\game_shell\\xbox_live\\voice_mail_record\\", 50) == 0 ||
										_strnicmp(bm_tname, "ui\\hud\\bitmaps\\new_hud\\player_training\\", 39) == 0 ||
										_strnicmp(bm_tname, "ui\\hud\\bitmaps\\hud_sensor_blip_custom", 37) == 0;
									bool is_2x =
										_strnicmp(bm_tname, "ui\\global_bitmaps\\emblems\\", 26) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\dialog", 24) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\fs_dialog", 27) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\live_icons", 28) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\ul_03", 23) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\ul_07", 23) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\br_05", 23) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\br_06", 23) == 0 ||
										_strnicmp(bm_tname, "ui\\global_bitmaps\\br_07", 23) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\default\\", 22) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\profile_picker\\", 29) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\setting_lists\\", 28) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\playlist_listing\\", 31) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\color_picker\\", 27) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\pcr_lists\\", 24) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\game_setup_list\\", 30) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\squad_lobby_player_list\\", 38) == 0 ||
										_strnicmp(bm_tname, "ui\\list_skins\\game_browser\\end_caps", 35) == 0 ||
										_strnicmp(bm_tname, "ui\\player_skins\\item_background", 31) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\game_shell\\pregame_lobby\\", 37) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\game_shell\\virtual_keyboard\\", 40) == 0 ||
										_strnicmp(bm_tname, "ui\\screens\\game_shell\\settings_screen\\player_profile\\", 54) == 0;
									if (!is_1x && is_2x)
									{
										ui_draw_scale = 0.5f;
									}
								}
							}

							/* Find first valid textures.dat offset/size pair across LODs 0/1/2 (offset 0 is valid!). */
							uint32_t tx_off = 0, tx_sz = 0;
							if (mcc_select_bitmap_texture_lod(sbm->tex_offset, sbm->tex_comp_size, &tx_off, &tx_sz))
							{
								uint32_t dbm_va = k_xbox_physical_tag_base + dst_arr_off + j * sizeof(bitmap_data);
								s_mcc_bitmap_resource res;
								res.tex_offset = tx_off;
								res.tex_comp_size = tx_sz;
								res.width = sbm->width;
								res.height = sbm->height;
								res.format = sbm->format;
								res.mipmap_count = sbm->mipmap_count;
								res.hud_draw_scale = hud_draw_scale;
								res.ui_draw_scale = ui_draw_scale;
								g_mcc.bitmap_resources[dbm_va] = res;
							}
						}
					}
				}
				rebased_tag_va = k_xbox_physical_tag_base + grp_off;
				converted_bitms++;
			}
		}
		else if (ti.group_tag == 'lsnd' && ti.size >= k_mcc_lsnd_header_size)
		{
			/* MCC lsnd prepends an 8-byte tag_reference at +0x00; copy [0x08..0x33] -> [0x00..0x2B] */
			uint32_t ls_off = arena_alloc(0x2C);
			if (ls_off != 0)
			{
				memcpy(unified.data() + ls_off, unified.data() + ti.unified_off + 8, 0x2C);
				rebased_tag_va = k_xbox_physical_tag_base + ls_off;
				converted_lsnds++;
			}
		}
		else if (ti.group_tag == 'jmad' && ti.size >= 0xAC)
		{
			/* MCC c_model_animation_graph header is 0xAC bytes (Xbox is 0xBC: trailing cache_blocks/starting_points zeroed).
			 * MCC c_model_animation is 0x60 bytes (Xbox is 0x6C: 12-byte parent_graph_index/block_index/block_offset removed).
			 */
			uint32_t jmad_hdr_off = arena_alloc(0xBC);
			if (jmad_hdr_off != 0)
			{
				uint8_t *dst_hdr = unified.data() + jmad_hdr_off;
				memset(dst_hdr, 0, 0xBC);
				memcpy(dst_hdr, unified.data() + ti.unified_off, 0xAC);

				/* Explicitly rebase known jmad header tag_block pointers that may fall in 0x0100xxxx
				 * (skipped by is_valid_mcc_tag_ptr's 1-char string_id heuristic on 48-52MB campaign maps). */
				static uint32_t const k_jmad_hdr_blks[] = { 0x0Cu, 0x14u, 0x1Cu, 0x24u, 0x34u, 0x3Cu, 0x44u };
				for (uint32_t hb = 0; hb < sizeof(k_jmad_hdr_blks) / sizeof(k_jmad_hdr_blks[0]); hb++)
				{
					uint32_t h_off = k_jmad_hdr_blks[hb];
					uint32_t h_cnt = 0, h_ptr = 0;
					memcpy(&h_cnt, dst_hdr + h_off, 4);
					memcpy(&h_ptr, dst_hdr + h_off + 4u, 4);
					if (h_cnt > 0 && h_ptr != 0 && h_ptr < k_xbox_physical_tag_base && (h_ptr & 3u) == 0)
					{
						uint32_t uoff = (uses_shared && h_ptr >= map_vbase) ? (shared_end_aligned + (h_ptr - map_vbase)) : h_ptr;
						if (uoff >= min_valid_low && uoff < data_base_size)
						{
							uint32_t rebased = rebase_mcc_ptr(h_ptr, shared_end_aligned, map_vbase);
							memcpy(dst_hdr + h_off + 4u, &rebased, 4);
						}
					}
				}

				auto jmit = raw_jmad_anims.find(i);
				if (jmit != raw_jmad_anims.end() && jmit->second.anim_count > 0)
				{
					uint32_t anim_count = jmit->second.anim_count;
					uint32_t dst_arr_off = arena_alloc(anim_count * 0x6Cu);
					if (dst_arr_off != 0)
					{
						auto rebase_pair = [&](uint8_t *dst_entry, uint32_t off)
						{
							uint32_t cnt_or_sz = 0, raw_ptr = 0;
							memcpy(&cnt_or_sz, dst_entry + off, 4);
							memcpy(&raw_ptr, dst_entry + off + 4, 4);
							if (cnt_or_sz > 0 && is_valid_mcc_tag_ptr(raw_ptr, shared_data_end, map_vstart, map_vend, min_valid_low, NULL, 0, false))
							{
								uint32_t rebased = rebase_mcc_ptr(raw_ptr, shared_end_aligned, map_vbase);
								memcpy(dst_entry + off + 4, &rebased, 4);
							}
							else if (cnt_or_sz == 0)
							{
								uint32_t zero = 0;
								memcpy(dst_entry + off + 4, &zero, 4);
							}
						};

						for (uint32_t j = 0; j < anim_count; j++)
						{
							uint8_t const *src = jmit->second.raw_entries.data() + j * 0x60u;
							uint8_t *dst = unified.data() + dst_arr_off + j * 0x6Cu;
							memset(dst, 0, 0x6C);
							memcpy(dst, src, 0x20);
							int32_t neg1_32 = -1;
							int16_t neg1_16 = -1;
							memcpy(dst + 0x20, &neg1_32, 4);       /* parent_graph_index */
							memcpy(dst + 0x24, &neg1_32, 4);       /* parent_graph_block_index */
							/* dst + 0x28 parent_graph_block_offset = 0 */
							memcpy(dst + 0x2C, &neg1_16, 2);       /* parent_graph_starting_index */
							memcpy(dst + 0x2E, src + 0x20, 2);     /* private_loop_frame_index */
							memcpy(dst + 0x30, src + 0x22, 2);     /* runtime_parent_animation_index */
							memcpy(dst + 0x32, src + 0x24, 2);     /* next_animation_index */
							memcpy(dst + 0x34, src + 0x28, 0x38);  /* animation_tag_data .. object_space_nodes (c_animation_data_sizes untouched!) */

							/* Explicitly rebase ONLY the 5 real pointer fields in c_model_animation */
							rebase_pair(dst, 0x34); /* animation_tag_data */
							rebase_pair(dst, 0x4C); /* frame_events */
							rebase_pair(dst, 0x54); /* sound_events */
							rebase_pair(dst, 0x5C); /* effect_events */
							rebase_pair(dst, 0x64); /* object_space_nodes */

							/* Restore un-rebased raw animation payload bytes if snapshotted */
							uint64_t akey = ((uint64_t)i << 32) | (uint64_t)j;
							auto pit = raw_anim_payloads.find(akey);
							if (pit != raw_anim_payloads.end())
							{
								uint32_t dsz = (uint32_t)pit->second.size();
								uint32_t dptr_va = 0;
								memcpy(&dptr_va, dst + 0x38, 4);
								if (dptr_va >= k_xbox_physical_tag_base)
								{
									uint32_t doff = dptr_va - k_xbox_physical_tag_base;
									if (doff + dsz <= data_base_size)
									{
										memcpy(unified.data() + doff, pit->second.data(), dsz);
									}
								}
							}
						}
						uint32_t new_anim_va = k_xbox_physical_tag_base + dst_arr_off;
						memcpy(dst_hdr + 0x2C, &anim_count, 4);
						memcpy(dst_hdr + 0x30, &new_anim_va, 4);
					}
				}
				rebased_tag_va = k_xbox_physical_tag_base + jmad_hdr_off;
				converted_jmads++;
			}
		}
		else if (ti.group_tag == 'ugh!' && ti.size >= 0x78u)
		{
			/* Build unified Xbox ugh! (0x58B, 11 tag_blocks). When a map uses shared.map and also
			 * has a local ugh!, concatenate local blocks onto primary_ugh_idx so g_sound_gestalt
			 * serves both shared and map-local sounds without colliding or dropping codecs.
			 */
			uint32_t ugh_off = arena_alloc(0x58u);
			if (ugh_off != 0)
			{
				uint8_t *dst_hdr = unified.data() + ugh_off;
				memset(dst_hdr, 0, 0x58u);

				if (i == primary_ugh_idx)
				{
					uint32_t loc_pb_cnt = 0, loc_pb_off = 0;
					uint32_t loc_sc_cnt = 0, loc_sc_off = 0;
					uint32_t loc_imp_cnt = 0, loc_imp_off = 0;
					uint32_t loc_prp_cnt = 0, loc_prp_off = 0;
					uint32_t loc_flag_bytes = 0, loc_flag_off = 0;
					uint32_t loc_promo_cnt = 0, loc_promo_off = 0;
					bool has_local = (local_ugh_idx != UINT32_MAX);
					if (has_local)
					{
						uint32_t lu_off = orig_tags[local_ugh_idx].unified_off;
						read_ugh_blk(lu_off, 1u, 56u, 16384u, &loc_pb_cnt, &loc_pb_off);
						read_ugh_blk(lu_off, 2u, 20u, 16384u, &loc_sc_cnt, &loc_sc_off);
						read_ugh_blk(lu_off, 3u, 4u, 65536u, &loc_imp_cnt, &loc_imp_off);
						read_ugh_blk(lu_off, 4u, 10u, 16384u, &loc_prp_cnt, &loc_prp_off);
						read_ugh_blk(lu_off, 11u, 1u, 131072u, &loc_flag_bytes, &loc_flag_off);
						read_ugh_blk(lu_off, 13u, 28u, 4096u, &loc_promo_cnt, &loc_promo_off);
					}

					auto write_hdr_blk = [&](uint32_t dst_rel, uint32_t cnt, uint32_t off)
					{
						if (cnt > 0 && off != 0)
						{
							uint32_t va = k_xbox_physical_tag_base + off;
							memcpy(dst_hdr + dst_rel, &cnt, 4);
							memcpy(dst_hdr + dst_rel + 4u, &va, 4);
						}
					};

					auto concat_raw_blk = [&](uint32_t dst_rel, uint32_t elem_sz, uint32_t c0, uint32_t o0, uint32_t c1, uint32_t o1) -> uint32_t
					{
						uint32_t tot = c0 + c1;
						if (tot == 0) return 0;
						uint32_t aoff = arena_alloc(tot * elem_sz);
						if (aoff == 0) return 0;
						if (c0 > 0) memcpy(unified.data() + aoff, unified.data() + o0, c0 * elem_sz);
						if (c1 > 0) memcpy(unified.data() + aoff + c0 * elem_sz, unified.data() + o1, c1 * elem_sz);
						write_hdr_blk(dst_rel, tot, aoff);
						return aoff;
					};

					/* 1. playback_parameters (56B) */
					concat_raw_blk(0x00u, 56u, sh_pb_cnt, sh_pb_off, loc_pb_cnt, loc_pb_off);
					/* 2. scale_parameters (20B) */
					concat_raw_blk(0x08u, 20u, sh_sc_cnt, sh_sc_off, loc_sc_cnt, loc_sc_off);
					/* 3. import_names (4B) */
					concat_raw_blk(0x10u, 4u, sh_imp_cnt, sh_imp_off, loc_imp_cnt, loc_imp_off);
					/* 4. pitch_range_parameters (10B — natural_pitch + bend + runtime_bend) */
					concat_raw_blk(0x18u, 10u, sh_prp_cnt, sh_prp_off, loc_prp_cnt, loc_prp_off);
					/* 5. pitch_ranges (12B) with index adjustments for local entries */
					{
						uint32_t pr_aoff = concat_raw_blk(0x20u, 12u, sh_pr_cnt, sh_pr_off, loc_pr_cnt, loc_pr_off);
						if (pr_aoff != 0 && loc_pr_cnt > 0)
						{
							for (uint32_t k = 0; k < loc_pr_cnt; k++)
							{
								uint8_t *ep = unified.data() + pr_aoff + (sh_pr_cnt + k) * 12u;
								int16_t imp_i = 0, prp_i = 0, fperm_i = 0;
								uint16_t fflag_i = 0;
								memcpy(&imp_i, ep + 0u, 2);
								memcpy(&prp_i, ep + 2u, 2);
								memcpy(&fflag_i, ep + 6u, 2);
								memcpy(&fperm_i, ep + 8u, 2);
								if (imp_i >= 0) imp_i = (int16_t)(imp_i + (int16_t)sh_imp_cnt);
								if (prp_i >= 0) prp_i = (int16_t)(prp_i + (int16_t)sh_prp_cnt);
								if (fflag_i != 0xFFFFu) fflag_i = (uint16_t)(fflag_i + (uint16_t)(sh_flag_bytes * 8u));
								if (fperm_i >= 0) fperm_i = (int16_t)(fperm_i + (int16_t)sh_perm_cnt);
								memcpy(ep + 0u, &imp_i, 2);
								memcpy(ep + 2u, &prp_i, 2);
								memcpy(ep + 6u, &fflag_i, 2);
								memcpy(ep + 8u, &fperm_i, 2);
							}
						}
					}
					/* 6. custom_playbacks left zeroed (0x30) */
					/* 7. encoded_pitch_range_permutation_flags (1B) */
					concat_raw_blk(0x38u, 1u, sh_flag_bytes, sh_flag_off, loc_flag_bytes, loc_flag_off);

					/* 8. chunks (blk[12] lang[0], 16B MCC -> 12B Xbox); codec & .dat routing stamped authoritatively after snd! pass */
					uint32_t tot_chks = sh_chk_cnt + loc_chk_cnt;
					if (tot_chks > 0)
					{
						uint32_t dst_chk_off = arena_alloc(tot_chks * 12u);
						if (dst_chk_off != 0)
						{
							auto convert_chunk_range = [&](uint32_t src_off, uint32_t cnt, uint32_t dst_base_idx)
							{
								uint32_t chunk_base = (uint32_t)g_mcc.sound_chunks.size();
								g_mcc.sound_chunks.resize(chunk_base + cnt);
								memset(g_mcc.sound_chunks.data() + chunk_base, 0, cnt * sizeof(s_mcc_sound_chunk_desc));
								for (uint32_t k = 0; k < cnt; k++)
								{
									uint32_t dat_offset = 0, size_and_flags = 0, uncomp_sz = 0;
									memcpy(&dat_offset, unified.data() + src_off + k * 16u + 0u, 4);
									memcpy(&size_and_flags, unified.data() + src_off + k * 16u + 4u, 4);
									memcpy(&uncomp_sz, unified.data() + src_off + k * 16u + 8u, 4);
									uint32_t dat_size = size_and_flags & 0x0FFFFFFFu;

									g_mcc.sound_chunks[chunk_base + k].dat_offset = dat_offset;
									g_mcc.sound_chunks[chunk_base + k].dat_size = dat_size;
									g_mcc.sound_chunks[chunk_base + k].uncompressed_size = uncomp_sz;
									g_mcc.sound_chunks[chunk_base + k].sample_rate_hz = 44100u;
									g_mcc.sound_chunks[chunk_base + k].mcc_compression = 0u;
									g_mcc.sound_chunks[chunk_base + k].mcc_encoding = 0u;
									g_mcc.sound_chunks[chunk_base + k].dat_file_id = (uint8_t)k_mcc_sound_dat_neutral;

									/* Xbox c_long_designator<2, 0>: bits 0..29 = sample_size, bits 30..31 = flags */
									uint32_t xbox_sz = (dat_size > 0 && dat_size <= 0x00280000u) ? dat_size : 0u;
									int32_t xbox_foff = xbox_sz ? (int32_t)(0x38000000u + (chunk_base + k) * 512u) : 0;
									int32_t xbox_sz_flags = xbox_sz ? (int32_t)((1u << 30) | (xbox_sz & 0x3FFFFFFFu)) : 0;
									int32_t neg1 = -1;
									uint32_t doff = dst_chk_off + (dst_base_idx + k) * 12u;
									memcpy(unified.data() + doff + 0u, &xbox_foff, 4);
									memcpy(unified.data() + doff + 4u, &xbox_sz_flags, 4);
									memcpy(unified.data() + doff + 8u, &neg1, 4);
								}
							};
							if (sh_chk_cnt > 0)
							{
								convert_chunk_range(sh_chk_off, sh_chk_cnt, 0u);
								actual_sh_chks = sh_chk_cnt;
							}
							if (loc_chk_cnt > 0)
							{
								convert_chunk_range(loc_chk_off, loc_chk_cnt, actual_sh_chks);
								actual_loc_chks = loc_chk_cnt;
							}
							write_hdr_blk(0x40u, actual_sh_chks + actual_loc_chks, dst_chk_off);
							converted_sound_chunks += actual_sh_chks + actual_loc_chks;
						}
					}

					/* 9. permutations (blk[6], 16B MCC -> 16B Xbox) */
					uint32_t tot_perms = sh_perm_cnt + loc_perm_cnt;
					if (tot_perms > 0)
					{
						uint32_t dst_perm_off = arena_alloc(tot_perms * 16u);
						if (dst_perm_off != 0)
						{
							memset(unified.data() + dst_perm_off, 0, tot_perms * 16u);
							auto convert_perm_range = [&](uint32_t src_off, uint32_t cnt, uint32_t dst_base_idx, int16_t imp_bias, uint32_t chunk_bias, uint32_t avail_chks)
							{
								for (uint32_t p = 0; p < cnt; p++)
								{
									uint8_t const *sp = unified.data() + src_off + p * 16u;
									uint8_t *dp = unified.data() + dst_perm_off + (dst_base_idx + p) * 16u;
									memcpy(dp, sp, 8u);
									if (imp_bias != 0)
									{
										int16_t imp_i = 0;
										memcpy(&imp_i, dp, 2);
										if (imp_i >= 0) imp_i = (int16_t)(imp_i + imp_bias);
										memcpy(dp, &imp_i, 2);
									}

									uint32_t pl_cnt = 0, pl_ptr = 0;
									memcpy(&pl_cnt, sp + 8u, 4);
									memcpy(&pl_ptr, sp + 12u, 4);
									if (pl_cnt > 0 && pl_cnt <= 16u && pl_ptr != 0 && avail_chks > 0)
									{
										uint32_t pl_off = resolve_ugh_off(pl_ptr);
										if (pl_off + 8u <= data_base_size)
										{
											uint32_t ssz = 0;
											int16_t fc = 0, cc = 0;
											memcpy(&ssz, unified.data() + pl_off + 0u, 4);
											memcpy(&fc, unified.data() + pl_off + 4u, 2);
											memcpy(&cc, unified.data() + pl_off + 6u, 2);
											if (fc >= 0 && cc > 0 && (uint32_t)fc + (uint32_t)cc <= avail_chks)
											{
												int16_t adj_fc = (int16_t)(fc + (int16_t)chunk_bias);
												memcpy(dp + 8u, &ssz, 4);
												memcpy(dp + 12u, &adj_fc, 2);
												memcpy(dp + 14u, &cc, 2);
											}
										}
									}
								}
							};
							if (sh_perm_cnt > 0)
								convert_perm_range(sh_perm_off, sh_perm_cnt, 0u, 0, 0u, actual_sh_chks);
							if (loc_perm_cnt > 0)
								convert_perm_range(loc_perm_off, loc_perm_cnt, sh_perm_cnt, (int16_t)sh_imp_cnt, actual_sh_chks, actual_loc_chks);
							write_hdr_blk(0x28u, tot_perms, dst_perm_off);
						}
					}

					/* 10. promotions (blk[13], 28B) — rebase rules and copy runtime_timers into writable ugh! arena span */
					uint32_t promo_aoff = concat_raw_blk(0x48u, 28u, sh_promo_cnt, sh_promo_off, loc_promo_cnt, loc_promo_off);
					if (promo_aoff != 0)
					{
						uint32_t tot_promos = sh_promo_cnt + loc_promo_cnt;
						for (uint32_t p = 0; p < tot_promos; p++)
						{
							uint8_t *pe = unified.data() + promo_aoff + p * 28u;
							uint32_t rules_cnt = 0, rules_ptr = 0;
							memcpy(&rules_cnt, pe + 0u, 4);
							memcpy(&rules_ptr, pe + 4u, 4);
							uint32_t orig_timers_cnt = 0;
							memcpy(&orig_timers_cnt, pe + 8u, 4);

							uint32_t zero = 0u;
							int32_t neg1 = -1;
							if (rules_cnt > 0u && rules_cnt <= 64u &&
								is_valid_mcc_tag_ptr(rules_ptr, shared_data_end, map_vstart, map_vend, min_valid_low, NULL, 0, false))
							{
								uint32_t rules_va = rebase_mcc_ptr(rules_ptr, shared_end_aligned, map_vbase);
								memcpy(pe + 4u, &rules_va, 4);

								uint32_t tcnt = std::min<uint32_t>(std::max<uint32_t>(rules_cnt, orig_timers_cnt), 64u);
								uint32_t timers_off = arena_alloc(tcnt * 4u);
								if (timers_off != 0u)
								{
									memset(unified.data() + timers_off, 0, tcnt * 4u);
									uint32_t timers_va = k_xbox_physical_tag_base + timers_off;
									memcpy(pe + 8u, &tcnt, 4);
									memcpy(pe + 12u, &timers_va, 4);
								}
								else
								{
									memcpy(pe + 0u, &zero, 4);
									memcpy(pe + 4u, &zero, 4);
									memcpy(pe + 8u, &zero, 4);
									memcpy(pe + 12u, &zero, 4);
								}
							}
							else
							{
								memcpy(pe + 0u, &zero, 4);
								memcpy(pe + 4u, &zero, 4);
								memcpy(pe + 8u, &zero, 4);
								memcpy(pe + 12u, &zero, 4);
							}
							memcpy(pe + 16u, &neg1, 4); /* runtime_active_promotion_index */
							memcpy(pe + 20u, &zero, 4); /* runtime_last_promotion_time */
							memcpy(pe + 24u, &zero, 4); /* runtime_suppression_timeout */
						}
					}
					/* 11. extra_infos left zeroed (0x50) */
				}
				rebased_tag_va = k_xbox_physical_tag_base + ugh_off;
				rebased_tag_size = (arena_cursor > ugh_off) ? (arena_cursor - ugh_off) : 0x58u;
				converted_ughs++;
			}
		}
		else if (ti.group_tag == 'snd!' && ti.size >= 0x14u)
		{
			/* MCC snd! is 0x1C bytes vs Xbox 0x14 bytes; +0x03 is MCC platform_codec_index. */
			uint32_t snd_off = arena_alloc(0x14u);
			if (snd_off != 0)
			{
				uint8_t const *src = unified.data() + ti.unified_off;
				uint8_t *dst = unified.data() + snd_off;
				memcpy(dst, src, 0x14u);
				/* port: remap MCC v13 snd! flags (e.g. 0x7402 -> 0x1C02) to Xbox TU1.5 bit positions */
				uint16_t mcc_flags = 0;
				memcpy(&mcc_flags, src, 2);
				uint16_t xbox_flags = mcc_content_sound_flags_to_xbox(mcc_flags);
				memcpy(dst, &xbox_flags, 2);
				bool is_local_snd = (uses_shared && ti.orig_addr >= map_vbase && local_ugh_idx != UINT32_MAX && primary_ugh_idx != UINT32_MAX);
				auto const &codec_tbl = is_local_snd ? local_ugh_codecs : primary_ugh_codecs;
				uint8_t codec_idx = src[3];
				if (codec_idx < codec_tbl.size())
				{
					s_mcc_platform_codec const &c = codec_tbl[codec_idx];
					dst[3] = (c.sample_rate == 0u) ? 0u : ((c.sample_rate == 2u) ? 2u : 1u);
					dst[4] = (c.encoding == 1u) ? 1u : ((c.encoding == 2u) ? 2u : 0u);
					dst[5] = (c.compression == 4u) ? 4u : 1u; /* 4=wma, 1=xbox_adpcm so sound_manager accepts MCC ADPCM/PCM/Opus */
				}
				else
				{
					if ((uint8_t)dst[3] > 2u) dst[3] = 0u;
					dst[4] = 0u;
					dst[5] = 1u;
				}
				if (is_local_snd)
				{
					int16_t pb_i = 0, pr_i = 0;
					memcpy(&pb_i, dst + 0x06u, 2);
					memcpy(&pr_i, dst + 0x08u, 2);
					if (pb_i >= 0) pb_i = (int16_t)(pb_i + (int16_t)sh_pb_cnt);
					if (pr_i >= 0) pr_i = (int16_t)(pr_i + (int16_t)sh_pr_cnt);
					memcpy(dst + 0x06u, &pb_i, 2);
					memcpy(dst + 0x08u, &pr_i, 2);

					int8_t sc_i = (int8_t)dst[0x0Bu];
					if (sc_i >= 0)
						dst[0x0Bu] = ((int)sc_i + (int)sh_sc_cnt < 127) ? (uint8_t)(sc_i + (int8_t)sh_sc_cnt) : (uint8_t)-1;
					int8_t pm_i = (int8_t)dst[0x0Cu];
					if (pm_i >= 0)
						dst[0x0Cu] = ((int)pm_i + (int)sh_promo_cnt < 127) ? (uint8_t)(pm_i + (int8_t)sh_promo_cnt) : (uint8_t)-1;
				}
				dst[0x0Du] = (uint8_t)-1; /* custom_playback_index = NONE */
				int16_t neg1 = -1;
				memcpy(dst + 0x0Eu, &neg1, 2); /* extra_info_index = NONE */
				rebased_tag_va = k_xbox_physical_tag_base + snd_off;
				converted_snds++;
			}
		}
		else if (ti.group_tag == 'sncl' && ti.size >= 8u)
		{
			/* MCC Classic sncl element stride is 120B (0x78) vs remastered 130B (0x82) vs Xbox 92B (0x5C); first 92B identical. */
			uint32_t sc_cnt = 0, sc_va = 0;
			memcpy(&sc_cnt, unified.data() + ti.unified_off, 4);
			memcpy(&sc_va, unified.data() + ti.unified_off + 4u, 4);
			if (sc_cnt > 0 && sc_cnt <= 256u && sc_va >= k_xbox_physical_tag_base)
			{
				uint32_t sc_src_off = sc_va - k_xbox_physical_tag_base;
				uint32_t sc_stride = (ti.size >= 8u + sc_cnt * 130u && sc_src_off + sc_cnt * 130u <= data_base_size) ? 130u : 120u;
				if (sc_src_off + sc_cnt * sc_stride <= data_base_size)
				{
					uint32_t sncl_off = arena_alloc(8u + sc_cnt * 92u);
					if (sncl_off != 0)
					{
						uint32_t arr_va = k_xbox_physical_tag_base + sncl_off + 8u;
						memcpy(unified.data() + sncl_off, &sc_cnt, 4);
						memcpy(unified.data() + sncl_off + 4u, &arr_va, 4);
						for (uint32_t c = 0; c < sc_cnt; c++)
						{
							memcpy(unified.data() + sncl_off + 8u + c * 92u,
								unified.data() + sc_src_off + c * sc_stride, 92u);
						}
						rebased_tag_va = k_xbox_physical_tag_base + sncl_off;
						converted_sncls++;
					}
				}
			}
		}
		else if (ti.group_tag == 'vehi' && ti.size >= sizeof(vehicle_definition) && ti.unified_off + 0x300u <= data_base_size)
		{
			uint32_t ps_cnt = 0, ps_va = 0;
			memcpy(&ps_cnt, unified.data() + ti.unified_off + 0x2F8u, 4);
			memcpy(&ps_va, unified.data() + ti.unified_off + 0x2FCu, 4);
			uint32_t ps_src_off = 0;
			bool ps_valid = false;
			if (ps_cnt > 0 && ps_cnt <= 16u && ps_va != 0 && (ps_va & 3u) == 0)
			{
				if (ps_va >= k_xbox_physical_tag_base)
				{
					ps_src_off = ps_va - k_xbox_physical_tag_base;
					ps_valid = true;
				}
				else
				{
					ps_src_off = (uses_shared && ps_va >= map_vbase) ? (shared_end_aligned + (ps_va - map_vbase)) : ps_va;
					ps_valid = (ps_src_off >= min_valid_low);
				}
			}
			if (ps_valid)
			{
				if (ps_src_off + ps_cnt * 0x310u <= data_base_size)
				{
					uint32_t dst_off = arena_alloc(ps_cnt * (uint32_t)sizeof(s_xbox_vehicle_phantom_shape_definition));
					if (dst_off != 0)
					{
						for (uint32_t e = 0; e < ps_cnt; e++)
						{
							uint8_t const *src = unified.data() + ps_src_off + e * 0x310u;
							s_xbox_vehicle_phantom_shape_definition *dst =
								(s_xbox_vehicle_phantom_shape_definition *)(unified.data() + dst_off + e * sizeof(s_xbox_vehicle_phantom_shape_definition));
							memset(dst, 0, sizeof(*dst));
							int32_t ms_cnt = 0;
							memcpy(&ms_cnt, src + 0x68u, 4);
							if (ms_cnt < 0) ms_cnt = 0;
							if (ms_cnt > 4) ms_cnt = 4;
							dst->multisphere_count = ms_cnt;
							memcpy(&dst->flags, src + 0x6Cu, 4);
							memcpy(&dst->aabb_phantom_rectange, src + 0x78u, sizeof(real_rectangle3d));
							dst->list_shape.m_childInfo.m_data = dst->list_shape.m_childInfo.getInternalStorage();
							dst->list_shape.m_childInfo.m_size = ms_cnt;
							dst->list_shape.m_childInfo.m_capacityAndDeallocateFlag = 4 | (int)0x80000000u;
							for (int m = 0; m < 4; m++)
							{
								uint8_t const *sms = src + 0x90u + m * 0xA0u;
								int32_t ns = 0;
								memcpy(&ns, sms + 0x18u, 4);
								if (ns < 0) ns = 0;
								if (ns > 8) ns = 8;
								dst->multisphere_shapes[m].m_numSpheres = ns;
								memcpy(dst->multisphere_shapes[m].m_spheres, sms + 0x20u, 8 * sizeof(hkVector4));
							}
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(unified.data() + ti.unified_off + 0x2FCu, &new_va, 4);
						converted_vehis++;
					}
				}
			}
		}
		else if ((ti.group_tag == 'bipd' && ti.size >= sizeof(biped_definition)) ||
				 (ti.group_tag == 'crea' && ti.size >= sizeof(creature_definition)))
		{
			uint32_t ds_off = (ti.group_tag == 'bipd') ? 0x284u : 0xF4u;
			if (ti.unified_off + ds_off + 24u <= data_base_size)
			{
				bool did_conv = false;
				auto conv_sphere_blk = [&](uint32_t blk_rel)
				{
					uint32_t cnt = 0, va = 0;
					memcpy(&cnt, unified.data() + ti.unified_off + ds_off + blk_rel, 4);
					memcpy(&va, unified.data() + ti.unified_off + ds_off + blk_rel + 4u, 4);
					uint32_t src_off = 0;
					bool va_ok = false;
					if (cnt > 0 && cnt <= 64u && va != 0 && (va & 3u) == 0)
					{
						if (va >= k_xbox_physical_tag_base) { src_off = va - k_xbox_physical_tag_base; va_ok = true; }
						else { src_off = (uses_shared && va >= map_vbase) ? (shared_end_aligned + (va - map_vbase)) : va; va_ok = (src_off >= min_valid_low); }
					}
					if (va_ok)
					{
						if (src_off + cnt * 0xA0u <= data_base_size)
						{
							uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_sphere));
							if (dst_off != 0)
							{
								for (uint32_t s = 0; s < cnt; s++)
								{
									convert_mcc_sphere_to_xbox(
										unified.data() + src_off + s * 0xA0u,
										(s_physics_model_sphere *)(unified.data() + dst_off + s * sizeof(s_physics_model_sphere)));
								}
								uint32_t new_va = k_xbox_physical_tag_base + dst_off;
								memcpy(unified.data() + ti.unified_off + ds_off + blk_rel + 4u, &new_va, 4);
								did_conv = true;
							}
						}
					}
				};
				auto conv_pill_blk = [&](uint32_t blk_rel)
				{
					uint32_t cnt = 0, va = 0;
					memcpy(&cnt, unified.data() + ti.unified_off + ds_off + blk_rel, 4);
					memcpy(&va, unified.data() + ti.unified_off + ds_off + blk_rel + 4u, 4);
					uint32_t src_off = 0;
					bool va_ok = false;
					if (cnt > 0 && cnt <= 64u && va != 0 && (va & 3u) == 0)
					{
						if (va >= k_xbox_physical_tag_base) { src_off = va - k_xbox_physical_tag_base; va_ok = true; }
						else { src_off = (uses_shared && va >= map_vbase) ? (shared_end_aligned + (va - map_vbase)) : va; va_ok = (src_off >= min_valid_low); }
					}
					if (va_ok)
					{
						if (src_off + cnt * 0x60u <= data_base_size)
						{
							uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_pill));
							if (dst_off != 0)
							{
								for (uint32_t s = 0; s < cnt; s++)
								{
									convert_mcc_pill_to_xbox(
										unified.data() + src_off + s * 0x60u,
										(s_physics_model_pill *)(unified.data() + dst_off + s * sizeof(s_physics_model_pill)));
								}
								uint32_t new_va = k_xbox_physical_tag_base + dst_off;
								memcpy(unified.data() + ti.unified_off + ds_off + blk_rel + 4u, &new_va, 4);
								did_conv = true;
							}
						}
					}
				};

				conv_sphere_blk(0u);  /* dead_spheres */
				conv_pill_blk(8u);    /* pills */
				conv_sphere_blk(16u); /* spheres */
				if (did_conv) converted_chars++;
			}
		}
		else if (ti.group_tag == 'wgit' && ti.size >= 0x40u && ti.unified_off + 0x40u <= data_base_size)
		{
			/* port: normalize MCC 2x-authored wgit dialog coordinates (mp_menu, dialog_pause, change_teams, etc.)
			 * back to Xbox 640x480 logical space so Escape menus match Xbox Halo 2 layout cleanly. */
			uint32_t pcnt = 0, pva = 0;
			memcpy(&pcnt, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes), 4);
			memcpy(&pva, unified.data() + ti.unified_off + (uint32_t)offsetof(s_user_interface_screen_widget_definition, panes) + 4u, 4);
			if (pcnt > 0 && pcnt <= 64u && pva >= k_xbox_physical_tag_base)
			{
				uint32_t p_base = pva - k_xbox_physical_tag_base;
				uint32_t p_stride = (uint32_t)sizeof(s_window_pane_reference);
				if (p_base + pcnt * p_stride <= data_base_size)
				{
					uint32_t b0c = 0, b0va = 0;
					memcpy(&b0c, unified.data() + p_base + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks), 4);
					memcpy(&b0va, unified.data() + p_base + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks) + 4u, 4);
					bool is_2x_dialog = false;
					if (b0c > 0 && b0va >= k_xbox_physical_tag_base)
					{
						uint32_t b0_off = b0va - k_xbox_physical_tag_base;
						if (b0_off + (uint32_t)sizeof(s_bitmap_block_reference) <= data_base_size)
						{
							int16_t bx = 0, by = 0;
							memcpy(&bx, unified.data() + b0_off + (uint32_t)offsetof(s_bitmap_block_reference, top_left), 2);
							memcpy(&by, unified.data() + b0_off + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, 2);
							/* Exact MCC 2x dialog frame signatures verified against Xbox shared.map */
							if ((bx <= -260 && bx >= -620) && (by >= 160 && by <= 260))
							{
								is_2x_dialog = true;
							}
						}
					}
					if (is_2x_dialog)
					{
						for (uint32_t pi = 0; pi < pcnt; pi++)
						{
							uint32_t p_off = p_base + pi * p_stride;
							uint32_t bc = 0, bva = 0;
							memcpy(&bc, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks), 4);
							memcpy(&bva, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, bitmap_blocks) + 4u, 4);
							if (bc > 0 && bc <= 64u && bva >= k_xbox_physical_tag_base)
							{
								uint32_t b_base = bva - k_xbox_physical_tag_base;
								uint32_t b_stride = (uint32_t)sizeof(s_bitmap_block_reference);
								if (b_base + bc * b_stride <= data_base_size)
								{
									for (uint32_t bi = 0; bi < bc; bi++)
									{
										uint32_t bo = b_base + bi * b_stride;
										int16_t bx = 0, by = 0;
										memcpy(&bx, unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left), 2);
										memcpy(&by, unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, 2);
										/* Keep offscreen sentinels (e.g. rank_icons at x=9120) and 1x live_icons_sm (110,95) untouched */
										if (bx > -2000 && bx < 2000 && by > -2000 && by < 2000 && !(bx == 110 && by == 95))
										{
											bx = (int16_t)(bx / 2);
											by = (int16_t)(by / 2);
											memcpy(unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left), &bx, 2);
											memcpy(unified.data() + bo + (uint32_t)offsetof(s_bitmap_block_reference, top_left) + 2u, &by, 2);
										}
									}
								}
							}
							uint32_t lc = 0, lva = 0;
							memcpy(&lc, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, lists), 4);
							memcpy(&lva, unified.data() + p_off + (uint32_t)offsetof(s_window_pane_reference, lists) + 4u, 4);
							if (lc > 0 && lc <= 16u && lva >= k_xbox_physical_tag_base)
							{
								uint32_t l_base = lva - k_xbox_physical_tag_base;
								uint32_t l_stride = (uint32_t)sizeof(s_list_reference);
								if (l_base + lc * l_stride <= data_base_size)
								{
									for (uint32_t li = 0; li < lc; li++)
									{
										uint32_t lo = l_base + li * l_stride;
										int16_t lx = 0, ly = 0;
										memcpy(&lx, unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left), 2);
										memcpy(&ly, unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left) + 2u, 2);
										/* Only halve lists authored at 2x (leaves confirmation_dialog 1x list at (-106,-20) untouched) */
										if (lx < -150 || lx > 150 || ly > 35 || ly < -35)
										{
											lx = (int16_t)(lx / 2);
											ly = (int16_t)(ly / 2);
											memcpy(unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left), &lx, 2);
											memcpy(unified.data() + lo + (uint32_t)offsetof(s_list_reference, bottom_left) + 2u, &ly, 2);
										}
									}
								}
							}
						}
					}
				}
			}
		}
		else if (ti.group_tag == 'phmo' && ti.size >= 0x110u && ti.unified_off + 0x110u <= data_base_size)
		{
			/* port: convert MCC phmo rigid_bodies/spheres/pills/boxes/polyhedra into Xbox layouts so
			 * Warthog and all MCC vehicles/crates get real mass, COM, inertia tensor, and AABB bounds. */
			auto resolve_phmo_src = [&](uint32_t va, uint32_t cnt, uint32_t stride, uint32_t *out_off) -> bool
			{
				*out_off = 0;
				if (cnt == 0 || cnt > 4096u || va == 0 || (va & 3u) != 0) return false;
				uint32_t off = 0;
				if (va >= k_xbox_physical_tag_base) off = va - k_xbox_physical_tag_base;
				else
				{
					off = (uses_shared && va >= map_vbase) ? (shared_end_aligned + (va - map_vbase)) : va;
					if (off < min_valid_low) return false;
				}
				if ((uint64_t)off + (uint64_t)cnt * (uint64_t)stride > (uint64_t)data_base_size) return false;
				*out_off = off;
				return true;
			};

			bool did_phmo = false;
			uint8_t *ph_hdr = unified.data() + ti.unified_off;

			/* rigid_bodies (+0x38): MCC 0xA0 -> Xbox s_physics_model_rigid_body (0x90) */
			{
				uint32_t cnt = 0, va = 0, src_off = 0;
				memcpy(&cnt, ph_hdr + 0x38u, 4);
				memcpy(&va, ph_hdr + 0x3Cu, 4);
				if (resolve_phmo_src(va, cnt, 0xA0u, &src_off))
				{
					uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_rigid_body));
					if (dst_off != 0)
					{
						for (uint32_t k = 0; k < cnt; k++)
						{
							convert_mcc_rigid_body_to_xbox(
								unified.data() + src_off + k * 0xA0u,
								(s_physics_model_rigid_body *)(unified.data() + dst_off + k * sizeof(s_physics_model_rigid_body)));
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(ph_hdr + 0x3Cu, &new_va, 4);
						did_phmo = true;
					}
				}
			}
			/* spheres (+0x48): MCC 0xA0 -> Xbox s_physics_model_sphere */
			{
				uint32_t cnt = 0, va = 0, src_off = 0;
				memcpy(&cnt, ph_hdr + 0x48u, 4);
				memcpy(&va, ph_hdr + 0x4Cu, 4);
				if (resolve_phmo_src(va, cnt, 0xA0u, &src_off))
				{
					uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_sphere));
					if (dst_off != 0)
					{
						for (uint32_t k = 0; k < cnt; k++)
						{
							convert_mcc_sphere_to_xbox(
								unified.data() + src_off + k * 0xA0u,
								(s_physics_model_sphere *)(unified.data() + dst_off + k * sizeof(s_physics_model_sphere)));
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(ph_hdr + 0x4Cu, &new_va, 4);
						did_phmo = true;
					}
				}
			}
			/* pills (+0x58): MCC 0x60 -> Xbox s_physics_model_pill */
			{
				uint32_t cnt = 0, va = 0, src_off = 0;
				memcpy(&cnt, ph_hdr + 0x58u, 4);
				memcpy(&va, ph_hdr + 0x5Cu, 4);
				if (resolve_phmo_src(va, cnt, 0x60u, &src_off))
				{
					uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_pill));
					if (dst_off != 0)
					{
						for (uint32_t k = 0; k < cnt; k++)
						{
							convert_mcc_pill_to_xbox(
								unified.data() + src_off + k * 0x60u,
								(s_physics_model_pill *)(unified.data() + dst_off + k * sizeof(s_physics_model_pill)));
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(ph_hdr + 0x5Cu, &new_va, 4);
						did_phmo = true;
					}
				}
			}
			/* boxes (+0x60): MCC 0xB0 -> Xbox s_physics_model_box */
			{
				uint32_t cnt = 0, va = 0, src_off = 0;
				memcpy(&cnt, ph_hdr + 0x60u, 4);
				memcpy(&va, ph_hdr + 0x64u, 4);
				if (resolve_phmo_src(va, cnt, 0xB0u, &src_off))
				{
					uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_box));
					if (dst_off != 0)
					{
						for (uint32_t k = 0; k < cnt; k++)
						{
							convert_mcc_box_to_xbox(
								unified.data() + src_off + k * 0xB0u,
								(s_physics_model_box *)(unified.data() + dst_off + k * sizeof(s_physics_model_box)));
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(ph_hdr + 0x64u, &new_va, 4);
						did_phmo = true;
					}
				}
			}
			/* polyhedra (+0x70): MCC 0x120 -> Xbox s_physics_model_polyhedron */
			{
				uint32_t cnt = 0, va = 0, src_off = 0;
				memcpy(&cnt, ph_hdr + 0x70u, 4);
				memcpy(&va, ph_hdr + 0x74u, 4);
				if (resolve_phmo_src(va, cnt, 0x120u, &src_off))
				{
					uint32_t dst_off = arena_alloc(cnt * (uint32_t)sizeof(s_physics_model_polyhedron));
					if (dst_off != 0)
					{
						for (uint32_t k = 0; k < cnt; k++)
						{
							convert_mcc_polyhedron_to_xbox(
								unified.data() + src_off + k * 0x120u,
								(s_physics_model_polyhedron *)(unified.data() + dst_off + k * sizeof(s_physics_model_polyhedron)));
						}
						uint32_t new_va = k_xbox_physical_tag_base + dst_off;
						memcpy(ph_hdr + 0x74u, &new_va, 4);
						did_phmo = true;
					}
				}
			}
			if (did_phmo) converted_phmos++;
		}

		uinst[i].address = rebased_tag_va;
		uinst[i].size = rebased_tag_size;
	}

	/* Authoritative snd! -> ugh! chunk codec & .dat routing pass (eliminates broken %36 heuristic). */
	uint32_t opus_sound_chunks = 0, adpcm_sound_chunks = 0, pcm_sound_chunks = 0, wma_sound_chunks = 0;
	uint32_t en_sound_chunks = 0, remast_sound_chunks = 0;
	if (!g_mcc.sound_chunks.empty())
	{
		auto get_orig_tag_name = [&](uint32_t tag_idx) -> char const *
		{
			auto read_from = [](std::vector<uint8_t> const &raw_vec, uint32_t idx) -> char const *
			{
				if (raw_vec.size() < k_mcc_map_header_size) return NULL;
				s_mcc_map_header const *h = (s_mcc_map_header const *)raw_vec.data();
				if (idx >= h->tag_name_count) return NULL;
				uint32_t ioff = h->tag_name_index_offset + idx * 4u;
				if (ioff + 4u > raw_vec.size()) return NULL;
				uint32_t noff = 0xFFFFFFFFu;
				memcpy(&noff, raw_vec.data() + ioff, 4);
				if (noff == 0xFFFFFFFFu || noff >= h->tag_name_data_size) return NULL;
				uint32_t pos = h->tag_name_data_offset + noff;
				if (pos >= raw_vec.size()) return NULL;
				return (char const *)(raw_vec.data() + pos);
			};
			if (uses_shared && shared_raw && tag_idx < tag_count && orig_tags[tag_idx].orig_addr < map_vbase)
			{
				char const *sn = read_from(*shared_raw, tag_idx);
				if (sn && sn[0]) return sn;
			}
			char const *mn = read_from(map_raw, tag_idx);
			if (mn && mn[0]) return mn;
			if (uses_shared && shared_raw) return read_from(*shared_raw, tag_idx);
			return NULL;
		};

		auto mcc_sr_to_hz = [](uint8_t sr) -> uint32_t
		{
			switch (sr)
			{
			case 0u: return 22050u;
			case 1u: return 44100u;
			case 2u: return 32000u;
			case 3u: return 48000u;
			default: return 44100u;
			}
		};

		for (uint32_t i = 0; i < tag_count; i++)
		{
			s_orig_tag_info const &ti = orig_tags[i];
			if (ti.group_tag != 'snd!' || ti.orig_addr == 0 || ti.size < 0x14u || ti.unified_off + 0x14u > data_base_size) continue;
			bool is_local_snd = (uses_shared && ti.orig_addr >= map_vbase && local_ugh_idx != UINT32_MAX && primary_ugh_idx != UINT32_MAX);
			auto const &codec_tbl = is_local_snd ? local_ugh_codecs : primary_ugh_codecs;
			uint8_t const *src = unified.data() + ti.unified_off;
			uint8_t codec_idx = src[3];
			if (codec_idx >= codec_tbl.size()) continue;
			s_mcc_platform_codec const &c = codec_tbl[codec_idx];
			uint32_t sr_hz = mcc_sr_to_hz(c.sample_rate);

			char const *tname = get_orig_tag_name(i);
			bool is_remastered = (tname != NULL && _strnicmp(tname, "sound_remastered\\", 17) == 0);

			int16_t first_pr = 0;
			memcpy(&first_pr, src + 0x08u, 2);
			uint8_t pr_n = src[0x0Au];
			uint32_t pr_cnt = is_local_snd ? loc_pr_cnt : sh_pr_cnt;
			uint32_t pr_off = is_local_snd ? loc_pr_off : sh_pr_off;
			uint32_t pm_cnt = is_local_snd ? loc_perm_cnt : sh_perm_cnt;
			uint32_t pm_off = is_local_snd ? loc_perm_off : sh_perm_off;
			uint32_t l0_cnt = is_local_snd ? loc_chk_cnt : sh_chk_cnt;
			uint32_t l0_off = is_local_snd ? loc_chk_off : sh_chk_off;
			uint32_t l1_cnt = is_local_snd ? loc_chk1_cnt : sh_chk1_cnt;
			uint32_t l1_off = is_local_snd ? loc_chk1_off : sh_chk1_off;
			uint32_t chunk_bias = is_local_snd ? actual_sh_chks : 0u;
			uint32_t avail_chks = is_local_snd ? actual_loc_chks : actual_sh_chks;
			if (first_pr < 0 || pr_n == 0 || pr_off == 0 || pm_off == 0 || avail_chks == 0) continue;

			for (uint32_t pr_k = 0; pr_k < pr_n; pr_k++)
			{
				uint32_t pri = (uint32_t)first_pr + pr_k;
				if (pri >= pr_cnt) break;
				int16_t fperm = 0, pcnt = 0;
				memcpy(&fperm, unified.data() + pr_off + pri * 12u + 8u, 2);
				memcpy(&pcnt, unified.data() + pr_off + pri * 12u + 10u, 2);
				if (fperm < 0 || pcnt <= 0) continue;

				for (int32_t pk = 0; pk < pcnt; pk++)
				{
					uint32_t pi = (uint32_t)fperm + (uint32_t)pk;
					if (pi >= pm_cnt) break;
					uint8_t const *sp = unified.data() + pm_off + pi * 16u;
					uint32_t pl_cnt = 0, pl_ptr = 0;
					memcpy(&pl_cnt, sp + 8u, 4);
					memcpy(&pl_ptr, sp + 12u, 4);
					if (pl_cnt == 0 || pl_cnt > 16u || pl_ptr == 0) continue;
					uint32_t pl_off = resolve_ugh_off(pl_ptr);
					if (pl_off + 8u > data_base_size) continue;

					int16_t fc0 = 0, cc0 = 0;
					memcpy(&fc0, unified.data() + pl_off + 4u, 2);
					memcpy(&cc0, unified.data() + pl_off + 6u, 2);
					if (fc0 < 0 || cc0 <= 0) continue;

					bool have_pl1 = false;
					int16_t fc1 = -1, cc1 = 0;
					if (pl_cnt >= 2u && pl_off + 16u <= data_base_size)
					{
						memcpy(&fc1, unified.data() + pl_off + 12u, 2);
						memcpy(&cc1, unified.data() + pl_off + 14u, 2);
						have_pl1 = true;
					}

					for (int32_t ck = 0; ck < cc0; ck++)
					{
						uint32_t ci = (uint32_t)fc0 + (uint32_t)ck;
						if (ci >= avail_chks || ci >= l0_cnt || chunk_bias + ci >= g_mcc.sound_chunks.size()) break;
						s_mcc_sound_chunk_desc &cd = g_mcc.sound_chunks[chunk_bias + ci];
						cd.mcc_compression = c.compression;
						cd.mcc_encoding = c.encoding;
						cd.sample_rate_hz = sr_hz;

						if (is_remastered)
						{
							cd.dat_file_id = (uint8_t)k_mcc_sound_dat_remastered;
						}
						else if (have_pl1 && l1_off != 0 && fc1 >= 0 && (uint32_t)(fc1 + ck) < l1_cnt && cc0 == cc1)
						{
							uint32_t do0 = 0, sf0 = 0, do1 = 0, sf1 = 0;
							memcpy(&do0, unified.data() + l0_off + ci * 16u + 0u, 4);
							memcpy(&sf0, unified.data() + l0_off + ci * 16u + 4u, 4);
							uint32_t ci1 = (uint32_t)(fc1 + ck);
							memcpy(&do1, unified.data() + l1_off + ci1 * 16u + 0u, 4);
							memcpy(&sf1, unified.data() + l1_off + ci1 * 16u + 4u, 4);
							cd.dat_file_id = (do0 != do1 || sf0 != sf1) ? (uint8_t)k_mcc_sound_dat_en : (uint8_t)k_mcc_sound_dat_neutral;
						}
						else if (have_pl1 && (fc1 < 0 || cc0 != cc1))
						{
							cd.dat_file_id = (uint8_t)k_mcc_sound_dat_en;
						}
						else
						{
							cd.dat_file_id = (uint8_t)k_mcc_sound_dat_neutral;
						}
					}
				}
			}
		}

		for (size_t k = 0; k < g_mcc.sound_chunks.size(); k++)
		{
			s_mcc_sound_chunk_desc const &cd = g_mcc.sound_chunks[k];
			if (cd.mcc_compression == 5u) opus_sound_chunks++;
			else if (cd.mcc_compression == 1u) adpcm_sound_chunks++;
			else if (cd.mcc_compression == 3u) pcm_sound_chunks++;
			else if (cd.mcc_compression == 4u) wma_sound_chunks++;
			if (cd.dat_file_id == (uint8_t)k_mcc_sound_dat_en) en_sound_chunks++;
			else if (cd.dat_file_id == (uint8_t)k_mcc_sound_dat_remastered) remast_sound_chunks++;
		}
	}

	/* Fix MCC matg.sound_globals[0]: MCC inserted a second 'sncl' tag_reference (remastered) at +0x08,
	 * shifting sfx+/snmx/spk!/runtime_gestalt_sound_definition_index (ugh!) right by 8 bytes.
	 */
	if (glob_abs < tag_count && orig_tags[glob_abs].orig_addr != 0 && orig_tags[glob_abs].size >= 0xC8u)
	{
		uint32_t sg_cnt = 0, sg_va = 0;
		memcpy(&sg_cnt, unified.data() + glob_unified_off + 0xC0u, 4);
		memcpy(&sg_va, unified.data() + glob_unified_off + 0xC4u, 4);
		if (sg_cnt > 0 && sg_va >= k_xbox_physical_tag_base)
		{
			uint32_t sg_off = sg_va - k_xbox_physical_tag_base;
			if (sg_off + 0x34u <= data_base_size)
			{
				uint32_t tag0 = 0, tag1 = 0;
				memcpy(&tag0, unified.data() + sg_off + 0x00u, 4);
				memcpy(&tag1, unified.data() + sg_off + 0x08u, 4);
				if (tag0 == 'sncl' && tag1 == 'sncl')
				{
					uint32_t sg_new = arena_alloc(0x34u);
					if (sg_new != 0)
					{
						memset(unified.data() + sg_new, 0, 0x34u);
						/* port: select Classic sound\sound_classes at +0x08 (120B stride), skipping remastered at +0x00 (130B stride) */
						memcpy(unified.data() + sg_new + 0x00u, unified.data() + sg_off + 0x08u, 0x2Cu); /* classic sncl + sfx+, snmx, spk!, runtime_gestalt */
						uint32_t new_sg_va = k_xbox_physical_tag_base + sg_new;
						memcpy(unified.data() + glob_unified_off + 0xC4u, &new_sg_va, 4);
						port_log("mcc_content: shifted matg.sound_globals[0] (selected Classic sncl at +0x08)");
					}
				}
			}
		}
	}

	/* Restore matg.language_packs pointing into our virtual lang block (0x20000000L..). */
	g_mcc.v8_lang_block.clear();
	g_mcc.off_lang_block = 0x20000000L;
	if (has_lang_packs)
	{
		auto resolve_lang_vec = [&](uint32_t bits) -> std::vector<uint8_t> const *
		{
			if (bits == 2u)
			{
				std::vector<uint8_t> const *v = NULL;
				if (load_shared_map_cached(_scenario_type_multiplayer, &v) && v) return v;
				return NULL;
			}
			if (bits == 3u)
			{
				std::vector<uint8_t> const *v = NULL;
				if (load_shared_map_cached(_scenario_type_solo, &v) && v) return v;
				return NULL;
			}
			if (bits == 1u)
			{
				if (g_mcc.ui_shared_raw.empty())
				{
					char path[600];
					_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\mainmenu.map", g_mcc.maps_dir);
					if (!decompress_mcc_map_file(path, g_mcc.ui_shared_raw)) return NULL;
					port_log("mcc_content: cached mainmenu.map for UI shared resources (%u bytes)", (unsigned)g_mcc.ui_shared_raw.size());
				}
				return &g_mcc.ui_shared_raw;
			}
			return &map_raw;
		};

		for (int lp = 0; lp < 9; lp++)
		{
			s_raw_lang_pack out_lp = {};
			if (saved_langs[lp].num_strings > 0 && saved_langs[lp].data_size > 0 &&
				saved_langs[lp].num_strings < 65536 && saved_langs[lp].data_size < 0x01000000u)
			{
				uint32_t refs_bytes = saved_langs[lp].num_strings * 8u;
				uint32_t refs_padded = (uint32_t)round_512((long)refs_bytes);
				uint32_t data_padded = (uint32_t)round_512((long)saved_langs[lp].data_size);

				uint32_t ref_bits = (saved_langs[lp].ref_file_off >> 30) & 3u;
				uint32_t ref_raw = saved_langs[lp].ref_file_off & 0x3FFFFFFFu;
				uint32_t dat_bits = (saved_langs[lp].data_file_off >> 30) & 3u;
				uint32_t dat_raw = saved_langs[lp].data_file_off & 0x3FFFFFFFu;

				std::vector<uint8_t> const *ref_vec = resolve_lang_vec(ref_bits);
				if (ref_bits == 0u && (!ref_vec || ref_raw + refs_bytes > ref_vec->size()) && uses_shared && shared_raw)
				{
					ref_vec = shared_raw;
				}
				std::vector<uint8_t> const *dat_vec = resolve_lang_vec(dat_bits);
				if (dat_bits == 0u && (!dat_vec || dat_raw + saved_langs[lp].data_size > dat_vec->size()) && uses_shared && shared_raw)
				{
					dat_vec = shared_raw;
				}

				if (ref_vec && dat_vec &&
					ref_raw + refs_bytes <= ref_vec->size() &&
					dat_raw + saved_langs[lp].data_size <= dat_vec->size())
				{
					uint32_t v_ref_rel = (uint32_t)g_mcc.v8_lang_block.size();
					g_mcc.v8_lang_block.resize(v_ref_rel + refs_padded, 0);
					memcpy(g_mcc.v8_lang_block.data() + v_ref_rel, ref_vec->data() + ref_raw, refs_bytes);

					uint32_t v_data_rel = (uint32_t)g_mcc.v8_lang_block.size();
					g_mcc.v8_lang_block.resize(v_data_rel + data_padded, 0);
					memcpy(g_mcc.v8_lang_block.data() + v_data_rel, dat_vec->data() + dat_raw, saved_langs[lp].data_size);

					out_lp.num_strings = saved_langs[lp].num_strings;
					out_lp.data_size = saved_langs[lp].data_size;
					out_lp.ref_file_off = (uint32_t)(g_mcc.off_lang_block + v_ref_rel);
					out_lp.data_file_off = (uint32_t)(g_mcc.off_lang_block + v_data_rel);
				}
			}
			memcpy(unified.data() + glob_unified_off + 0x188 + lp * sizeof(s_raw_lang_pack), &out_lp, sizeof(out_lp));
		}
		port_log("mcc_content: restored language packs (%u bytes virtualized)", (unsigned)g_mcc.v8_lang_block.size());
	}

	/* Rebase tags header pointers */
	uth->tag_groups_off = k_xbox_physical_tag_base + tag_groups_off;
	uth->tag_instances_off = k_xbox_physical_tag_base + tag_inst_off;

	/* Synthesize s_cache_file_structure_bsp_header blocks for scnr->structure_bsp_references */
	g_mcc.v8_bsp_block.clear();
	uint32_t scen_abs = uth->scenario_tag_index & 0xFFFFu;
	if (scen_abs < tag_count && orig_tags[scen_abs].orig_addr != 0 &&
		range_in_bounds(orig_tags[scen_abs].unified_off, sizeof(scenario), total_tags_size))
	{
		uint32_t scen_off = orig_tags[scen_abs].unified_off;
		scenario *scnr = (scenario *)(unified.data() + scen_off);
		uint32_t bsp_count = (uint32_t)scnr->structure_bsp_references.count;
		uint32_t bsp_va = (uint32_t)(uintptr_t)scnr->structure_bsp_references.address;
		if (bsp_count > 0 && bsp_count <= 32 && bsp_va >= k_xbox_physical_tag_base)
		{
			uint32_t bsp_arr_off = bsp_va - k_xbox_physical_tag_base;
			if (bsp_arr_off + bsp_count * sizeof(scenario_structure_bsp_reference) <= data_base_size)
			{
				scenario_structure_bsp_reference *refs = (scenario_structure_bsp_reference *)(unified.data() + bsp_arr_off);
				for (uint32_t b = 0; b < bsp_count; b++)
				{
					uint32_t sbsp_idx = (uint32_t)refs[b].structure_bsp.index & 0xFFFFu;
					uint32_t ltmp_idx = (uint32_t)refs[b].structure_lightmap.index & 0xFFFFu;
					void *sbsp_va = (sbsp_idx < tag_count) ? (void *)(uintptr_t)uinst[sbsp_idx].address : NULL;
					void *ltmp_va = (refs[b].structure_lightmap.index != NONE && ltmp_idx < tag_count) ? (void *)(uintptr_t)uinst[ltmp_idx].address : NULL;

					struct { long total_size; void *structure_bsp; void *structure_lightmap; unsigned long signature; } hdr16;
					hdr16.total_size = 512;
					hdr16.structure_bsp = sbsp_va;
					hdr16.structure_lightmap = ltmp_va;
					hdr16.signature = 'sbsp';

					long bsp_rel = (long)g_mcc.v8_bsp_block.size();
					size_t prev = g_mcc.v8_bsp_block.size();
					g_mcc.v8_bsp_block.resize(prev + 512, 0);
					memcpy(g_mcc.v8_bsp_block.data() + prev, &hdr16, sizeof(hdr16));

					refs[b].offset = 0x30000000L + bsp_rel; /* marker resolved in read_virtual (top 2 bits = 00 non-shared) */
					refs[b].size = 512;
					refs[b].address = (void *)(uintptr_t)(k_xbox_physical_tag_base + total_tags_size - 0x1000u);
					/* Clear tag_instance.base_address so scenario_structure_bsp_load's assert (!base_address) passes */
					if (sbsp_idx < tag_count) uinst[sbsp_idx].address = 0;
					if (refs[b].structure_lightmap.index != NONE && ltmp_idx < tag_count) uinst[ltmp_idx].address = 0;
				}
			}
		}
	}

	/* Populate v8 header block (read at tags_offset) and tag data block (read at tags_offset + hdr_block_size) */
	g_mcc.v8_tags_header_block.assign(unified.data(), unified.data() + hdr_block_size);
	uint32_t tag_data_size = total_tags_size - hdr_block_size;
	g_mcc.v8_tag_data_block.assign(unified.data() + hdr_block_size, unified.data() + total_tags_size);

	/* Extract string_ids */
	uint32_t sid_count = std::min<uint32_t>(mh->string_id_count, k_mcc_max_string_id_count);
	uint32_t sid_idx_sz = sid_count * 4u;
	uint32_t sid_data_sz = std::min<uint32_t>(mh->string_id_data_size, k_mcc_max_string_id_buf - 512);
	g_mcc.v8_string_id_index.assign(round_512(sid_idx_sz), 0);
	g_mcc.v8_string_id_data.assign(round_512(sid_data_sz), 0);
	if (mh->string_id_index_offset + sid_idx_sz <= map_raw.size())
		memcpy(g_mcc.v8_string_id_index.data(), map_raw.data() + mh->string_id_index_offset, sid_idx_sz);
	if (mh->string_id_data_offset + sid_data_sz <= map_raw.size())
		memcpy(g_mcc.v8_string_id_data.data(), map_raw.data() + mh->string_id_data_offset, sid_data_sz);

	/* port: build bidirectional MCC <-> Xbox TU1.5 string_id remap tables (fixes HUD input1..4 & Escape menu strings). */
	g_mcc.xbox_to_mcc_sid.clear();
	g_mcc.mcc_to_xbox_sid.clear();
	if (sid_count > 0 && sid_data_sz > 0)
	{
		std::unordered_map<std::string, uint32_t> mcc_by_name;
		mcc_by_name.reserve(sid_count);
		uint32_t const *sidx_ptr = (uint32_t const *)g_mcc.v8_string_id_index.data();
		char const *sdat_ptr = (char const *)g_mcc.v8_string_id_data.data();
		for (uint32_t si = 0; si < sid_count; si++)
		{
			uint32_t off = sidx_ptr[si];
			if (off >= sid_data_sz) continue;
			size_t max_len = sid_data_sz - off;
			size_t slen = strnlen(sdat_ptr + off, max_len);
			if (slen == 0 || slen > 127) continue;
			std::string key(sdat_ptr + off, slen);
			if (mcc_by_name.find(key) == mcc_by_name.end())
			{
				uint32_t mcc_sid = ((uint32_t)slen << 24) | (si & 0x00FFFFFFu);
				mcc_by_name.emplace(std::move(key), mcc_sid);
			}
		}
		g_mcc.xbox_to_mcc_sid.reserve(k_xbox_tu15_string_id_count);
		g_mcc.mcc_to_xbox_sid.reserve(k_xbox_tu15_string_id_count);
		for (size_t xi = 0; xi < k_xbox_tu15_string_id_count; xi++)
		{
			s_xbox_tu15_string_id_entry const &ent = k_xbox_tu15_string_ids[xi];
			auto it = mcc_by_name.find(ent.name);
			if (it != mcc_by_name.end())
			{
				g_mcc.xbox_to_mcc_sid[ent.xbox_sid] = it->second;
				g_mcc.mcc_to_xbox_sid[it->second] = ent.xbox_sid;
			}
		}
		port_log("mcc_content: built string_id remap (%u matched of %u Xbox TU1.5)",
			(unsigned)g_mcc.xbox_to_mcc_sid.size(), (unsigned)k_xbox_tu15_string_id_count);
	}

	/* Extract debug tag names (merge shared.map names when uses_shared is true) */
	uint32_t tn_count = std::min<uint32_t>(mh->tag_name_count, k_mcc_max_debug_tags);
	uint32_t tn_idx_sz = tn_count * 4u;
	uint32_t tn_data_sz = std::min<uint32_t>(mh->tag_name_data_size, k_mcc_max_debug_name_buf - 512);
	if (uses_shared && shared_raw)
	{
		s_mcc_map_header const *sh = (s_mcc_map_header const *)shared_raw->data();
		uint32_t sh_data_sz = std::min<uint32_t>(sh->tag_name_data_size, k_mcc_max_debug_name_buf / 2);
		uint32_t map_data_sz = std::min<uint32_t>(mh->tag_name_data_size, (k_mcc_max_debug_name_buf - 512) - sh_data_sz);
		uint32_t total_data_sz = sh_data_sz + map_data_sz;

		g_mcc.v8_tag_name_index.assign(round_512(tn_idx_sz), 0);
		g_mcc.v8_tag_name_data.assign(round_512(total_data_sz), 0);

		if (sh->tag_name_data_offset + sh_data_sz <= shared_raw->size())
			memcpy(g_mcc.v8_tag_name_data.data(), shared_raw->data() + sh->tag_name_data_offset, sh_data_sz);
		if (mh->tag_name_data_offset + map_data_sz <= map_raw.size())
			memcpy(g_mcc.v8_tag_name_data.data() + sh_data_sz, map_raw.data() + mh->tag_name_data_offset, map_data_sz);

		uint32_t *dst_idx = (uint32_t *)g_mcc.v8_tag_name_index.data();
		for (uint32_t i = 0; i < tn_count; i++)
		{
			uint32_t m_off = 0xFFFFFFFFu;
			if (mh->tag_name_index_offset + (i + 1) * 4u <= map_raw.size())
				memcpy(&m_off, map_raw.data() + mh->tag_name_index_offset + i * 4u, 4);
			if (m_off != 0xFFFFFFFFu && m_off < map_data_sz)
			{
				dst_idx[i] = sh_data_sz + m_off;
			}
			else if (i < sh->tag_name_count && sh->tag_name_index_offset + (i + 1) * 4u <= shared_raw->size())
			{
				uint32_t s_off = 0xFFFFFFFFu;
				memcpy(&s_off, shared_raw->data() + sh->tag_name_index_offset + i * 4u, 4);
				dst_idx[i] = (s_off != 0xFFFFFFFFu && s_off < sh_data_sz) ? s_off : 0u;
			}
			else
			{
				dst_idx[i] = 0u;
			}
		}
		tn_data_sz = total_data_sz;
	}
	else
	{
		g_mcc.v8_tag_name_index.assign(round_512(tn_idx_sz), 0);
		g_mcc.v8_tag_name_data.assign(round_512(tn_data_sz), 0);
		if (mh->tag_name_index_offset + tn_idx_sz <= map_raw.size())
			memcpy(g_mcc.v8_tag_name_index.data(), map_raw.data() + mh->tag_name_index_offset, tn_idx_sz);
		if (mh->tag_name_data_offset + tn_data_sz <= map_raw.size())
			memcpy(g_mcc.v8_tag_name_data.data(), map_raw.data() + mh->tag_name_data_offset, tn_data_sz);
	}

	/* Retain raw decompressed resource/geometry section [0, mh->tags_offset) so 'blkh' geometry blocks
	 * stay at their exact original file offsets when geometry_cache queries them.
	 */
	g_mcc.active_map_resources.assign(map_raw.data(), map_raw.data() + mh->tags_offset);

	/* Lay out virtual file offsets strictly AFTER active_map_resources (and < 0x20000000L). */
	long cur = round_512((long)mh->tags_offset);
	g_mcc.off_tags_header = cur;       cur += round_512((long)g_mcc.v8_tags_header_block.size());
	g_mcc.off_tag_data = cur;          cur += round_512((long)g_mcc.v8_tag_data_block.size());
	g_mcc.off_string_id_index = cur;   cur += round_512((long)g_mcc.v8_string_id_index.size());
	g_mcc.off_string_id_data = cur;    cur += round_512((long)g_mcc.v8_string_id_data.size());
	g_mcc.off_tag_name_index = cur;    cur += round_512((long)g_mcc.v8_tag_name_index.size());
	g_mcc.off_tag_name_data = cur;     cur += round_512((long)g_mcc.v8_tag_name_data.size());
	g_mcc.off_bsp_block = 0x30000000L;

	/* Fixup synthesized BSP block offsets to use our dedicated virtual marker range */
	/* (Done above: refs[b].offset = 0x30000000L + bsp_rel) */

	/* Synthesize Xbox v8 s_cache_file_header */
	memset(&g_mcc.v8_header, 0, sizeof(g_mcc.v8_header));
	g_mcc.v8_header.header_signature = k_cache_file_header_signature;
	g_mcc.v8_header.version = k_cache_file_version;
	g_mcc.v8_header.size = cur;
	g_mcc.v8_header.tags_offset = g_mcc.off_tags_header;
	g_mcc.v8_header.tags_header_size = (long)hdr_block_size;
	g_mcc.v8_header.tag_data_size = (long)tag_data_size;
	g_mcc.v8_header.total_tags_size = (long)total_tags_size;
	g_mcc.v8_header.path.set(mh->tag_path);
	g_mcc.v8_header.build_number.set("02.09.27.09809");
	g_mcc.v8_header.scenario_type = (short)mh->scenario_type;
	g_mcc.v8_header.checksum = uth->tags_checksum;
	g_mcc.v8_header.string_id_buffers_offset = 0;
	g_mcc.v8_header.string_id_count = (long)sid_count;
	g_mcc.v8_header.string_id_data_count = (long)sid_data_sz;
	g_mcc.v8_header.string_id_index_offset = g_mcc.off_string_id_index;
	g_mcc.v8_header.string_id_data_offset = g_mcc.off_string_id_data;
	g_mcc.v8_header.name.set(mh->name);
	g_mcc.v8_header.tag_path.set(mh->tag_path);
	g_mcc.v8_header.debug_tag_name_count = (long)tn_count;
	g_mcc.v8_header.debug_tag_name_data_offset = g_mcc.off_tag_name_data;
	g_mcc.v8_header.debug_tag_name_data_size = (long)tn_data_sz;
	g_mcc.v8_header.debug_tag_name_index_offset = g_mcc.off_tag_name_index;
	g_mcc.v8_header.footer_signature = k_cache_file_footer_signature;

	g_mcc.loaded_tag_count = tag_count;
	g_mcc.map_open = true;

	if (out_v8_header) memcpy(out_v8_header, &g_mcc.v8_header, sizeof(g_mcc.v8_header));
	port_set_current_map(mh->name);
	uint32_t arena_used = arena_cursor - align_up_u32(data_base_size, 16u);
	port_log("mcc_content: opened v13 '%s' (type=%d, shared=%d, tags=%u, geo_prot=%u, bitm_conv=%u, bitm_res=%u, lsnd_conv=%u, jmad_conv=%u, ugh_conv=%u, snd_conv=%u, snd_chunks=%u[opus=%u,adpcm=%u,pcm=%u,wma=%u,en=%u,remast=%u], sncl_conv=%u, vehi_conv=%u, char_conv=%u, phmo_conv=%u, arena=0x%X/0x%X, total_tags=0x%X)",
		mh->name, mh->scenario_type, (int)uses_shared, tag_count, protected_geo_blocks,
		converted_bitms, (unsigned)g_mcc.bitmap_resources.size(), converted_lsnds, converted_jmads, converted_ughs, converted_snds, converted_sound_chunks,
		opus_sound_chunks, adpcm_sound_chunks, pcm_sound_chunks, wma_sound_chunks, en_sound_chunks, remast_sound_chunks,
		converted_sncls, converted_vehis, converted_chars, converted_phmos, arena_used, k_mcc_tag_arena_reserve, total_tags_size);
	return true;
}

void mcc_content_close_map(void)
{
	g_mcc.map_open = false;
	g_mcc.loaded_tag_count = 0;
	g_mcc.bitmap_resources.clear();
	g_mcc.sound_chunks.clear();
	g_mcc.v8_tags_header_block.clear();
	g_mcc.v8_tag_data_block.clear();
	g_mcc.v8_string_id_index.clear();
	g_mcc.v8_string_id_data.clear();
	g_mcc.v8_tag_name_index.clear();
	g_mcc.v8_tag_name_data.clear();
	g_mcc.v8_lang_block.clear();
	g_mcc.v8_bsp_block.clear();
	g_mcc.active_map_resources.clear();
}

static bool copy_from_vec(std::vector<uint8_t> const &vec, long rel, long size, void *dst, long *out_bytes)
{
	if (rel < 0 || (size_t)rel >= vec.size()) { if (out_bytes) *out_bytes = 0; return false; }
	size_t avail = vec.size() - (size_t)rel;
	size_t n = std::min<size_t>((size_t)size, avail);
	memcpy(dst, vec.data() + rel, n);
	if (n < (size_t)size) memset((uint8_t *)dst + n, 0, (size_t)size - n);
	if (out_bytes) *out_bytes = (long)size;
	return true;
}

bool mcc_content_read_virtual(long offset, long size, void *buffer, long *out_bytes_read)
{
	if (out_bytes_read) *out_bytes_read = 0;
	if (!g_mcc.map_open || !buffer || size <= 0) return false;

	uint32_t shared_bits = ((uint32_t)offset >> 30) & 3u;
	long raw_off = offset & 0x3FFFFFFFL;
	if (shared_bits == 1u)
	{
		if (g_mcc.ui_shared_raw.empty())
		{
			char path[600];
			_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\mainmenu.map", g_mcc.maps_dir);
			if (!decompress_mcc_map_file(path, g_mcc.ui_shared_raw)) return false;
			port_log("mcc_content: cached mainmenu.map for UI shared resources (%u bytes)", (unsigned)g_mcc.ui_shared_raw.size());
		}
		return copy_from_vec(g_mcc.ui_shared_raw, raw_off, size, buffer, out_bytes_read);
	}
	if (shared_bits == 2u)
	{
		std::vector<uint8_t> const *sh = NULL;
		if (!load_shared_map_cached(_scenario_type_multiplayer, &sh) || !sh) return false;
		return copy_from_vec(*sh, raw_off, size, buffer, out_bytes_read);
	}
	if (shared_bits == 3u)
	{
		std::vector<uint8_t> const *sh = NULL;
		if (!load_shared_map_cached(_scenario_type_solo, &sh) || !sh) return false;
		return copy_from_vec(*sh, raw_off, size, buffer, out_bytes_read);
	}

	if (offset >= 0 && offset < (long)g_mcc.active_map_resources.size())
	{
		return copy_from_vec(g_mcc.active_map_resources, offset, size, buffer, out_bytes_read);
	}

	if (offset >= 0x38000000L && offset < 0x40000000L)
	{
		size_t chunk_idx = (size_t)((offset - 0x38000000L) / 512L);
		memset(buffer, 0, (size_t)size);
		if (chunk_idx < g_mcc.sound_chunks.size() && g_mcc.sound_chunks[chunk_idx].dat_size > 0u)
		{
			s_mcc_sound_chunk_desc const &c = g_mcc.sound_chunks[chunk_idx];
			char const *dat_name = (c.dat_file_id == (uint8_t)k_mcc_sound_dat_en)
				? "sounds_en.dat"
				: ((c.dat_file_id == (uint8_t)k_mcc_sound_dat_remastered) ? "sounds_remastered.dat" : "sounds_neutral.dat");
			uint32_t to_read = (uint32_t)size < c.dat_size ? (uint32_t)size : c.dat_size;
			size_t rd = 0;
			mcc_content_read_sound_dat(dat_name, c.dat_offset, to_read, buffer, &rd);
		}
		if (out_bytes_read) *out_bytes_read = size;
		return true;
	}
	if (offset >= g_mcc.off_bsp_block && offset < g_mcc.off_bsp_block + 0x01000000L)
	{
		return copy_from_vec(g_mcc.v8_bsp_block, offset - g_mcc.off_bsp_block, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_lang_block && offset < g_mcc.off_lang_block + 0x0F000000L)
	{
		return copy_from_vec(g_mcc.v8_lang_block, offset - g_mcc.off_lang_block, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_tags_header && offset < g_mcc.off_tag_data)
	{
		return copy_from_vec(g_mcc.v8_tags_header_block, offset - g_mcc.off_tags_header, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_tag_data && offset < g_mcc.off_string_id_index)
	{
		return copy_from_vec(g_mcc.v8_tag_data_block, offset - g_mcc.off_tag_data, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_string_id_index && offset < g_mcc.off_string_id_data)
	{
		return copy_from_vec(g_mcc.v8_string_id_index, offset - g_mcc.off_string_id_index, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_string_id_data && offset < g_mcc.off_tag_name_index)
	{
		return copy_from_vec(g_mcc.v8_string_id_data, offset - g_mcc.off_string_id_data, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_tag_name_index && offset < g_mcc.off_tag_name_data)
	{
		return copy_from_vec(g_mcc.v8_tag_name_index, offset - g_mcc.off_tag_name_index, size, buffer, out_bytes_read);
	}
	if (offset >= g_mcc.off_tag_name_data)
	{
		return copy_from_vec(g_mcc.v8_tag_name_data, offset - g_mcc.off_tag_name_data, size, buffer, out_bytes_read);
	}
	return false;
}

static s_mcc_bitmap_resource const *find_mcc_bitmap_resource(void const *bitmap_data_ptr)
{
	if (!bitmap_data_ptr) return NULL;
	auto it = g_mcc.bitmap_resources.find((uint32_t)(uintptr_t)bitmap_data_ptr);
	if (it != g_mcc.bitmap_resources.end()) return &it->second;
	auto pit = g_mcc.preview_bitmap_resources.find((uintptr_t)bitmap_data_ptr);
	if (pit != g_mcc.preview_bitmap_resources.end()) return &pit->second;
	return NULL;
}

bool mcc_content_has_bitmap_resource(void const *bitmap_data_ptr)
{
	if (!g_mcc.active || !bitmap_data_ptr) return false;
	return find_mcc_bitmap_resource(bitmap_data_ptr) != NULL;
}

bool mcc_content_get_bitmap_resource_dims(void const *bitmap_data_ptr, int *out_w, int *out_h)
{
	if (!g_mcc.active || !bitmap_data_ptr) return false;
	s_mcc_bitmap_resource const *res = find_mcc_bitmap_resource(bitmap_data_ptr);
	if (!res || res->width <= 0 || res->height <= 0) return false;
	if (out_w) *out_w = (int)res->width;
	if (out_h) *out_h = (int)res->height;
	return true;
}

float mcc_content_get_hud_bitmap_scale(void const *bitmap_data_ptr)
{
	if (!g_mcc.active || !bitmap_data_ptr) return 1.0f;
	s_mcc_bitmap_resource const *res = find_mcc_bitmap_resource(bitmap_data_ptr);
	if (!res) return 1.0f;
	return (res->hud_draw_scale > 0.0f) ? res->hud_draw_scale : 1.0f;
}

float mcc_content_get_ui_bitmap_scale(void const *bitmap_data_ptr)
{
	if (!g_mcc.active || !bitmap_data_ptr) return 1.0f;
	s_mcc_bitmap_resource const *res = find_mcc_bitmap_resource(bitmap_data_ptr);
	if (!res) return 1.0f;
	return (res->ui_draw_scale > 0.0f) ? res->ui_draw_scale : 1.0f;
}

/* port: lazily load all 25 real multiplayer map preview bitmaps from MCC mainmenu.map
 * (matg+0x178 -> ui_levels -> multiplayer_levels, stride 0xC64, bitmap_ref @ +0x04)
 * so Custom Game Map Select and Pregame Lobby show real MCC map artwork alongside Xbox maps. */
static void ensure_mcc_mp_previews_loaded(void)
{
	if (!g_mcc.active || g_mcc.mp_previews_loaded) return;
	g_mcc.mp_previews_loaded = true;

	if (g_mcc.ui_shared_raw.empty())
	{
		char path[600];
		_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\mainmenu.map", g_mcc.maps_dir);
		if (!decompress_mcc_map_file(path, g_mcc.ui_shared_raw))
		{
			port_log("mcc_content: could not load MCC mainmenu.map for map previews");
			return;
		}
	}

	std::vector<uint8_t> const &mm = g_mcc.ui_shared_raw;
	if (mm.size() < k_mcc_map_header_size) return;
	s_mcc_map_header const *mh = (s_mcc_map_header const *)mm.data();
	if (!range_in_bounds(mh->tags_offset, mh->tags_size, mm.size())) return;
	s_mcc_tags_header const *th = (s_mcc_tags_header const *)(mm.data() + mh->tags_offset);
	uint32_t vbase = (th->tag_groups_off >= 0x20u) ? (th->tag_groups_off - 0x20u) : 0u;
	uint32_t ti_off = mh->tags_offset + (th->tag_instances_off - vbase);
	if (!range_in_bounds(ti_off, th->tag_count * sizeof(s_mcc_tag_instance), mm.size())) return;
	s_mcc_tag_instance const *insts = (s_mcc_tag_instance const *)(mm.data() + ti_off);

	uint32_t glob_abs = th->game_globals_tag_index & 0xFFFFu;
	if (glob_abs >= th->tag_count || insts[glob_abs].address == 0) return;
	uint32_t glob_off = mh->tags_offset + insts[glob_abs].address;
	if (!range_in_bounds(glob_off + 0x178u, 8u, mm.size())) return;
	uint32_t uil_cnt = 0, uil_va = 0;
	memcpy(&uil_cnt, mm.data() + glob_off + 0x178u, 4);
	memcpy(&uil_va, mm.data() + glob_off + 0x17Cu, 4);
	if (uil_cnt == 0 || uil_va == 0) return;
	uint32_t uil_off = mh->tags_offset + uil_va;
	if (!range_in_bounds(uil_off, 24u, mm.size())) return;
	uint32_t mp_cnt = 0, mp_va = 0;
	memcpy(&mp_cnt, mm.data() + uil_off + 16u, 4);
	memcpy(&mp_va, mm.data() + uil_off + 20u, 4);
	if (mp_cnt == 0 || mp_cnt > 128u || mp_va == 0) return;
	uint32_t mp_base = mh->tags_offset + mp_va;
	uint32_t const k_mp_stride = 0xC64u;

	uint32_t loaded = 0;
	for (uint32_t i = 0; i < mp_cnt; i++)
	{
		uint32_t eo = mp_base + i * k_mp_stride;
		if (!range_in_bounds(eo, k_mp_stride, mm.size())) break;
		uint32_t bm_tag_idx = 0;
		memcpy(&bm_tag_idx, mm.data() + eo + 0x08u, 4);
		uint32_t bm_abs = bm_tag_idx & 0xFFFFu;
		if (bm_abs >= th->tag_count || insts[bm_abs].group_tag != BITMAP_GROUP_TAG || insts[bm_abs].address == 0) continue;

		/* Find scenario_file ASCII path ("scenarios\\...\\<stem>") inside entry */
		char const *chunk = (char const *)(mm.data() + eo);
		char const *scen_pos = NULL;
		for (uint32_t s = 0; s + 10u < k_mp_stride; s++)
		{
			if (memcmp(chunk + s, "scenarios\\", 10) == 0) { scen_pos = chunk + s; break; }
		}
		if (!scen_pos || !scen_pos[0]) continue;
		size_t max_len = (size_t)((chunk + k_mp_stride) - scen_pos);
		size_t slen = strnlen(scen_pos, max_len);
		if (slen == 0) continue;
		std::string full_scen(scen_pos, slen);
		size_t slash = full_scen.find_last_of("\\/");
		std::string stem = (slash != std::string::npos) ? full_scen.substr(slash + 1) : full_scen;
		for (char &ch : stem) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
		if (stem.empty()) continue;

		uint32_t bg_off = mh->tags_offset + insts[bm_abs].address;
		if (!range_in_bounds(bg_off + 0x44u, 8u, mm.size())) continue;
		uint32_t bcnt = 0, bva = 0;
		memcpy(&bcnt, mm.data() + bg_off + 0x44u, 4);
		memcpy(&bva, mm.data() + bg_off + 0x48u, 4);
		if (bcnt == 0 || bva == 0) continue;
		uint32_t bd_off = mh->tags_offset + bva;
		if (!range_in_bounds(bd_off, k_mcc_bitmap_data_size, mm.size())) continue;
		s_mcc_bitmap_data sbm = {};
		memcpy(&sbm, mm.data() + bd_off, sizeof(sbm));
		uint32_t tx_off = 0, tx_sz = 0;
		if (!mcc_select_bitmap_texture_lod(sbm.tex_offset, sbm.tex_comp_size, &tx_off, &tx_sz)) continue;

		bitmap_data &dbm = g_mcc.mp_preview_bitmaps[stem];
		memset(&dbm, 0, sizeof(dbm));
		memcpy(&dbm, &sbm, 0x1Cu);
		dbm.pixels_offset[0] = dbm.pixels_offset[1] = dbm.pixels_offset[2] = NONE;
		dbm.cache_block_index[0] = dbm.cache_block_index[1] = dbm.cache_block_index[2] = NONE;
		dbm.base_address = NULL;
		dbm.hardware_format = (void *)&k_mcc_dummy_hw_texture;
		dbm.hardware_format_lruv_age = LONG_MAX;
		dbm.tag_index = NONE;
		dbm.flags |= (word)(1u << _bitmap_cached_bit);
		dbm.flags &= (word)~(1u << _bitmap_swizzled_bit);

		s_mcc_bitmap_resource res = {};
		res.tex_offset = tx_off;
		res.tex_comp_size = tx_sz;
		res.width = sbm.width;
		res.height = sbm.height;
		res.format = sbm.format;
		res.mipmap_count = sbm.mipmap_count;
		res.hud_draw_scale = 1.0f;
		res.ui_draw_scale = (sbm.width > 300) ? 0.5f : 1.0f;
		g_mcc.preview_bitmap_resources[(uintptr_t)&dbm] = res;
		loaded++;
	}
	port_log("mcc_content: cached %u multiplayer map preview bitmaps from MCC mainmenu.map", loaded);
}

bitmap_data const *mcc_content_get_mp_map_preview_bitmap(int32_t map_id)
{
	if (!g_mcc.active) return NULL;
	s_mcc_mp_map_info const *info = mcc_content_find_mp_map_by_id(map_id);
	if (!info || !info->file_stem || !info->file_stem[0]) return NULL;
	ensure_mcc_mp_previews_loaded();
	std::string stem = info->file_stem;
	for (char &ch : stem) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
	auto it = g_mcc.mp_preview_bitmaps.find(stem);
	return (it != g_mcc.mp_preview_bitmaps.end()) ? &it->second : NULL;
}

bool mcc_content_read_textures_dat_zlib(uint32_t offset, uint32_t comp_size, void *out_buf, size_t out_cap, size_t *out_written)
{
	if (out_written) *out_written = 0;
	if (!g_mcc.active || g_mcc.textures_dat_handle == INVALID_HANDLE_VALUE || comp_size < 8 || comp_size > k_mcc_max_comp_read_size || !out_buf || out_cap == 0)
		return false;

	/* port: reuse thread-local scratch vectors to eliminate per-bitmap 256 KB heap allocations */
	static thread_local std::vector<uint8_t> tl_raw;
	static thread_local std::vector<uint8_t> tl_chunk_dec;
	if (tl_raw.size() < comp_size) tl_raw.resize(comp_size);
	EnterCriticalSection(&g_mcc.io_lock);
	OVERLAPPED ov = {};
	ov.Offset = offset;
	DWORD got = 0;
	BOOL ok = ReadFile(g_mcc.textures_dat_handle, tl_raw.data(), comp_size, &got, &ov);
	LeaveCriticalSection(&g_mcc.io_lock);
	if (!ok || got < 8) return false;

	uint32_t chunk_count = 0;
	size_t wdp_data_start = 0;
	if (mcc_wdp_validate_block_table(tl_raw.data(), (size_t)got, &chunk_count, &wdp_data_start))
	{
		size_t src_pos = wdp_data_start;
		size_t dst_pos = 0;
		if (tl_chunk_dec.size() < 262144) tl_chunk_dec.resize(262144);
		bool failed = false;
		for (uint32_t c = 0; c < chunk_count && dst_pos < out_cap; c++)
		{
			int32_t csz = 0;
			memcpy(&csz, tl_raw.data() + 4u + (size_t)c * 4u, 4);
			if (csz == 0) continue;
			if (csz < 0)
			{
				size_t raw_len = (size_t)(-(int64_t)csz);
				if (src_pos + raw_len > (size_t)got) { failed = true; break; }
				size_t cp = std::min<size_t>(raw_len, out_cap - dst_pos);
				memcpy((uint8_t *)out_buf + dst_pos, tl_raw.data() + src_pos, cp);
				src_pos += raw_len;
				dst_pos += cp;
			}
			else
			{
				size_t zlen = (size_t)csz;
				if (src_pos + zlen > (size_t)got) { failed = true; break; }
				uLongf dlen = (uLongf)tl_chunk_dec.size();
				int zres = uncompress(tl_chunk_dec.data(), &dlen, tl_raw.data() + src_pos, (uLong)zlen);
				if (zres == Z_BUF_ERROR)
				{
					uint64_t grown = std::max<uint64_t>((uint64_t)tl_chunk_dec.size() * 4ULL, (uint64_t)zlen * 16ULL + 262144ULL);
					if (grown > k_mcc_max_chunk_size) grown = k_mcc_max_chunk_size;
					tl_chunk_dec.resize((size_t)grown);
					dlen = (uLongf)tl_chunk_dec.size();
					zres = uncompress(tl_chunk_dec.data(), &dlen, tl_raw.data() + src_pos, (uLong)zlen);
				}
				src_pos += zlen;
				if (zres != Z_OK || dlen == 0) { failed = true; break; }
				size_t cp = std::min<size_t>((size_t)dlen, out_cap - dst_pos);
				memcpy((uint8_t *)out_buf + dst_pos, tl_chunk_dec.data(), cp);
				dst_pos += cp;
			}
		}
		if (failed || dst_pos == 0)
		{
			return false;
		}
		if (out_written) *out_written = dst_pos;
		return true;
	}

	/* Fallback: raw uncompressed payload */
	size_t n = std::min<size_t>(out_cap, (size_t)got);
	memcpy(out_buf, tl_raw.data(), n);
	if (out_written) *out_written = n;
	return true;
}

bool mcc_content_read_bitmap_pixels(void const *bitmap_data_ptr, void *out_buf, size_t out_cap, size_t *out_written)
{
	if (out_written) *out_written = 0;
	if (!g_mcc.active || !bitmap_data_ptr) return false;
	s_mcc_bitmap_resource const *res = find_mcc_bitmap_resource(bitmap_data_ptr);
	if (!res) return false;
	return mcc_content_read_textures_dat_zlib(res->tex_offset, res->tex_comp_size, out_buf, out_cap, out_written);
}

bool mcc_content_get_sound_chunk_info(long virtual_file_offset, s_mcc_sound_chunk_info *out_info)
{
	if (out_info) memset(out_info, 0, sizeof(*out_info));
	if (!g_mcc.active || !g_mcc.map_open || !out_info) return false;
	if (virtual_file_offset < 0x38000000L || virtual_file_offset >= 0x40000000L) return false;
	size_t chunk_idx = (size_t)((virtual_file_offset - 0x38000000L) / 512L);
	if (chunk_idx >= g_mcc.sound_chunks.size()) return false;
	s_mcc_sound_chunk_desc const &c = g_mcc.sound_chunks[chunk_idx];
	out_info->dat_offset = c.dat_offset;
	out_info->dat_size = c.dat_size;
	out_info->uncompressed_size = c.uncompressed_size;
	out_info->sample_rate_hz = c.sample_rate_hz;
	out_info->mcc_compression = c.mcc_compression;
	out_info->mcc_encoding = c.mcc_encoding;
	out_info->dat_file_id = c.dat_file_id;
	return true;
}

bool mcc_content_read_sound_dat(char const *lang_file, uint32_t offset, uint32_t size, void *out_buf, size_t *out_read)
{
	if (out_read) *out_read = 0;
	if (!g_mcc.active || !lang_file || !out_buf || size == 0 || size > k_mcc_max_comp_read_size) return false;
	if (strstr(lang_file, "..") != NULL || strchr(lang_file, '\\') != NULL || strchr(lang_file, '/') != NULL || strchr(lang_file, ':') != NULL)
		return false;
	size_t lf_len = strlen(lang_file);
	if (lf_len < 5 || _stricmp(lang_file + lf_len - 4, ".dat") != 0)
		return false;

	EnterCriticalSection(&g_mcc.io_lock);
	HANDLE h = INVALID_HANDLE_VALUE;
	auto it = g_mcc.sound_dat_handles.find(lang_file);
	if (it != g_mcc.sound_dat_handles.end())
	{
		h = it->second;
	}
	else
	{
		char full[600];
		_snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s", g_mcc.maps_dir, lang_file);
		h = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, NULL);
		g_mcc.sound_dat_handles[lang_file] = h;
	}
	if (h == INVALID_HANDLE_VALUE)
	{
		LeaveCriticalSection(&g_mcc.io_lock);
		return false;
	}
	OVERLAPPED ov = {};
	ov.Offset = offset;
	DWORD got = 0;
	BOOL ok = ReadFile(h, out_buf, size, &got, &ov);
	LeaveCriticalSection(&g_mcc.io_lock);
	if (out_read) *out_read = (size_t)got;
	return ok != FALSE && got > 0;
}

/* port: unified map source selector (Standard Xbox, MCC v13, Custom/Vista mods) */
static int g_oh2_map_source = k_oh2_map_source_standard;

int oh2_map_source_get(void)
{
	return g_oh2_map_source;
}

void oh2_map_source_set(int mode)
{
	if (mode < 0 || mode >= k_oh2_map_source_count) return;
	g_oh2_map_source = mode;
}

int oh2_map_source_cycle(int dir)
{
	int step = (dir >= 0) ? 1 : (k_oh2_map_source_count - 1);
	g_oh2_map_source = (g_oh2_map_source + step) % k_oh2_map_source_count;
	return g_oh2_map_source;
}

char const *oh2_map_source_label(int mode)
{
	switch (mode)
	{
	case k_oh2_map_source_mcc: return "MCC MAPS";
	case k_oh2_map_source_custom: return "CUSTOM MAPS";
	default: return "STANDARD MAPS";
	}
}

uint32_t mcc_content_remap_xbox_to_mcc_string_id(uint32_t xbox_sid)
{
	if (!g_mcc.active || !g_mcc.map_open || xbox_sid == 0) return xbox_sid;
	auto it = g_mcc.xbox_to_mcc_sid.find(xbox_sid);
	return (it != g_mcc.xbox_to_mcc_sid.end()) ? it->second : xbox_sid;
}

uint32_t mcc_content_remap_mcc_to_xbox_string_id(uint32_t mcc_sid)
{
	if (!g_mcc.active || !g_mcc.map_open || mcc_sid == 0) return mcc_sid;
	auto it = g_mcc.mcc_to_xbox_sid.find(mcc_sid);
	return (it != g_mcc.mcc_to_xbox_sid.end()) ? it->second : mcc_sid;
}

static s_mcc_mp_map_info const k_mcc_mp_catalog[] = {
	{ k_mcc_synthetic_map_id_base + 0,   1, "ascension",      "Ascension",      "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 1,   2, "backwash",       "Backwash",       "MCC Halo 2 Classic DLC map (Backwash)." },
	{ k_mcc_synthetic_map_id_base + 2,   3, "beavercreek",    "Beaver Creek",   "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 3,   4, "burial_mounds",  "Burial Mounds",  "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 4,   5, "coagulation",    "Coagulation",    "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 5,   6, "colossus",       "Colossus",       "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 6,   7, "containment",    "Containment",    "MCC Halo 2 Classic DLC map (Containment)." },
	{ k_mcc_synthetic_map_id_base + 7,   8, "cyclotron",      "Ivory Tower",    "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 8,   9, "deltatap",       "Sanctuary",      "MCC Halo 2 Classic DLC map (Sanctuary)." },
	{ k_mcc_synthetic_map_id_base + 9,  10, "derelict",       "Desolation",     "MCC Halo 2 Classic Blastacular DLC map." },
	{ k_mcc_synthetic_map_id_base + 10, 11, "dune",           "Relic",          "MCC Halo 2 Classic DLC map (Relic)." },
	{ k_mcc_synthetic_map_id_base + 11, 12, "elongation",     "Elongation",     "MCC Halo 2 Classic DLC map (Elongation)." },
	{ k_mcc_synthetic_map_id_base + 12, 13, "foundation",     "Foundation",     "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 13, 14, "gemini",         "Gemini",         "MCC Halo 2 Classic DLC map (Gemini)." },
	{ k_mcc_synthetic_map_id_base + 14, 15, "headlong",       "Headlong",       "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 15, 16, "highplains",     "Tombstone",      "MCC Halo 2 Classic Blastacular DLC map." },
	{ k_mcc_synthetic_map_id_base + 16, 17, "lockout",        "Lockout",        "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 17, 18, "midship",        "Midship",        "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 18, 19, "needle",         "Uplift",         "MCC Halo 2 Classic PC Vista map (Uplift)." },
	{ k_mcc_synthetic_map_id_base + 19, 20, "street_sweeper", "District",       "MCC Halo 2 Classic PC Vista map (District)." },
	{ k_mcc_synthetic_map_id_base + 21, 21, "triplicate",     "Terminal",       "MCC Halo 2 Classic DLC map (Terminal)." },
	{ k_mcc_synthetic_map_id_base + 22, 22, "turf",           "Turf",           "MCC Halo 2 Classic DLC map (Turf)." },
	{ k_mcc_synthetic_map_id_base + 23, 24, "warlock",        "Warlock",        "MCC Halo 2 Classic DLC map (Warlock)." },
	{ k_mcc_synthetic_map_id_base + 24, 25, "waterworks",     "Waterworks",     "MCC Halo 2 Classic multiplayer map." },
	{ k_mcc_synthetic_map_id_base + 25, 26, "zanzibar",       "Zanzibar",       "MCC Halo 2 Classic multiplayer map." },
};

int mcc_content_get_mp_maps(s_mcc_mp_map_info const **out_entries, int max_entries)
{
	if (!g_mcc.active || !g_mcc.maps_dir[0]) return 0;
	int found = 0;
	size_t const n = sizeof(k_mcc_mp_catalog) / sizeof(k_mcc_mp_catalog[0]);
	for (size_t i = 0; i < n; i++)
	{
		if (!mcc_content_has_map(k_mcc_mp_catalog[i].file_stem)) continue;
		if (out_entries && found < max_entries)
			out_entries[found] = &k_mcc_mp_catalog[i];
		found++;
	}
	return found;
}

s_mcc_mp_map_info const *mcc_content_find_mp_map_by_id(int32_t map_id)
{
	size_t const n = sizeof(k_mcc_mp_catalog) / sizeof(k_mcc_mp_catalog[0]);
	for (size_t i = 0; i < n; i++)
	{
		if (k_mcc_mp_catalog[i].synthetic_map_id == map_id)
			return &k_mcc_mp_catalog[i];
	}
	return NULL;
}
