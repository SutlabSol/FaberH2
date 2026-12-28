#ifndef __FABERLIVE_PROFILE_H__
#define __FABERLIVE_PROFILE_H__
#pragma once

#include <stddef.h>

struct s_oh2_faberlive_profile
{
	bool has_gamertag;
	bool has_emblem;
	bool has_armor;
	char gamertag[32];
	int fg_emblem;
	int bg_emblem;
	bool secondary_layer;
	int primary_color;
	int secondary_color;
	int background_color;
	int nameplate;
	int armor_species; /* 0 = spartan, 1 = elite */
	int armor_primary_color;
	int armor_secondary_color;
};

/* Pure parser for FaberOnline cosmetics.txt (unit-testable without game engine). */
bool oh2_faberlive_parse_cosmetics_text(char const *text, s_oh2_faberlive_profile *out_profile);

/* Reads HALO_FABER_GAMERTAG (fallback_name if unset) and HALO_FABER_COSMETICS_FILE
 * (or %HALO_FABER_COSMETICS_DIR%\cosmetics.txt). Returns true if any FaberLive field was loaded. */
bool oh2_faberlive_load_from_env(char const *fallback_name, s_oh2_faberlive_profile *out_profile);

#ifndef OPENH2_UNIT_TEST
/* Creates or updates the matching local s_player_profile from FaberLive env/cosmetics once per session.
 * No-op when --xbox-authentic is enabled. */
void oh2_faberlive_sync_profile_once(void);
#endif

#endif // __FABERLIVE_PROFILE_H__
