#ifndef __OPENH2_ARES_LIVE_CLIENT_H__
#define __OPENH2_ARES_LIVE_CLIENT_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

struct port_config;

/* Exact wire-format constants matching Blam-Network/api (src/ares_live) */
enum
{
	k_ares_default_port = 5088,
	k_ares_host_peer_id_len = 128,
	k_ares_max_search_results = 50,
	k_ares_max_result_properties = 3,
	k_ares_max_result_contexts = 2,
	k_ares_max_stats_xuids = 16,
	k_ares_max_stats_specs = 4,
	k_ares_max_stats_columns = 64,
	k_ares_max_stats_leaderboards = 4,
	k_ares_max_stats_rows = 16,
	k_ares_max_stats_per_row = 32,
	k_ares_max_stats_writes = 4,
	k_ares_max_stats_write_props = 16
};

/* SessionFlagsSchema bitfield (little-endian uint16_t) */
enum
{
	k_ares_flag_create_as_host               = (1u << 0),
	k_ares_flag_uses_presence                = (1u << 1),
	k_ares_flag_uses_stats                   = (1u << 2),
	k_ares_flag_uses_matchmaking             = (1u << 3),
	k_ares_flag_uses_arbitration             = (1u << 4),
	k_ares_flag_multiplayer                  = (1u << 5),
	k_ares_flag_invites_disabled             = (1u << 6),
	k_ares_flag_join_via_presence_disabled   = (1u << 7),
	k_ares_flag_join_in_progress_disabled    = (1u << 8),
	k_ares_flag_join_via_presence_friends    = (1u << 9)
};

/* e_online_data_type */
enum
{
	k_ares_data_context   = 0,
	k_ares_data_integer   = 1,
	k_ares_data_qword     = 2,
	k_ares_data_double    = 3,
	k_ares_data_unicode   = 4,
	k_ares_data_float     = 5,
	k_ares_data_binary    = 6,
	k_ares_data_date_time = 7,
	k_ares_data_null      = 255
};

#pragma pack(push, 1)

struct oh2_ares_session_id
{
	uint8_t data[8];
};
static_assert(sizeof(oh2_ares_session_id) == 8, "oh2_ares_session_id must be 8 bytes");

struct oh2_ares_session_key
{
	uint8_t data[16];
};
static_assert(sizeof(oh2_ares_session_key) == 16, "oh2_ares_session_key must be 16 bytes");

struct oh2_ares_secure_address
{
	uint8_t data[320];
};
static_assert(sizeof(oh2_ares_secure_address) == 320, "oh2_ares_secure_address must be 320 bytes");

struct oh2_ares_session_desc
{
	oh2_ares_session_id id;
	oh2_ares_secure_address host_address;
	oh2_ares_session_key key;
};
static_assert(sizeof(oh2_ares_session_desc) == 344, "oh2_ares_session_desc must be 344 bytes");

struct oh2_ares_online_data
{
	uint8_t type;
	uint8_t pad[7];
	uint8_t data[16];
};
static_assert(sizeof(oh2_ares_online_data) == 24, "oh2_ares_online_data must be 24 bytes");

struct oh2_ares_online_property
{
	uint32_t id;
	uint8_t pad[4];
	oh2_ares_online_data value;
};
static_assert(sizeof(oh2_ares_online_property) == 32, "oh2_ares_online_property must be 32 bytes");

struct oh2_ares_online_context
{
	uint32_t id;
	uint32_t value;
};
static_assert(sizeof(oh2_ares_online_context) == 8, "oh2_ares_online_context must be 8 bytes");

struct oh2_ares_search_result
{
	uint16_t session_name[32];
	oh2_ares_session_desc description;
	uint32_t open_public_slots;
	uint32_t open_private_slots;
	uint32_t filled_public_slots;
	uint32_t filled_private_slots;
	uint32_t property_count;
	uint8_t pad0[4];
	oh2_ares_online_property properties[k_ares_max_result_properties];
	uint32_t context_count;
	oh2_ares_online_context contexts[k_ares_max_result_contexts];
	uint8_t pad1[4];
};
static_assert(sizeof(oh2_ares_search_result) == 552, "oh2_ares_search_result must be 552 bytes");

