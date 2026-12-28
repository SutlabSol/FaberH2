#ifndef __OPENH2_CUSTOM_MAP_MANAGER_H__
#define __OPENH2_CUSTOM_MAP_MANAGER_H__
#pragma once

#include <stdint.h>
#include <vector>

/* Custom map discovery & asynchronous header/hash validation modeled on
 * OpenCommunityEdition/halo2 halo07's c_map_manager / c_map_repository.
 * Scans <user_dir>/custom_maps and <game_dir>/maps for valid Halo 2 .map files
 * (Xbox v8, Vista v11, MCC v13) without blocking the game loop.
 */

struct oh2_custom_map_entry
{
	char     name[64];
	char     build_number[32];
	char     full_path[512];
	int32_t  engine_version;
	int16_t  scenario_type;
	uint64_t file_size;
	uint32_t header_checksum;
	uint64_t content_fnv1a;
	bool     valid;
	bool     hash_ready;
};

/* Validates a single .map file header ('head'/'foot', version 8/11/13). Pure & asset-free. */
bool oh2_custom_map_validate_file(char const *path, oh2_custom_map_entry *out_entry);

/* Manager lifecycle */
void oh2_custom_map_manager_init(char const *user_dir, char const *game_dir);
void oh2_custom_map_manager_shutdown(void);

/* Async background scan & FNV-1a hashing */
void oh2_custom_map_manager_start_synchronize(void);
bool oh2_custom_map_manager_is_synchronizing(void);
void oh2_custom_map_manager_wait_idle(void);

/* Thread-safe queries */
void oh2_custom_map_manager_list_entries(std::vector<oh2_custom_map_entry> *out);
bool oh2_custom_map_manager_find_by_name(char const *scenario_name, oh2_custom_map_entry *out);

#endif // __OPENH2_CUSTOM_MAP_MANAGER_H__
