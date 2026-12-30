#ifndef __OPENH2_MP_SYNC_H__
#define __OPENH2_MP_SYNC_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>

/* Versioned binary UDP multiplayer state-sync protocol ("OH2S").
 * Enforces explicit protocol version and strict payload bounds checks.
 */
enum
{
	k_mp_sync_proto_version      = 1,
	k_mp_sync_max_players        = 16,
	k_mp_sync_max_peers_per_ip   = 4,
	k_mp_sync_join_token_ttl_ms  = 15000,
	k_mp_sync_name_len           = 16,
	k_mp_sync_peer_timeout_ms    = 10000,
	k_mp_sync_snapshot_hz        = 30,

	k_mp_pkt_player_input   = 0x10,
	k_mp_pkt_world_snapshot = 0x11,
	k_mp_pkt_hit_event      = 0x12,
	k_mp_pkt_kill_event     = 0x13,
	k_mp_pkt_disconnect     = 0x14,
	k_mp_pkt_keepalive      = 0x15,
	k_mp_pkt_text_chat      = 0x16, /* port: halo07 native in-game text chat */
	k_mp_pkt_join_auth      = 0x17, /* port: v0.64.3 authenticated OH2S join token */

	k_mp_text_chat_max_len      = 128,
	k_mp_chat_window_ms         = 3000,
	k_mp_chat_max_in_window     = 4,
	k_mp_chat_channel_all       = 0,
	k_mp_chat_channel_team      = 1,
	k_mp_chat_channel_sys       = 2
};

enum
{
	k_mp_action_fire   = (1u << 0),
	k_mp_action_jump   = (1u << 1),
	k_mp_action_crouch = (1u << 2),
	k_mp_action_reload = (1u << 3),
	k_mp_action_melee  = (1u << 4),
	k_mp_action_alive  = (1u << 5)
};

#pragma pack(push, 1)

struct oh2_mp_packet_header
{
	char     magic[4];    /* "OH2S" */
	uint8_t  version;     /* k_mp_sync_proto_version */
	uint8_t  type;        /* k_mp_pkt_* */
	uint16_t payload_len; /* bytes immediately following header */
	uint32_t seq;         /* monotonic sequence or server tick */
};
static_assert(sizeof(oh2_mp_packet_header) == 12, "oh2_mp_packet_header must be 12 bytes");

struct oh2_mp_player_state
{
	uint32_t peer_id;
	char     name[k_mp_sync_name_len];
	uint8_t  team;
	uint8_t  action_bits;
	uint16_t weapon_id;
	float    pos[3];
	float    vel[3];
	float    yaw;
	float    pitch;
	float    health;
	float    shield;
	uint16_t kills;
	uint16_t deaths;
};
static_assert(sizeof(oh2_mp_player_state) == 68, "oh2_mp_player_state must be 68 bytes");

struct oh2_mp_hit_event
{
	uint32_t attacker_id;
	uint32_t victim_id;
	float    damage;
	uint16_t weapon_id;
	uint16_t pad;
};
static_assert(sizeof(oh2_mp_hit_event) == 16, "oh2_mp_hit_event must be 16 bytes");

struct oh2_mp_kill_event
{
	uint32_t killer_id;
	uint32_t victim_id;
	uint16_t weapon_id;
	uint16_t killer_kills;
	uint16_t victim_deaths;
	uint16_t pad;
};
static_assert(sizeof(oh2_mp_kill_event) == 16, "oh2_mp_kill_event must be 16 bytes");

/* port: halo07 s_network_message_text_chat payload model */
struct oh2_mp_text_chat_event
{
	uint32_t session_id;
	uint32_t routed_players_mask;
	uint32_t source_peer_id;
	uint8_t  channel;
	uint8_t  source_is_server;
	uint8_t  team;
	uint8_t  text_len;
	char     sender_name[k_mp_sync_name_len];
	char     text[k_mp_text_chat_max_len + 1];
};
static_assert(sizeof(oh2_mp_text_chat_event) == 161, "oh2_mp_text_chat_event must be 161 bytes");