struct oh2_blf_xscc
{
	oh2_ares_secure_address secure_address;
	uint16_t flags;
	uint32_t max_public_slots;
	uint32_t max_private_slots;
	uint64_t user_xuid;
	uint8_t host_ice_enabled;
	char host_peer_id[k_ares_host_peer_id_len];
};
static_assert(sizeof(oh2_blf_xscc) == 467, "oh2_blf_xscc must be 467 bytes");

struct oh2_blf_xscr
{
	oh2_ares_session_desc description;
	uint64_t nonce;
};
static_assert(sizeof(oh2_blf_xscr) == 352, "oh2_blf_xscr must be 352 bytes");

struct oh2_blf_xscm
{
	oh2_ares_session_id identifier;
	uint16_t flags;
	uint32_t max_public_slots;
	uint32_t max_private_slots;
};
static_assert(sizeof(oh2_blf_xscm) == 18, "oh2_blf_xscm must be 18 bytes");

struct oh2_blf_xsdl
{
	oh2_ares_session_id session_id;
};
static_assert(sizeof(oh2_blf_xsdl) == 8, "oh2_blf_xsdl must be 8 bytes");

struct oh2_blf_xsse
{
	oh2_ares_session_id session_id;
};
static_assert(sizeof(oh2_blf_xsse) == 8, "oh2_blf_xsse must be 8 bytes");

struct oh2_blf_xsgi
{
	oh2_ares_session_id session_id;
};
static_assert(sizeof(oh2_blf_xsgi) == 8, "oh2_blf_xsgi must be 8 bytes");

struct oh2_blf_xsir
{
	oh2_ares_secure_address secure_address;
	oh2_ares_session_key session_key;
	uint32_t usable_address;
};
static_assert(sizeof(oh2_blf_xsir) == 340, "oh2_blf_xsir must be 340 bytes");

struct oh2_blf_xsmh
{
	oh2_ares_session_id session_id;
	oh2_ares_secure_address secure_address;
	uint8_t host_ice_enabled;
	char host_peer_id[k_ares_host_peer_id_len];
};
static_assert(sizeof(oh2_blf_xsmh) == 457, "oh2_blf_xsmh must be 457 bytes");

struct oh2_blf_xsmr
{
	oh2_ares_session_desc description;
	uint64_t nonce;
};
static_assert(sizeof(oh2_blf_xsmr) == 352, "oh2_blf_xsmr must be 352 bytes");

struct oh2_blf_xssr
{
	uint32_t result_count;
	oh2_ares_search_result results[k_ares_max_search_results];
};
static_assert(sizeof(oh2_blf_xssr) == 27604, "oh2_blf_xssr must be 27604 bytes");

struct oh2_ares_stats_spec
{
	uint32_t view_id;
	uint32_t num_column_ids;
	uint16_t column_ids[k_ares_max_stats_columns];
};

struct oh2_blf_xsqq
{
	uint32_t xuid_count;
	uint64_t xuids[k_ares_max_stats_xuids];
	uint32_t spec_count;
	oh2_ares_stats_spec specs[k_ares_max_stats_specs];
};
static_assert(sizeof(oh2_blf_xsqq) == 680, "oh2_blf_xsqq must be 680 bytes");

struct oh2_ares_stats_row
{
	uint64_t xuid;
	char gamertag[16];
	uint32_t stat_count;
	uint8_t pad[4];
	oh2_ares_online_property stats[k_ares_max_stats_per_row];
};

struct oh2_ares_stats_leaderboard
{
	uint32_t leaderboard_id;
	uint32_t row_count;
	oh2_ares_stats_row rows[k_ares_max_stats_rows];
};

