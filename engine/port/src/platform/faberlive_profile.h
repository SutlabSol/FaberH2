#ifndef __FABERLIVE_PROFILE_H__
#define __FABERLIVE_PROFILE_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>

struct s_oh2_faberlive_profile
{
	bool has_gamertag;
	bool has_emblem;
	bool has_armor;
	char gamertag[32];
	char clan_tag[16];
	int fg_emblem;
	int bg_emblem;
	bool secondary_layer;
	int primary_color;
	int secondary_color;
	int background_color;
	int nameplate;
	bool nameplate_display;
	int nameplate_corner;
	int tour;
	int rank;
	int armor_species; /* 0 = spartan (masterchief), 1 = elite (dervish) */
	int armor_primary_color;
	int armor_secondary_color;
};

/* Pure parser for FaberOnline cosmetics.txt (unit-testable without game engine). */
bool oh2_faberlive_parse_cosmetics_text(char const *text, s_oh2_faberlive_profile *out_profile);

/* Reads HALO_FABER_GAMERTAG (fallback_name if unset) and HALO_FABER_COSMETICS_FILE
 * (or %HALO_FABER_COSMETICS_DIR%\cosmetics.txt). Returns true if any FaberLive field was loaded. */
bool oh2_faberlive_load_from_env(char const *fallback_name, s_oh2_faberlive_profile *out_profile);

/* Maps FaberLive species (0=spartan, 1=elite) to Halo 2 UI character type (0=masterchief, 1=dervish). */
int oh2_faberlive_map_character_type(int armor_species);

/* Zlib-backed PNG decoder (8-bit RGB/RGBA, non-interlaced, filters 0..4) -> RGBA8. */
bool oh2_faberlive_decode_png_rgba(
	uint8_t const *png_bytes,
	size_t png_len,
	int *out_w,
	int *out_h,
	std::vector<uint8_t> *out_rgba);

/* Animated nameplate predicate matching FaberCE / FaberH3. */
bool oh2_faberlive_nameplate_is_animated(int np_id);

/* Procedural 64x64 RGBA8 metallic MCC Rank Shield matching FaberH3 / FaberCE. */
void oh2_faberlive_generate_rank_shield_rgba(int tour, int rank, uint8_t out_rgba[64 * 64 * 4]);

/* Exact FaberLive 64x64 RGBA8 emblem compositor matching FaberOnline fs_cosmetics.c. */
bool oh2_faberlive_composite_emblem_rgba(
	s_oh2_faberlive_profile const *prof,
	uint8_t const *fg_rgba,
	int fg_w,
	int fg_h,
	uint8_t const *bg_rgba,
	int bg_w,
	int bg_h,
	uint8_t out_rgba[64 * 64 * 4]);

/* FaberLive online/offline session state (shared between UI, telemetry, and rasterizer). */
bool oh2_faberlive_has_account(void);
bool oh2_faberlive_is_connected(void);
void oh2_faberlive_set_connected(bool connected);
bool oh2_faberlive_is_offline_mode(void);
s_oh2_faberlive_profile const *oh2_faberlive_get_cached_profile(void);

/* Main Menu active flag for the top-right Halo 2 profile card. */
void oh2_ui_set_main_menu_active(bool active);
bool oh2_ui_is_main_menu_active(void);

#ifndef OPENH2_UNIT_TEST
/* Creates or updates the matching local s_player_profile from FaberLive env/cosmetics once per session.
 * No-op when --xbox-authentic is enabled. */
void oh2_faberlive_sync_profile_once(void);
long oh2_faberlive_get_synced_profile_index(void);
long oh2_faberlive_ensure_valid_profile_index(void);
bool oh2_faberlive_is_synced_profile_name(wchar_t const *name);

/* Loads emblems_fg_atlas.png & emblems_bg_atlas.png from FaberOnline cache/env and composites once. */
bool oh2_faberlive_load_emblem_rgba(uint8_t out_rgba[64 * 64 * 4]);

/* Loads np_%02d.png from FaberOnline cosmetics cache/env into RGBA8. */
bool oh2_faberlive_load_nameplate_rgba(int np_id, int *out_w, int *out_h, std::vector<uint8_t> *out_rgba);
#endif

#endif // __FABERLIVE_PROFILE_H__