struct oh2_mp_join_auth
{
	uint32_t peer_id;
	uint64_t join_token;
};
static_assert(sizeof(oh2_mp_join_auth) == 12, "oh2_mp_join_auth must be 12 bytes");

#pragma pack(pop)

struct oh2_mp_sync_stats
{
	uint32_t packets_sent;
	uint32_t packets_recv;
	uint32_t packets_rejected;
	uint32_t remote_player_count;
	uint32_t active_peers;
	uint32_t last_server_tick;
};

/* ---------- Pure codec helpers (asset-free, also used by openh2_tests) */
bool oh2_mp_encode_player_input(uint32_t seq, oh2_mp_player_state const *state, std::vector<uint8_t> *out);
bool oh2_mp_decode_player_input(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_player_state *out_state);

bool oh2_mp_encode_snapshot(uint32_t server_tick, oh2_mp_player_state const *players, uint8_t count, std::vector<uint8_t> *out);
bool oh2_mp_decode_snapshot(uint8_t const *buf, size_t len, uint32_t *out_tick, std::vector<oh2_mp_player_state> *out_players);

bool oh2_mp_encode_hit_event(uint32_t seq, oh2_mp_hit_event const *ev, std::vector<uint8_t> *out);
bool oh2_mp_decode_hit_event(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_hit_event *out_ev);

bool oh2_mp_encode_kill_event(uint32_t seq, oh2_mp_kill_event const *ev, std::vector<uint8_t> *out);
bool oh2_mp_decode_kill_event(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_kill_event *out_ev);

bool oh2_mp_encode_text_chat(uint32_t seq, oh2_mp_text_chat_event const *ev, std::vector<uint8_t> *out);
bool oh2_mp_decode_text_chat(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_text_chat_event *out_ev);

bool oh2_mp_encode_join_auth(uint32_t seq, oh2_mp_join_auth const *auth, std::vector<uint8_t> *out);
bool oh2_mp_decode_join_auth(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_join_auth *out_auth);

bool oh2_mp_validate_hit_event(
	oh2_mp_player_state const *attacker,
	oh2_mp_player_state const *victim,
	oh2_mp_hit_event const *ev,
	uint32_t ms_since_last_hit,
	float *out_clamped_damage);

bool oh2_mp_validate_movement_delta(
	oh2_mp_player_state const *prev_st,
	oh2_mp_player_state const *next_st,
	uint32_t dt_ms,
	uint32_t ms_since_last_teleport,
	bool *out_was_teleport);

bool oh2_mp_encode_simple(uint8_t type, uint32_t seq, uint32_t peer_id, std::vector<uint8_t> *out);
bool oh2_mp_is_sync_packet(uint8_t const *buf, size_t len);

/* ---------- Dedicated server integration (reuses master_browser UDP socket) */
void oh2_mp_server_reset(void);
void oh2_mp_server_set_require_join_token(bool require);
uint64_t oh2_mp_server_issue_join_token(uint32_t ipv4_net, uint32_t ttl_ms = k_mp_sync_join_token_ttl_ms);
void oh2_mp_server_handle_packet(uintptr_t udp_sock, void const *from_sockaddr, int from_len, uint8_t const *buf, int len);
void oh2_mp_server_tick(uintptr_t udp_sock);
int  oh2_mp_server_peer_count(void);
void oh2_mp_server_get_stats(oh2_mp_sync_stats *out);
void oh2_mp_server_shutdown(void);

/* ---------- Client session lifecycle */
bool oh2_mp_client_start(char const *address_port, char const *player_name, uint64_t join_token = 0);
void oh2_mp_client_tick(void);
void oh2_mp_client_shutdown(void);
bool oh2_mp_client_is_active(void);
void oh2_mp_client_get_stats(oh2_mp_sync_stats *out);
void oh2_mp_client_get_remote_players(std::vector<oh2_mp_player_state> *out);
bool oh2_mp_client_send_chat(uint8_t channel, char const *text);
void oh2_mp_client_get_chat_messages(std::vector<oh2_mp_text_chat_event> *out);

#endif // __OPENH2_MP_SYNC_H__