struct oh2_blf_xsqr
{
	uint32_t leaderboard_count;
	uint8_t pad[4];
	oh2_ares_stats_leaderboard leaderboards[k_ares_max_stats_leaderboards];
};
static_assert(sizeof(oh2_blf_xsqr) == 67624, "oh2_blf_xsqr must be 67624 bytes");

struct oh2_ares_stats_write_lb
{
	uint32_t leaderboard_id;
	uint32_t property_count;
	oh2_ares_online_property properties[k_ares_max_stats_write_props];
};

struct oh2_blf_xswq
{
	oh2_ares_session_id session_id;
	uint64_t xuid;
	uint32_t write_count;
	oh2_ares_stats_write_lb writes[k_ares_max_stats_writes];
};
static_assert(sizeof(oh2_blf_xswq) == 2100, "oh2_blf_xswq must be 2100 bytes");

#pragma pack(pop)

/* Helper: format session id as "XXXXXXXX:XXXXXXXX" */
std::string oh2_ares_format_session_id(oh2_ares_session_id const &id);

/* Helper: encode/decode OpenH2 address + map/variant/name inside opaque 320-byte secure_address */
void oh2_ares_encode_secure_address(
	oh2_ares_secure_address *out_addr,
	char const *ipv4_str,
	uint16_t game_port,
	char const *map_name,
	char const *variant_name,
	char const *server_name);

bool oh2_ares_decode_secure_address(
	oh2_ares_secure_address const &addr,
	std::string *out_ipv4,
	uint16_t *out_game_port,
	std::string *out_map,
	std::string *out_variant,
	std::string *out_server_name);

/* Optional native Halo 2 TU1.5 session descriptor packed into OH2A bytes [238..267] */
void oh2_ares_encode_native_session_meta(
	oh2_ares_secure_address *io_addr,
	uint8_t const sid[8],
	uint8_t const skey[16],
	uint16_t tu15_game_port);

bool oh2_ares_decode_native_session_meta(
	oh2_ares_secure_address const &addr,
	uint8_t out_sid[8],
	uint8_t out_skey[16],
	uint16_t *out_tu15_game_port);

/* Pure RFC 5389 STUN Binding codec & NAT traversal helpers */
enum
{
	k_oh2_stun_magic_cookie = 0x2112A442u,
	k_oh2_relay_header_size = 12
};

std::vector<uint8_t> oh2_stun_build_binding_request(uint8_t const txid12[12]);
bool oh2_stun_parse_binding_response(
	uint8_t const *bytes,
	size_t len,
	uint8_t const expected_txid12[12],
	std::string *out_ipv4,
	uint16_t *out_port);
bool oh2_stun_discover_mapped_endpoint(
	char const *stun_host,
	uint16_t stun_port,
	uint16_t local_port,
	std::string *out_ipv4,
	uint16_t *out_port);
bool oh2_udp_hole_punch_burst(
	char const *remote_ip,
	uint16_t remote_port,
	uint16_t local_port,
	int probes);

/* "FBR1" UDP NAT relay packet framing (4B magic + 8B session_id + payload) */
std::vector<uint8_t> oh2_relay_wrap_packet(uint8_t const session_id[8], uint8_t const *payload, size_t payload_len);
bool oh2_relay_unwrap_packet(
	uint8_t const *packet,
	size_t packet_len,
	uint8_t out_session_id[8],
	uint8_t const **out_payload,
	size_t *out_payload_len);

/* BLF file framing (big-endian chunk headers: _blf -> athr -> <payload> -> _eof) */
std::vector<uint8_t> oh2_ares_blf_wrap(char const magic4[4], void const *payload, size_t payload_len, char const *name = "");
bool oh2_ares_blf_unwrap(uint8_t const *bytes, size_t len, char const expected_magic4[4], std::vector<uint8_t> *out_payload, std::string *out_err);

