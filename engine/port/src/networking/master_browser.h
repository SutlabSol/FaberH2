#ifndef __OPENH2_MASTER_BROWSER_H__
#define __OPENH2_MASTER_BROWSER_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

enum
{
	k_openh2_game_id_opence = 1,
	k_openh2_game_id_openh2 = 2,
	k_openh2_game_id_openh3 = 3,

	k_openh2_master_protocol = 1,
	k_openh2_network_version = 1002,

	k_listing_flag_open = 1,
	k_listing_flag_in_progress = 2,
	k_listing_flag_teams = 4,
	k_listing_flag_closed = 8,
	k_listing_flag_password = 16,
	k_listing_flag_dedicated = 32
};

struct oh2_listing_info
{
	uint16_t network_version;
	uint8_t flags;
	uint32_t sequence;
	uint32_t unix_time;
	uint8_t host_pub[32];
	uint8_t token[16];
	uint8_t players;
	uint8_t max_players;
	uint8_t engine;
	std::string name;
	std::string map;
	std::string gametype;
	uint8_t kind;
	bool is_dedicated;
};

struct oh2_server_entry
{
	std::string id;
	std::string name;
	std::string map;
	std::string gametype;
	std::string variant;
	std::string address;
	std::string region;
	std::string publisher_name;
	std::string host_key_id;
	int game_id;
	int players;
	int max_players;
	bool dedicated;
	bool reachable;
	bool in_progress;
	bool password;
};

struct oh2_browser_stats
{
	int accepted;
	int rejected_p2p;
	int rejected_wrong_game;
	int rejected_bad_sig;
	bool master_sig_verified;
	std::string master_key_id;
	std::string error;
};

struct oh2_join_result
{
	bool ok;
	int rtt_ms;
	uint16_t game_port;
	std::string map;
	std::string variant;
	std::string server_name;
	std::string host_key_id;
	int players;
	int max_players;
	bool native_tu15;
	uint8_t session_id[8];
	uint8_t session_key[16];
	std::string error;
};

/* Binary "HL" listing codec matching OpenCommunityEdition/opence-master-server */
std::vector<uint8_t> oh2_listing_make(
	uint8_t const host_seed32[32],
	uint16_t network_version,
	uint8_t flags,
	uint32_t sequence,
	uint32_t unix_time,
	uint8_t const token16[16],
	uint8_t players,
	uint8_t max_players,
	uint8_t engine,
	char const *name,
	char const *map,
	char const *gametype,
	uint8_t kind);

bool oh2_listing_parse_and_verify(uint8_t const *bytes, size_t len, oh2_listing_info *out);

/* Dedicated server runtime */
bool oh2_dedicated_start(void);
void oh2_dedicated_tick(void);
void oh2_dedicated_shutdown(void);

/* Native Halo 2 TU1.5 session host/join bridge & listen-host */
bool oh2_native_session_host_start(char const *map_name, char const *variant_name, char const *server_name);
bool oh2_native_session_get_info(uint8_t out_sid[8], uint8_t out_skey[16], uint16_t *out_game_port);
bool oh2_native_session_join(char const *host_ipv4, uint16_t game_port, uint8_t const sid[8], uint8_t const skey[16], char const *server_name);
bool oh2_listen_host_start(char const *map_name, char const *variant_name, char const *server_name);
void oh2_listen_host_stop(void);
bool oh2_listen_host_is_active(void);
void oh2_listen_host_tick(void);
uint16_t oh2_net_get_effective_master_version(void);

/* Dedicated-only server browser (game_id=2, strictly rejects all P2P listings) */
bool oh2_browser_fetch_servers(
	char const *master_url,
	char const *pinned_master_key,
	std::vector<oh2_server_entry> *out_servers,
	oh2_browser_stats *out_stats);

/* Direct UDP ping + Ed25519-verified join handshake */
bool oh2_client_connect_udp(char const *address_port, char const *player_name, oh2_join_result *out, char const *expected_host_key_id = nullptr);

/* Shared overlay primitives (reuses the 5x7 font atlas across F2 browser & F10 options) */
void oh2_overlay_draw_rect(float vw, float vh, float x, float y, float w, float h, float r, float g, float b, float a);
void oh2_overlay_draw_text(float vw, float vh, float x, float y, float scale, char const *text, float r, float g, float b, float a);

/* In-game Vulkan unified 6-tab server browser & service record overlay */
void oh2_browser_set_visible(bool visible);
void oh2_browser_open_mode(int mode); /* 0 = Server Browser (ALL), 1 = Matchmaking, 2 = Service Record */
bool oh2_browser_is_visible(void);
bool oh2_browser_on_key(int vk_code);
void oh2_browser_render_overlay(float viewport_w, float viewport_h);

/* Halo 2 Live World Population Map overlay */
struct oh2_pop_dot
{
	float lat;
	float lon;
	int count;
};
bool oh2_parse_population_json(std::string const &json, int *out_total, std::vector<oh2_pop_dot> *out_dots);
void oh2_ui_set_mp_menu_active(bool active);
void oh2_mp_and_map_render_overlays(float viewport_w, float viewport_h);

#endif // __OPENH2_MASTER_BROWSER_H__
