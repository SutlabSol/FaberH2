#ifndef __OPENH2_HALOSTATS_TELEMETRY_H__
#define __OPENH2_HALOSTATS_TELEMETRY_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

/* Halo 2 achievement & telemetry event dispatcher modeled on halo07's achievement_events.h.
 * Maps real gameplay events to halostats.cc faberh2 1,000G achievement keys, persists locally
 * to <user_dir>/h2_telemetry.json, and asynchronously posts to HALO_FABER_API_URL (/api/game_hubs)
 * when configured (graceful offline no-op when absent or in unit tests).
 */

void oh2_telemetry_init(char const *user_dir, char const *api_url, char const *player_name);
void oh2_telemetry_shutdown(void);
void oh2_telemetry_reset(void);

/* Map Halo 2 scenario name (e.g. "01b_spacestation") to halostats.cc key (e.g. "h2_cairo").
 * Returns NULL for non-campaign maps.
 */
char const *oh2_telemetry_campaign_key_from_map(char const *map_name);

/* Gameplay event hooks modeled on OpenCommunityEdition/halo2 halo07 achievement_events */
void oh2_achievement_event_campaign_level_complete(char const *map_name, int difficulty, uint32_t duration_seconds, bool laso_active);
void oh2_achievement_event_weapon_picked_up(char const *weapon_tag_name);
void oh2_achievement_event_multiplayer_kill(char const *weapon_tag_name, bool dual_wielding, bool is_bxr_combo);
void oh2_achievement_event_medal_received(char const *medal_key);
void oh2_achievement_event_multiplayer_match_complete(bool won, int kills, int deaths, int assists);

/* Queries & persistence (asset-free testable) */
bool oh2_telemetry_has_achievement(char const *key);
int  oh2_telemetry_get_unlocked_count(void);
int  oh2_telemetry_get_mp_wins(void);
int  oh2_telemetry_get_dual_wield_kills(void);
int  oh2_telemetry_get_total_kills(void);
int  oh2_telemetry_get_total_deaths(void);
int  oh2_telemetry_get_total_assists(void);
std::string oh2_telemetry_build_json(void);
bool oh2_telemetry_save_file(char const *path);
bool oh2_telemetry_load_file(char const *path);

/* Asynchronous HTTP push to halostats.cc /api/game_hubs (no-op in OPENH2_UNIT_TEST or offline) */
void oh2_telemetry_flush_async(void);

#endif // __OPENH2_HALOSTATS_TELEMETRY_H__