/* HTTP BLF endpoints matching Blam-Network/api src/ares_live */
bool oh2_ares_get_ip(char const *base_url, std::string *out_ip, std::string *out_err = NULL);
bool oh2_ares_session_create(char const *base_url, oh2_blf_xscc const &req, oh2_blf_xscr *out_resp, std::string *out_err = NULL);
bool oh2_ares_session_modify(char const *base_url, oh2_blf_xscm const &req, std::string *out_err = NULL);
bool oh2_ares_session_search(char const *base_url, char const *transport, oh2_blf_xssr *out_resp, std::string *out_err = NULL);
bool oh2_ares_session_get_by_id(char const *base_url, oh2_ares_session_id const &id, oh2_blf_xsir *out_resp, std::string *out_err = NULL);
bool oh2_ares_session_migrate_host(char const *base_url, oh2_blf_xsmh const &req, oh2_blf_xsmr *out_resp, std::string *out_err = NULL);
bool oh2_ares_session_end(char const *base_url, oh2_ares_session_id const &id, std::string *out_err = NULL);
bool oh2_ares_session_delete(char const *base_url, oh2_ares_session_id const &id, std::string *out_err = NULL);
bool oh2_ares_stats_write(char const *base_url, oh2_blf_xswq const &req, std::string *out_err = NULL);
bool oh2_ares_stats_query(char const *base_url, oh2_blf_xsqq const &req, oh2_blf_xsqr *out_resp, std::string *out_err = NULL);

/* RFC 6455 WebSocket framing & handshake primitives (asset-free, also used by openh2_tests) */
std::string oh2_ws_compute_accept(char const *client_key_b64);
std::vector<uint8_t> oh2_ws_encode_frame(uint8_t opcode, uint8_t const *payload, size_t len, bool mask_client, uint8_t const *explicit_mask4 = NULL);
bool oh2_ws_decode_frame(uint8_t const *bytes, size_t len, uint8_t *out_opcode, bool *out_fin, std::vector<uint8_t> *out_payload, size_t *out_consumed);

/* ICE / STUN / TURN signalling state machine & JSON envelope codec */
enum oh2_ares_signal_state
{
	k_ares_sig_idle = 0,
	k_ares_sig_registered,
	k_ares_sig_offering,
	k_ares_sig_answered,
	k_ares_sig_ice_gathering,
	k_ares_sig_connected,
	k_ares_sig_failed
};

struct oh2_ares_ice_candidate
{
	std::string candidate;
	std::string mid;
	std::string transport;
	std::string address;
	uint16_t port = 0;
	std::string cand_type;
	bool is_relay = false;
};

struct oh2_ares_signal_envelope
{
	std::string type;
	std::string local_peer_id;
	std::string target_peer_id;
	std::string sdp;
	oh2_ares_ice_candidate ice;
};

struct oh2_ares_signal_session
{
	oh2_ares_signal_state state = k_ares_sig_idle;
	std::string local_peer_id;
	std::string remote_peer_id;
	std::string local_sdp;
	std::string remote_sdp;
	std::string stun_url;
	std::string turn_url;
	std::vector<oh2_ares_ice_candidate> local_candidates;
	std::vector<oh2_ares_ice_candidate> remote_candidates;
	bool local_gathering_done = false;
	bool remote_gathering_done = false;
	uint32_t offers_sent = 0;
	uint32_t answers_recv = 0;
	uint32_t candidates_exchanged = 0;
};

char const *oh2_ares_signal_state_name(oh2_ares_signal_state st);
bool oh2_ares_signal_parse_ice_candidate(std::string const &cand_line, oh2_ares_ice_candidate *out);
std::string oh2_ares_signal_encode_envelope(oh2_ares_signal_envelope const &env);
bool oh2_ares_signal_decode_envelope(std::string const &json, oh2_ares_signal_envelope *out_env);
void oh2_ares_signal_init(
	oh2_ares_signal_session *s,
	char const *local_peer_id,
	char const *stun_url = "stun:stun.l.google.com:19302",
	char const *turn_url = "");
bool oh2_ares_signal_on_envelope(
	oh2_ares_signal_session *s,
	oh2_ares_signal_envelope const &env,
	std::string *out_reply_json = NULL);

/* Minimal RFC 6455 WebSocket signalling client (/ws) */
struct oh2_ares_ws;
oh2_ares_ws *oh2_ares_ws_connect_and_register(char const *base_url, char const *peer_id, std::string *out_err = NULL);
bool oh2_ares_ws_send_json(oh2_ares_ws *ws, std::string const &json_text);
bool oh2_ares_ws_recv_json(oh2_ares_ws *ws, std::string *out_json, int timeout_ms);
void oh2_ares_ws_close(oh2_ares_ws *ws);

/* Runtime summary for overlay tab 3 */
void oh2_ares_get_runtime_summary(
	bool *out_ws_connected,
	char *out_peer_id, size_t peer_sz,
	char *out_session_id, size_t sid_sz,
	char *out_sig_state, size_t sig_sz,
	uint32_t *out_signals_handled);

/* Canonical BlamLive identity, URL scoping, ticket & h2gr PGCR helpers */
uint64_t oh2_blam_derive_xuid_from_player_id(char const *player_id);
std::string oh2_ares_format_xuid_hex(uint64_t xuid);
bool oh2_ares_is_valid_session_id_hex(char const *s);
std::string oh2_ares_scope_halo2_url(char const *base_url);
void oh2_ares_set_ticket(char const *ticket);
std::string oh2_ares_redact_ticket_url(std::string const &url);

struct oh2_h2gr_weapon_stat
{
	uint8_t  weapon_id = 0;
	uint16_t kills = 0;
	uint16_t deaths = 0;
	uint16_t headshots = 0;
	uint32_t shots_fired = 0;
	uint32_t shots_hit = 0;
};

struct oh2_h2gr_player_stat
{
	uint64_t xuid = 0;
	char gamertag[16] = {};
	int16_t team = -1;
	uint16_t standing = 0;
	int32_t score = 0;
	int32_t stats[45] = {};
	uint16_t medals[24] = {};
	uint32_t flags = 8u; /* bit0=won, bit1=quit, bit2=disconnected, bit3=completed */
	std::vector<oh2_h2gr_weapon_stat> weapons;
};

struct oh2_h2gr_match_pgcr
{
	bool is_campaign = false;
	int32_t hopper_id = -1;
	uint32_t duration_sec = 0;
	uint64_t finished_at_sec = 0;
	char map_name[32] = {};
	char gametype[32] = {};
	char session_id[17] = {};
	int32_t team_scores[8] = {};
	std::vector<oh2_h2gr_player_stat> players;
};

std::vector<uint8_t> oh2_ares_encode_h2gr_pgcr_blf(oh2_h2gr_match_pgcr const &match);
bool oh2_ares_upload_pgcr_blf(char const *base_url, std::vector<uint8_t> const &blf_bytes, std::string *out_err = NULL);
void oh2_ares_upload_pgcr_blf_async(std::vector<uint8_t> blf_bytes);
bool oh2_ares_update_session_slots(
	char const *base_url,
	char const *session_id_hex,
	int filled_pub,
	int filled_priv,
	char const *map_name,
	char const *gametype,
	char const *host_gt,
	std::string *out_err = NULL);

/* Self-test & runtime lifecycle hooks */
bool oh2_ares_run_self_test(char const *ares_url);
bool oh2_ares_host_start(void);
void oh2_ares_host_tick(void);
void oh2_ares_host_shutdown(void);
bool oh2_ares_matchmake_join(port_config *cfg);
bool oh2_ares_join_session_by_id(port_config *cfg, char const *session_id_hex, std::string *out_err = NULL);
void oh2_ares_client_shutdown(void);

#endif // __OPENH2_ARES_LIVE_CLIENT_H__
