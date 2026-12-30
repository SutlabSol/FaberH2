#include "mp_sync.h"
#include "ed25519.h"
#include "port/port_runtime.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

#ifdef OPENH2_NATIVE
#include "cseries/cseries.h"
#include "game/players.h"
#include "math/real_math.h"
#include "objects/objects.h"
#endif

/* ---------- Pure Packet Codec */

static inline bool is_finite_f(float v)
{
	return (v == v) && (fabsf(v) < 1e7f);
}

static void sanitize_name(char dst[k_mp_sync_name_len], char const *src)
{
	memset(dst, 0, k_mp_sync_name_len);
	if (!src) { memcpy(dst, "Spartan", 7); return; }
	size_t n = 0;
	for (size_t i = 0; src[i] && n + 1 < k_mp_sync_name_len; i++)
	{
		unsigned char c = (unsigned char)src[i];
		dst[n++] = (c >= 32 && c < 127) ? (char)c : '_';
	}
	if (n == 0) memcpy(dst, "Spartan", 7);
}

bool oh2_mp_is_sync_packet(uint8_t const *buf, size_t len)
{
	return buf && len >= sizeof(oh2_mp_packet_header) && memcmp(buf, "OH2S", 4) == 0;
}

static bool validate_header(uint8_t const *buf, size_t len, uint8_t expected_type, oh2_mp_packet_header *out_hdr)
{
	if (!buf || len < sizeof(oh2_mp_packet_header)) return false;
	oh2_mp_packet_header hdr;
	memcpy(&hdr, buf, sizeof(hdr));
	if (memcmp(hdr.magic, "OH2S", 4) != 0) return false;
	if (hdr.version != k_mp_sync_proto_version) return false;
	if (hdr.type != expected_type) return false;
	if (sizeof(hdr) + (size_t)hdr.payload_len != len) return false;
	if (out_hdr) *out_hdr = hdr;
	return true;
}

static bool validate_player_state(oh2_mp_player_state const &s)
{
	for (int i = 0; i < 3; i++)
	{
		if (!is_finite_f(s.pos[i]) || !is_finite_f(s.vel[i])) return false;
		if (fabsf(s.pos[i]) > 10000.0f || fabsf(s.vel[i]) > 150.0f) return false;
	}
	if (!is_finite_f(s.yaw) || fabsf(s.yaw) > 6.5f) return false;
	if (!is_finite_f(s.pitch) || fabsf(s.pitch) > 3.2f) return false;
	if (!is_finite_f(s.health) || s.health < 0.0f || s.health > 1000.0f) return false;
	if (!is_finite_f(s.shield) || s.shield < 0.0f || s.shield > 1000.0f) return false;
	return true;
}

bool oh2_mp_encode_player_input(uint32_t seq, oh2_mp_player_state const *state, std::vector<uint8_t> *out)
{
	if (!state || !out) return false;
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_player_input;
	hdr.payload_len = (uint16_t)sizeof(oh2_mp_player_state);
	hdr.seq = seq;

	out->resize(sizeof(hdr) + sizeof(oh2_mp_player_state));
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), state, sizeof(oh2_mp_player_state));
	return true;
}

bool oh2_mp_decode_player_input(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_player_state *out_state)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_player_input, &hdr)) return false;
	if (hdr.payload_len != sizeof(oh2_mp_player_state)) return false;
	oh2_mp_player_state st;
	memcpy(&st, buf + sizeof(hdr), sizeof(st));
	st.name[k_mp_sync_name_len - 1] = '\0';
	if (!validate_player_state(st)) return false;
	if (out_seq) *out_seq = hdr.seq;
	if (out_state) *out_state = st;
	return true;
}

bool oh2_mp_encode_snapshot(uint32_t server_tick, oh2_mp_player_state const *players, uint8_t count, std::vector<uint8_t> *out)
{
	if (!out || count > k_mp_sync_max_players) return false;
	if (count > 0 && !players) return false;
	uint16_t payload_len = (uint16_t)(1 + (size_t)count * sizeof(oh2_mp_player_state));
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_world_snapshot;
	hdr.payload_len = payload_len;
	hdr.seq = server_tick;

	out->resize(sizeof(hdr) + payload_len);
	memcpy(out->data(), &hdr, sizeof(hdr));
	(*out)[sizeof(hdr)] = count;
	if (count > 0)
	{
		memcpy(out->data() + sizeof(hdr) + 1, players, (size_t)count * sizeof(oh2_mp_player_state));
	}
	return true;
}

bool oh2_mp_decode_snapshot(uint8_t const *buf, size_t len, uint32_t *out_tick, std::vector<oh2_mp_player_state> *out_players)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_world_snapshot, &hdr)) return false;
	if (hdr.payload_len < 1) return false;
	uint8_t count = buf[sizeof(hdr)];
	if (count > k_mp_sync_max_players) return false;
	if (hdr.payload_len != 1 + (size_t)count * sizeof(oh2_mp_player_state)) return false;

	if (out_players) out_players->clear();
	for (uint8_t i = 0; i < count; i++)
	{
		oh2_mp_player_state st;
		memcpy(&st, buf + sizeof(hdr) + 1 + (size_t)i * sizeof(st), sizeof(st));
		st.name[k_mp_sync_name_len - 1] = '\0';
		if (!validate_player_state(st)) return false;
		if (out_players) out_players->push_back(st);
	}
	if (out_tick) *out_tick = hdr.seq;
	return true;
}

bool oh2_mp_encode_hit_event(uint32_t seq, oh2_mp_hit_event const *ev, std::vector<uint8_t> *out)
{
	if (!ev || !out) return false;
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_hit_event;
	hdr.payload_len = (uint16_t)sizeof(oh2_mp_hit_event);
	hdr.seq = seq;

	out->resize(sizeof(hdr) + sizeof(*ev));
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), ev, sizeof(*ev));
	return true;
}

bool oh2_mp_decode_hit_event(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_hit_event *out_ev)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_hit_event, &hdr)) return false;
	if (hdr.payload_len != sizeof(oh2_mp_hit_event)) return false;
	oh2_mp_hit_event ev;
	memcpy(&ev, buf + sizeof(hdr), sizeof(ev));
	if (!is_finite_f(ev.damage) || ev.damage < 0.0f || ev.damage > 10000.0f) return false;
	if (out_seq) *out_seq = hdr.seq;
	if (out_ev) *out_ev = ev;
	return true;
}

bool oh2_mp_encode_kill_event(uint32_t seq, oh2_mp_kill_event const *ev, std::vector<uint8_t> *out)
{
	if (!ev || !out) return false;
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_kill_event;
	hdr.payload_len = (uint16_t)sizeof(oh2_mp_kill_event);
	hdr.seq = seq;

	out->resize(sizeof(hdr) + sizeof(*ev));
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), ev, sizeof(*ev));
	return true;
}

bool oh2_mp_decode_kill_event(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_kill_event *out_ev)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_kill_event, &hdr)) return false;
	if (hdr.payload_len != sizeof(oh2_mp_kill_event)) return false;
	oh2_mp_kill_event ev;
	memcpy(&ev, buf + sizeof(hdr), sizeof(ev));
	if (out_seq) *out_seq = hdr.seq;
	if (out_ev) *out_ev = ev;
	return true;
}

/* port: halo07 native text chat codec */
bool oh2_mp_encode_text_chat(uint32_t seq, oh2_mp_text_chat_event const *ev, std::vector<uint8_t> *out)
{
	if (!ev || !out) return false;
	if (ev->text_len > k_mp_text_chat_max_len) return false;
	if (ev->channel > k_mp_chat_channel_sys) return false;

	oh2_mp_text_chat_event clean = *ev;
	sanitize_name(clean.sender_name, ev->sender_name);
	size_t n = 0;
	for (size_t i = 0; i < (size_t)ev->text_len && ev->text[i] != '\0' && n < k_mp_text_chat_max_len; i++)
	{
		unsigned char c = (unsigned char)ev->text[i];
		clean.text[n++] = (c >= 32) ? (char)c : ' ';
	}
	memset(clean.text + n, 0, sizeof(clean.text) - n);
	clean.text_len = (uint8_t)n;

	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_text_chat;
	hdr.payload_len = (uint16_t)sizeof(oh2_mp_text_chat_event);
	hdr.seq = seq;

	out->resize(sizeof(hdr) + sizeof(clean));
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), &clean, sizeof(clean));
	return true;
}

bool oh2_mp_decode_text_chat(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_text_chat_event *out_ev)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_text_chat, &hdr)) return false;
	if (hdr.payload_len != sizeof(oh2_mp_text_chat_event)) return false;
	oh2_mp_text_chat_event ev;
	memcpy(&ev, buf + sizeof(hdr), sizeof(ev));
	if (ev.text_len > k_mp_text_chat_max_len) return false;
	if (ev.channel > k_mp_chat_channel_sys) return false;
	ev.sender_name[k_mp_sync_name_len - 1] = '\0';
	ev.text[ev.text_len] = '\0';
	for (size_t i = 0; i < (size_t)ev.text_len; i++)
	{
		if ((unsigned char)ev.text[i] < 32) ev.text[i] = ' ';
	}
	if (out_seq) *out_seq = hdr.seq;
	if (out_ev) *out_ev = ev;
	return true;
}

bool oh2_mp_encode_join_auth(uint32_t seq, oh2_mp_join_auth const *auth, std::vector<uint8_t> *out)
{
	if (!auth || !out || auth->peer_id == 0 || auth->join_token == 0) return false;
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = k_mp_pkt_join_auth;
	hdr.payload_len = (uint16_t)sizeof(oh2_mp_join_auth);
	hdr.seq = seq;

	out->resize(sizeof(hdr) + sizeof(oh2_mp_join_auth));
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), auth, sizeof(oh2_mp_join_auth));
	return true;
}

bool oh2_mp_decode_join_auth(uint8_t const *buf, size_t len, uint32_t *out_seq, oh2_mp_join_auth *out_auth)
{
	oh2_mp_packet_header hdr;
	if (!validate_header(buf, len, k_mp_pkt_join_auth, &hdr)) return false;
	if (hdr.payload_len != sizeof(oh2_mp_join_auth)) return false;
	oh2_mp_join_auth auth;
	memcpy(&auth, buf + sizeof(hdr), sizeof(auth));
	if (auth.peer_id == 0 || auth.join_token == 0) return false;
	if (out_seq) *out_seq = hdr.seq;
	if (out_auth) *out_auth = auth;
	return true;
}

bool oh2_mp_validate_hit_event(
	oh2_mp_player_state const *attacker,
	oh2_mp_player_state const *victim,
	oh2_mp_hit_event const *ev,
	uint32_t ms_since_last_hit,
	float *out_clamped_damage)
{
	if (!attacker || !victim || !ev) return false;
	if (attacker->peer_id == victim->peer_id) return false;
	if (!is_finite_f(ev->damage) || ev->damage <= 0.0f || ev->damage > 10000.0f) return false;
	if ((attacker->action_bits & k_mp_action_alive) == 0 || attacker->health <= 0.0f) return false;
	if ((victim->action_bits & k_mp_action_alive) == 0) return false;
	bool is_fire = (attacker->action_bits & k_mp_action_fire) != 0;
	bool is_melee = (attacker->action_bits & k_mp_action_melee) != 0;
	if (!is_fire && !is_melee) return false;
	bool melee_only = !is_fire;
	uint32_t min_cooldown = melee_only ? 300u : 100u;
	if (ms_since_last_hit < min_cooldown) return false;
	float dx = attacker->pos[0] - victim->pos[0];
	float dy = attacker->pos[1] - victim->pos[1];
	float dz = attacker->pos[2] - victim->pos[2];
	float dist_sq = dx * dx + dy * dy + dz * dz;
	float max_dist = melee_only ? 4.5f : 180.0f;
	if (!is_finite_f(dist_sq) || dist_sq > max_dist * max_dist) return false;
	if (out_clamped_damage) *out_clamped_damage = (ev->damage > 200.0f) ? 200.0f : ev->damage;
	return true;
}

bool oh2_mp_validate_movement_delta(
	oh2_mp_player_state const *prev_st,
	oh2_mp_player_state const *next_st,
	uint32_t dt_ms,
	uint32_t ms_since_last_teleport,
	bool *out_was_teleport)
{
	if (out_was_teleport) *out_was_teleport = false;
	if (!prev_st || !next_st) return false;
	float dx = next_st->pos[0] - prev_st->pos[0];
	float dy = next_st->pos[1] - prev_st->pos[1];
	float dz = next_st->pos[2] - prev_st->pos[2];
	float dist = sqrtf(dx * dx + dy * dy + dz * dz);
	if (!is_finite_f(dist)) return false;
	float dt_s = (dt_ms > 0u) ? ((float)dt_ms * 0.001f) : 0.033f;
	if (dt_s > 2.0f) dt_s = 2.0f;
	float max_move = dt_s * 180.0f;
	if (max_move < 8.0f) max_move = 8.0f;
	if (dist <= max_move) return true;
	if (dist > 40.0f && ms_since_last_teleport >= 1000u)
	{
		if (out_was_teleport) *out_was_teleport = true;
		return true;
	}
	return false;
}

bool oh2_mp_encode_simple(uint8_t type, uint32_t seq, uint32_t peer_id, std::vector<uint8_t> *out)
{
	if (!out) return false;
	oh2_mp_packet_header hdr = {};
	memcpy(hdr.magic, "OH2S", 4);
	hdr.version = k_mp_sync_proto_version;
	hdr.type = type;
	hdr.payload_len = 4;
	hdr.seq = seq;

	out->resize(sizeof(hdr) + 4);
	memcpy(out->data(), &hdr, sizeof(hdr));
	memcpy(out->data() + sizeof(hdr), &peer_id, 4);
	return true;
}

/* ---------- Dedicated Server & Client Runtime (Win32 Winsock2) */

#if defined(_WIN32)

struct s_mp_server_peer
{
	bool active = false;
	sockaddr_in addr = {};
	uint32_t peer_id = 0;
	uint32_t last_seq = 0;
	uint32_t last_hit_seq = 0;
	DWORD last_seen_ms = 0;
	DWORD last_input_ms = 0;
	DWORD last_teleport_ms = 0;
	DWORD last_hit_ms = 0;
	DWORD chat_window_start_ms = 0;
	uint32_t chat_window_count = 0;
	bool has_input_pos = false;
	oh2_mp_player_state state = {};
};

struct s_mp_pending_token
{
	uint64_t token = 0;
	uint32_t ip = 0;
	DWORD expires_ms = 0;
	bool used = true;
};

struct s_mp_ip_join_rate
{
	uint32_t ip = 0;
	DWORD last_join_ms = 0;
};

struct s_mp_server_state
{
	bool require_join_token = false;
	s_mp_server_peer peers[k_mp_sync_max_players];
	s_mp_pending_token pending_tokens[32];
	s_mp_ip_join_rate join_rates[k_mp_sync_max_players * 2];
	uint32_t server_tick = 0;
	DWORD last_snap_ms = 0;
	oh2_mp_sync_stats stats = {};
};

struct s_mp_remote_interp
{
	bool valid = false;
	oh2_mp_player_state prev = {};
	oh2_mp_player_state curr = {};
	DWORD recv_ms = 0;
};

struct s_mp_client_state
{
	bool active = false;
	bool authed = false;
	SOCKET sock = INVALID_SOCKET;
	sockaddr_in server_addr = {};
	uint32_t local_peer_id = 0;
	uint64_t join_token = 0;
	uint32_t send_seq = 0;
	char player_name[k_mp_sync_name_len] = {};
	DWORD last_send_ms = 0;
	DWORD last_auth_send_ms = 0;
	oh2_mp_sync_stats stats = {};
	s_mp_remote_interp remotes[k_mp_sync_max_players];
	int remote_count = 0;
	oh2_mp_text_chat_event chat_ring[64];
	int chat_write_idx = 0;
	int chat_count = 0;
};

static s_mp_server_state g_srv;
static s_mp_client_state g_cli;

static bool sockaddr_eq(sockaddr_in const &a, sockaddr_in const &b)
{
	return a.sin_family == b.sin_family && a.sin_port == b.sin_port && a.sin_addr.S_un.S_addr == b.sin_addr.S_un.S_addr;
}

void oh2_mp_server_reset(void)
{
	g_srv = s_mp_server_state{};
}

void oh2_mp_server_set_require_join_token(bool require)
{
	g_srv.require_join_token = require;
}

uint64_t oh2_mp_server_issue_join_token(uint32_t ipv4_net, uint32_t ttl_ms)
{
	uint64_t tok = 0;
	if (!oh2_random_bytes((uint8_t *)&tok, sizeof(tok)) || tok == 0)
	{
		return 0;
	}
	DWORD now = GetTickCount();
	DWORD ttl = (ttl_ms > 0u) ? ttl_ms : (uint32_t)k_mp_sync_join_token_ttl_ms;
	int slot = 0;
	bool found_free = false;
	for (int i = 0; i < (int)(sizeof(g_srv.pending_tokens) / sizeof(g_srv.pending_tokens[0])); i++)
	{
		s_mp_pending_token const &pt = g_srv.pending_tokens[i];
		if (pt.used || pt.token == 0 || (int32_t)(now - pt.expires_ms) >= 0)
		{
			slot = i;
			found_free = true;
			break;
		}
		if (!found_free && (int32_t)(g_srv.pending_tokens[slot].expires_ms - pt.expires_ms) > 0)
		{
			slot = i;
		}
	}
	g_srv.pending_tokens[slot].token = tok;
	g_srv.pending_tokens[slot].ip = ipv4_net;
	g_srv.pending_tokens[slot].expires_ms = now + ttl;
	g_srv.pending_tokens[slot].used = false;
	return tok;
}

static int count_peers_for_ip(uint32_t ip)
{
	int count = 0;
	for (int i = 0; i < k_mp_sync_max_players; i++)
	{
		if (g_srv.peers[i].active && g_srv.peers[i].addr.sin_addr.S_un.S_addr == ip) count++;
	}
	return count;
}

int oh2_mp_server_peer_count(void)
{
	int count = 0;
	for (int i = 0; i < k_mp_sync_max_players; i++)
	{
		if (g_srv.peers[i].active) count++;
	}
	return count;
}

static bool allow_ip_join(uint32_t ip, DWORD now)
{
	int oldest = 0;
	for (int i = 0; i < (int)(sizeof(g_srv.join_rates) / sizeof(g_srv.join_rates[0])); i++)
	{
		if (g_srv.join_rates[i].ip == ip)
		{
			if ((DWORD)(now - g_srv.join_rates[i].last_join_ms) < 500u) return false;
			g_srv.join_rates[i].last_join_ms = now;
			return true;
		}
		if ((DWORD)(now - g_srv.join_rates[i].last_join_ms) > (DWORD)(now - g_srv.join_rates[oldest].last_join_ms))
		{
			oldest = i;
		}
	}
	g_srv.join_rates[oldest].ip = ip;
	g_srv.join_rates[oldest].last_join_ms = now;
	return true;
}

void oh2_mp_server_handle_packet(uintptr_t udp_sock, void const *from_sockaddr, int from_len, uint8_t const *buf, int len)
{
	if (!from_sockaddr || from_len < (int)sizeof(sockaddr_in) || !buf || len < (int)sizeof(oh2_mp_packet_header))
	{
		g_srv.stats.packets_rejected++;
		return;
	}
	SOCKET s = (SOCKET)udp_sock;
	sockaddr_in const *from = (sockaddr_in const *)from_sockaddr;

	oh2_mp_packet_header hdr;
	memcpy(&hdr, buf, sizeof(hdr));
	if (memcmp(hdr.magic, "OH2S", 4) != 0 || hdr.version != k_mp_sync_proto_version ||
		sizeof(hdr) + (size_t)hdr.payload_len != (size_t)len)
	{
		g_srv.stats.packets_rejected++;
		return;
	}

	g_srv.stats.packets_recv++;
	DWORD now = GetTickCount();

	if (hdr.type == k_mp_pkt_join_auth)
	{
		uint32_t seq = 0;
		oh2_mp_join_auth auth;
		if (!oh2_mp_decode_join_auth(buf, (size_t)len, &seq, &auth))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		uint32_t src_ip = from->sin_addr.S_un.S_addr;
		int tok_slot = -1;
		for (int i = 0; i < (int)(sizeof(g_srv.pending_tokens) / sizeof(g_srv.pending_tokens[0])); i++)
		{
			s_mp_pending_token const &pt = g_srv.pending_tokens[i];
			if (!pt.used && pt.token == auth.join_token && pt.ip == src_ip && (int32_t)(pt.expires_ms - now) > 0)
			{
				tok_slot = i;
				break;
			}
		}
		if (tok_slot < 0)
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		int existing_slot = -1;
		int free_slot = -1;
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (g_srv.peers[i].active)
			{
				if (sockaddr_eq(g_srv.peers[i].addr, *from) && g_srv.peers[i].peer_id == auth.peer_id)
				{
					existing_slot = i;
					break;
				}
				if (g_srv.peers[i].peer_id == auth.peer_id)
				{
					g_srv.stats.packets_rejected++;
					return;
				}
			}
			else if (free_slot < 0)
			{
				free_slot = i;
			}
		}
		if (existing_slot < 0)
		{
			if (free_slot < 0 || count_peers_for_ip(src_ip) >= k_mp_sync_max_peers_per_ip)
			{
				g_srv.stats.packets_rejected++;
				return;
			}
			g_srv.pending_tokens[tok_slot].used = true;
			s_mp_server_peer &p = g_srv.peers[free_slot];
			p = s_mp_server_peer{};
			p.active = true;
			p.addr = *from;
			p.peer_id = auth.peer_id;
			p.last_seq = 0;
			p.last_seen_ms = now;
			p.last_input_ms = now;
			p.last_teleport_ms = now - 5000u;
			p.state.peer_id = auth.peer_id;
			p.state.health = 100.0f;
			p.state.shield = 100.0f;
			p.state.team = (uint8_t)(free_slot & 1);
			p.state.action_bits = k_mp_action_alive;
			sanitize_name(p.state.name, "Spartan");
			port_log("mp_sync[srv]: peer authenticated id=0x%08X", auth.peer_id);
		}
		else
		{
			g_srv.pending_tokens[tok_slot].used = true;
			g_srv.peers[existing_slot].last_seen_ms = now;
		}
		return;
	}

	if (hdr.type == k_mp_pkt_player_input)
	{
		uint32_t seq = 0;
		oh2_mp_player_state st;
		if (!oh2_mp_decode_player_input(buf, (size_t)len, &seq, &st))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		int slot = -1;
		int free_slot = -1;
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (g_srv.peers[i].active)
			{
				/* Strictly match BOTH source address and peer_id; never rebind an active peer's address. */
				if (sockaddr_eq(g_srv.peers[i].addr, *from) && g_srv.peers[i].peer_id == st.peer_id)
				{
					slot = i;
					break;
				}
				if (g_srv.peers[i].peer_id == st.peer_id)
				{
					g_srv.stats.packets_rejected++;
					return;
				}
			}
			else if (free_slot < 0)
			{
				free_slot = i;
			}
		}
		if (slot < 0)
		{
			uint32_t src_ip = from->sin_addr.S_un.S_addr;
			if (g_srv.require_join_token || free_slot < 0 ||
				count_peers_for_ip(src_ip) >= k_mp_sync_max_peers_per_ip ||
				!allow_ip_join(src_ip, now))
			{
				g_srv.stats.packets_rejected++;
				return;
			}
			slot = free_slot;
		}

		s_mp_server_peer &p = g_srv.peers[slot];
		bool is_new = !p.active;
		if (!is_new)
		{
			/* Enforce monotonic sequence window (reject replayed/stale packets). */
			int32_t delta = (int32_t)(seq - p.last_seq);
			if (delta <= 0)
			{
				g_srv.stats.packets_rejected++;
				return;
			}
			if (p.has_input_pos)
			{
				bool was_tp = false;
				uint32_t dt_ms = (uint32_t)(DWORD)(now - p.last_input_ms);
				uint32_t since_tp = (uint32_t)(DWORD)(now - p.last_teleport_ms);
				if (!oh2_mp_validate_movement_delta(&p.state, &st, dt_ms, since_tp, &was_tp))
				{
					g_srv.stats.packets_rejected++;
					return;
				}
				if (was_tp) p.last_teleport_ms = now;
			}
		}
		p.active = true;
		p.addr = *from;
		p.peer_id = st.peer_id;
		p.last_seq = seq;
		p.last_seen_ms = now;
		p.last_input_ms = now;
		if (is_new) p.last_teleport_ms = now - 5000u;
		p.has_input_pos = true;
		/* Keep health, shield, team, kills, and deaths server-authoritative for existing peers. */
		if (is_new)
		{
			st.kills = 0;
			st.deaths = 0;
			st.health = 100.0f;
			st.shield = 100.0f;
			st.team = (uint8_t)(slot & 1);
		}
		else
		{
			st.kills = p.state.kills;
			st.deaths = p.state.deaths;
			st.health = p.state.health;
			st.shield = p.state.shield;
			st.team = p.state.team;
		}
		p.state = st;
		if (is_new)
		{
			port_log("mp_sync[srv]: peer joined id=0x%08X name='%s'", st.peer_id, st.name);
		}
	}
	else if (hdr.type == k_mp_pkt_hit_event)
	{
		uint32_t seq = 0;
		oh2_mp_hit_event ev;
		if (!oh2_mp_decode_hit_event(buf, (size_t)len, &seq, &ev))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		s_mp_server_peer *sender = nullptr;
		s_mp_server_peer *victim = nullptr;
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (!g_srv.peers[i].active) continue;
			if (sockaddr_eq(g_srv.peers[i].addr, *from) && g_srv.peers[i].peer_id == ev.attacker_id)
			{
				sender = &g_srv.peers[i];
			}
			if (g_srv.peers[i].peer_id == ev.victim_id)
			{
				victim = &g_srv.peers[i];
			}
		}
		if (!sender || !victim || sender == victim ||
			(sender->last_hit_seq != 0 && (int32_t)(seq - sender->last_hit_seq) <= 0))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		float clamped_dmg = 0.0f;
		uint32_t ms_since_hit = (sender->last_hit_ms == 0) ? 10000u : (uint32_t)(DWORD)(now - sender->last_hit_ms);
		if (!oh2_mp_validate_hit_event(&sender->state, &victim->state, &ev, ms_since_hit, &clamped_dmg))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		sender->last_hit_seq = seq;
		sender->last_hit_ms = now;
		s_mp_server_peer *attacker = sender;
		if (victim)
		{
			float rem = clamped_dmg;
			if (victim->state.shield > 0.0f)
			{
				float take = (rem < victim->state.shield) ? rem : victim->state.shield;
				victim->state.shield -= take;
				rem -= take;
			}
			if (rem > 0.0f)
			{
				victim->state.health -= rem;
				if (victim->state.health <= 0.0f)
				{
					victim->state.health = 100.0f;
					victim->state.shield = 100.0f;
					victim->state.deaths++;
					if (attacker && attacker != victim) attacker->state.kills++;

					oh2_mp_kill_event ke = {};
					ke.killer_id = ev.attacker_id;
					ke.victim_id = ev.victim_id;
					ke.weapon_id = ev.weapon_id;
					ke.killer_kills = attacker ? attacker->state.kills : 0;
					ke.victim_deaths = victim->state.deaths;
					std::vector<uint8_t> pkt;
					if (oh2_mp_encode_kill_event(g_srv.server_tick, &ke, &pkt))
					{
						for (int i = 0; i < k_mp_sync_max_players; i++)
						{
							if (g_srv.peers[i].active && s != INVALID_SOCKET)
							{
								sendto(s, (char const *)pkt.data(), (int)pkt.size(), 0,
									(sockaddr const *)&g_srv.peers[i].addr, sizeof(sockaddr_in));
								g_srv.stats.packets_sent++;
							}
						}
					}
				}
			}
		}
	}
	else if (hdr.type == k_mp_pkt_text_chat)
	{
		uint32_t cseq = 0;
		oh2_mp_text_chat_event chat_ev;
		if (!oh2_mp_decode_text_chat(buf, (size_t)len, &cseq, &chat_ev))
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		int sender_slot = -1;
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (g_srv.peers[i].active && sockaddr_eq(g_srv.peers[i].addr, *from))
			{
				sender_slot = i;
				break;
			}
		}
		if (sender_slot < 0)
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		/* Block client-forged system channel messages and empty/whitespace spam. */
		if (chat_ev.channel > k_mp_chat_channel_team || chat_ev.text_len == 0)
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		bool has_nonspace = false;
		for (size_t i = 0; i < (size_t)chat_ev.text_len; i++)
		{
			if (chat_ev.text[i] != ' ') { has_nonspace = true; break; }
		}
		if (!has_nonspace)
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		s_mp_server_peer &sp = g_srv.peers[sender_slot];
		if (sp.chat_window_count == 0 || (DWORD)(now - sp.chat_window_start_ms) >= k_mp_chat_window_ms)
		{
			sp.chat_window_start_ms = now;
			sp.chat_window_count = 1;
		}
		else if (sp.chat_window_count >= k_mp_chat_max_in_window)
		{
			g_srv.stats.packets_rejected++;
			return;
		}
		else
		{
			sp.chat_window_count++;
		}
		chat_ev.routed_players_mask = 0;
		chat_ev.source_peer_id = sp.peer_id;
		chat_ev.team = sp.state.team;
		sanitize_name(chat_ev.sender_name, sp.state.name);
		chat_ev.source_is_server = 0;
		std::vector<uint8_t> pkt;
		if (!oh2_mp_encode_text_chat(++g_srv.server_tick, &chat_ev, &pkt)) return;
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (!g_srv.peers[i].active) continue;
			if (chat_ev.routed_players_mask != 0 && ((chat_ev.routed_players_mask & (1u << i)) == 0)) continue;
			if (chat_ev.channel == k_mp_chat_channel_team && g_srv.peers[i].state.team != chat_ev.team) continue;
			if (s != INVALID_SOCKET)
			{
				sendto(s, (char const *)pkt.data(), (int)pkt.size(), 0,
					(sockaddr const *)&g_srv.peers[i].addr, sizeof(sockaddr_in));
				g_srv.stats.packets_sent++;
			}
		}
	}
	else if (hdr.type == k_mp_pkt_disconnect)
	{
		for (int i = 0; i < k_mp_sync_max_players; i++)
		{
			if (g_srv.peers[i].active && sockaddr_eq(g_srv.peers[i].addr, *from))
			{
				port_log("mp_sync[srv]: peer disconnected id=0x%08X name='%s'", g_srv.peers[i].peer_id, g_srv.peers[i].state.name);
				g_srv.peers[i].active = false;
				break;
			}
		}
	}
}

void oh2_mp_server_tick(uintptr_t udp_sock)
{
	if (udp_sock == (uintptr_t)INVALID_SOCKET) return;
	SOCKET s = (SOCKET)udp_sock;
	DWORD now = GetTickCount();

	uint32_t active = 0;
	oh2_mp_player_state snap[k_mp_sync_max_players];
	for (int i = 0; i < k_mp_sync_max_players; i++)
	{
		if (!g_srv.peers[i].active) continue;
		if ((DWORD)(now - g_srv.peers[i].last_seen_ms) > k_mp_sync_peer_timeout_ms)
		{
			port_log("mp_sync[srv]: peer timed out id=0x%08X name='%s'", g_srv.peers[i].peer_id, g_srv.peers[i].state.name);
			g_srv.peers[i].active = false;
			continue;
		}
		snap[active++] = g_srv.peers[i].state;
	}
	g_srv.stats.active_peers = active;
	if (active == 0) return;

	if ((DWORD)(now - g_srv.last_snap_ms) < (1000u / k_mp_sync_snapshot_hz)) return;
	g_srv.last_snap_ms = now;
	g_srv.server_tick++;
	g_srv.stats.last_server_tick = g_srv.server_tick;

	std::vector<uint8_t> pkt;
	if (!oh2_mp_encode_snapshot(g_srv.server_tick, snap, (uint8_t)active, &pkt)) return;

	for (int i = 0; i < k_mp_sync_max_players; i++)
	{
		if (!g_srv.peers[i].active) continue;
		if (s != INVALID_SOCKET)
		{
			sendto(s, (char const *)pkt.data(), (int)pkt.size(), 0,
				(sockaddr const *)&g_srv.peers[i].addr, sizeof(sockaddr_in));
			g_srv.stats.packets_sent++;
		}
	}
}

void oh2_mp_server_get_stats(oh2_mp_sync_stats *out)
{
	if (!out) return;
	*out = g_srv.stats;
	out->active_peers = (uint32_t)oh2_mp_server_peer_count();
}

void oh2_mp_server_shutdown(void)
{
	port_log("mp_sync[srv]: shutdown (sent=%u, recv=%u, rejected=%u, ticks=%u)",
		g_srv.stats.packets_sent, g_srv.stats.packets_recv, g_srv.stats.packets_rejected, g_srv.stats.last_server_tick);
	g_srv = s_mp_server_state{};
}

static bool parse_ipv4_port(char const *addr_port, sockaddr_in *out)
{
	if (!addr_port || !out) return false;
	char host[128] = {};
	char const *colon = strrchr(addr_port, ':');
	if (!colon || colon == addr_port) return false;
	size_t hlen = (size_t)(colon - addr_port);
	if (hlen >= sizeof(host)) return false;
	memcpy(host, addr_port, hlen);
	int port = atoi(colon + 1);
	if (port <= 0 || port > 65535) return false;

	memset(out, 0, sizeof(*out));
	out->sin_family = AF_INET;
	out->sin_port = htons((u_short)port);
	return inet_pton(AF_INET, host, &out->sin_addr) == 1;
}

static void read_local_player_state(oh2_mp_player_state *st)
{
	memset(st, 0, sizeof(*st));
	st->peer_id = g_cli.local_peer_id;
	memcpy(st->name, g_cli.player_name, k_mp_sync_name_len);
	st->health = 100.0f;
	st->shield = 100.0f;
	st->action_bits = k_mp_action_alive;

#ifdef OPENH2_NATIVE
	long user_idx = players_first_active_user();
	if (user_idx != NONE)
	{
		long p_idx = player_index_from_user_index(user_idx);
		if (p_idx != NONE)
		{
			player_datum const *pl = player_get(p_idx);
			if (pl && pl->unit_index != NONE)
			{
				object_datum const *obj = object_try_and_get(pl->unit_index);
				if (obj)
				{
					st->pos[0] = obj->object.relative_position.x;
					st->pos[1] = obj->object.relative_position.y;
					st->pos[2] = obj->object.relative_position.z;
					st->vel[0] = obj->object.translational_velocity.i;
					st->vel[1] = obj->object.translational_velocity.j;
					st->vel[2] = obj->object.translational_velocity.k;
					st->yaw = atan2f(obj->object.forward.j, obj->object.forward.i);
					float flen = sqrtf(obj->object.forward.i * obj->object.forward.i + obj->object.forward.j * obj->object.forward.j);
					st->pitch = atan2f(obj->object.forward.k, flen > 0.001f ? flen : 0.001f);
					st->health = obj->object.body_vitality * 100.0f;
					st->shield = obj->object.shield_vitality * 100.0f;
					st->team = (uint8_t)(pl->configuration.team_index & 0xFF);
				}
			}
		}
	}
#endif
}

bool oh2_mp_client_start(char const *address_port, char const *player_name, uint64_t join_token)
{
	oh2_mp_client_shutdown();
	sockaddr_in srv = {};
	if (!parse_ipv4_port(address_port, &srv))
	{
		port_log("mp_sync[cli]: invalid address '%s'", address_port ? address_port : "");
		return false;
	}
	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) return false;
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);

	g_cli = s_mp_client_state{};
	g_cli.active = true;
	g_cli.join_token = join_token;
	g_cli.authed = (join_token == 0);
	g_cli.sock = s;
	g_cli.server_addr = srv;
	oh2_random_bytes((uint8_t *)&g_cli.local_peer_id, sizeof(g_cli.local_peer_id));
	if (g_cli.local_peer_id == 0) g_cli.local_peer_id = 0x51A7A001u;
	sanitize_name(g_cli.player_name, player_name);
	port_log("mp_sync[cli]: started UDP sync to %s (peer_id=0x%08X, name='%s', auth=%d)",
		address_port, g_cli.local_peer_id, g_cli.player_name, (int)(join_token != 0));
	return true;
}

void oh2_mp_client_tick(void)
{
	if (!g_cli.active || g_cli.sock == INVALID_SOCKET) return;
	DWORD now = GetTickCount();

	/* 0. Authenticate with OH2-JACK sync_token before sending player_input (prevents reordering drops). */
	if (!g_cli.authed && g_cli.join_token != 0)
	{
		if (g_cli.last_auth_send_ms == 0 || (DWORD)(now - g_cli.last_auth_send_ms) >= 250u)
		{
			g_cli.last_auth_send_ms = now ? now : 1u;
			oh2_mp_join_auth auth = {};
			auth.peer_id = g_cli.local_peer_id;
			auth.join_token = g_cli.join_token;
			std::vector<uint8_t> pkt;
			if (oh2_mp_encode_join_auth(++g_cli.send_seq, &auth, &pkt))
			{
				sendto(g_cli.sock, (char const *)pkt.data(), (int)pkt.size(), 0,
					(sockaddr const *)&g_cli.server_addr, sizeof(sockaddr_in));
				g_cli.stats.packets_sent++;
			}
		}
	}

	/* 1. Send local player state at 30 Hz once authenticated */
	if (g_cli.authed && (DWORD)(now - g_cli.last_send_ms) >= (1000u / k_mp_sync_snapshot_hz))
	{
		g_cli.last_send_ms = now;
		oh2_mp_player_state local_st;
		read_local_player_state(&local_st);
		std::vector<uint8_t> pkt;
		if (oh2_mp_encode_player_input(++g_cli.send_seq, &local_st, &pkt))
		{
			sendto(g_cli.sock, (char const *)pkt.data(), (int)pkt.size(), 0,
				(sockaddr const *)&g_cli.server_addr, sizeof(sockaddr_in));
			g_cli.stats.packets_sent++;
		}
	}

	/* 2. Receive snapshots & kill events */
	uint8_t rx[1500];
	for (int iter = 0; iter < 16; iter++)
	{
		sockaddr_in from = {};
		int flen = sizeof(from);
		int n = recvfrom(g_cli.sock, (char *)rx, sizeof(rx), 0, (sockaddr *)&from, &flen);
		if (n <= 0) break;
		if (!sockaddr_eq(from, g_cli.server_addr))
		{
			g_cli.stats.packets_rejected++;
			continue;
		}

		uint32_t tick = 0;
		std::vector<oh2_mp_player_state> players;
		if (oh2_mp_decode_snapshot(rx, (size_t)n, &tick, &players))
		{
			g_cli.authed = true;
			g_cli.stats.packets_recv++;
			g_cli.stats.last_server_tick = tick;
			g_cli.stats.remote_player_count = (uint32_t)players.size();

			int cnt = 0;
			for (size_t i = 0; i < players.size() && cnt < k_mp_sync_max_players; i++)
			{
				oh2_mp_player_state const &st = players[i];
				s_mp_remote_interp &slot = g_cli.remotes[cnt++];
				if (slot.valid && slot.curr.peer_id == st.peer_id)
				{
					slot.prev = slot.curr;
				}
				else
				{
					slot.prev = st;
				}
				slot.curr = st;
				slot.recv_ms = now;
				slot.valid = true;
			}
			for (int i = cnt; i < k_mp_sync_max_players; i++) g_cli.remotes[i].valid = false;
			g_cli.remote_count = cnt;
		}
		else
		{
			oh2_mp_kill_event ke;
			uint32_t kseq = 0;
			oh2_mp_text_chat_event ce;
			uint32_t cseq = 0;
			if (oh2_mp_decode_kill_event(rx, (size_t)n, &kseq, &ke))
			{
				g_cli.stats.packets_recv++;
				port_log("mp_sync[cli]: kill event killer=0x%08X victim=0x%08X (%u kills)",
					ke.killer_id, ke.victim_id, (unsigned)ke.killer_kills);
			}
			else if (oh2_mp_decode_text_chat(rx, (size_t)n, &cseq, &ce))
			{
				g_cli.stats.packets_recv++;
				g_cli.chat_ring[g_cli.chat_write_idx] = ce;
				g_cli.chat_write_idx = (g_cli.chat_write_idx + 1) % 64;
				if (g_cli.chat_count < 64) g_cli.chat_count++;
				port_log("mp_sync[cli]: chat[%u] %s: %s", (unsigned)ce.channel, ce.sender_name, ce.text);
			}
			else
			{
				g_cli.stats.packets_rejected++;
			}
		}
	}
}

void oh2_mp_client_shutdown(void)
{
	if (!g_cli.active) return;
	if (g_cli.sock != INVALID_SOCKET)
	{
		std::vector<uint8_t> pkt;
		if (oh2_mp_encode_simple(k_mp_pkt_disconnect, ++g_cli.send_seq, g_cli.local_peer_id, &pkt))
		{
			sendto(g_cli.sock, (char const *)pkt.data(), (int)pkt.size(), 0,
				(sockaddr const *)&g_cli.server_addr, sizeof(sockaddr_in));
		}
		closesocket(g_cli.sock);
		g_cli.sock = INVALID_SOCKET;
	}
	port_log("mp_sync[cli]: shutdown (sent=%u, recv=%u, rejected=%u, remote_players=%u, server_tick=%u)",
		g_cli.stats.packets_sent, g_cli.stats.packets_recv, g_cli.stats.packets_rejected,
		g_cli.stats.remote_player_count, g_cli.stats.last_server_tick);
	g_cli = s_mp_client_state{};
}

bool oh2_mp_client_is_active(void) { return g_cli.active; }

void oh2_mp_client_get_stats(oh2_mp_sync_stats *out)
{
	if (out) *out = g_cli.stats;
}

void oh2_mp_client_get_remote_players(std::vector<oh2_mp_player_state> *out)
{
	if (!out) return;
	out->clear();
	DWORD now = GetTickCount();
	for (int i = 0; i < g_cli.remote_count; i++)
	{
		s_mp_remote_interp const &r = g_cli.remotes[i];
		if (!r.valid || r.curr.peer_id == g_cli.local_peer_id) continue;
		float t = (float)(DWORD)(now - r.recv_ms) / (1000.0f / (float)k_mp_sync_snapshot_hz);
		if (t < 0.0f) t = 0.0f;
		if (t > 1.0f) t = 1.0f;
		oh2_mp_player_state st = r.curr;
		for (int k = 0; k < 3; k++) st.pos[k] = r.prev.pos[k] + (r.curr.pos[k] - r.prev.pos[k]) * t;
		out->push_back(st);
	}
}

bool oh2_mp_client_send_chat(uint8_t channel, char const *text)
{
	if (!g_cli.active || g_cli.sock == INVALID_SOCKET || !text || !text[0]) return false;
	oh2_mp_text_chat_event ev = {};
	ev.routed_players_mask = 0xFFFFFFFFu;
	ev.source_peer_id = g_cli.local_peer_id;
	ev.channel = (channel <= k_mp_chat_channel_sys) ? channel : k_mp_chat_channel_all;
	ev.source_is_server = 0;
	sanitize_name(ev.sender_name, g_cli.player_name);
	size_t n = strlen(text);
	if (n > k_mp_text_chat_max_len) n = k_mp_text_chat_max_len;
	memcpy(ev.text, text, n);
	ev.text_len = (uint8_t)n;
	std::vector<uint8_t> pkt;
	if (!oh2_mp_encode_text_chat(++g_cli.send_seq, &ev, &pkt)) return false;
	int sent = sendto(g_cli.sock, (char const *)pkt.data(), (int)pkt.size(), 0,
		(sockaddr const *)&g_cli.server_addr, sizeof(sockaddr_in));
	if (sent > 0) g_cli.stats.packets_sent++;
	return sent == (int)pkt.size();
}

void oh2_mp_client_get_chat_messages(std::vector<oh2_mp_text_chat_event> *out)
{
	if (!out) return;
	out->clear();
	int start = (g_cli.chat_write_idx - g_cli.chat_count + 64) % 64;
	for (int i = 0; i < g_cli.chat_count; i++)
	{
		out->push_back(g_cli.chat_ring[(start + i) % 64]);
	}
}

#else /* POSIX / non-Windows stubs for M11 build targets */
void oh2_mp_server_reset(void) {}
void oh2_mp_server_set_require_join_token(bool) {}
uint64_t oh2_mp_server_issue_join_token(uint32_t, uint32_t) { return 0; }
void oh2_mp_server_handle_packet(uintptr_t, void const *, int, uint8_t const *, int) {}
void oh2_mp_server_tick(uintptr_t) {}
int oh2_mp_server_peer_count(void) { return 0; }
void oh2_mp_server_get_stats(oh2_mp_sync_stats *out) { if (out) *out = oh2_mp_sync_stats{}; }
void oh2_mp_server_shutdown(void) {}
bool oh2_mp_client_start(char const *, char const *, uint64_t) { return false; }
void oh2_mp_client_tick(void) {}
void oh2_mp_client_shutdown(void) {}
bool oh2_mp_client_is_active(void) { return false; }
void oh2_mp_client_get_stats(oh2_mp_sync_stats *out) { if (out) *out = oh2_mp_sync_stats{}; }
void oh2_mp_client_get_remote_players(std::vector<oh2_mp_player_state> *out) { if (out) out->clear(); }
bool oh2_mp_client_send_chat(uint8_t, char const *) { return false; }
void oh2_mp_client_get_chat_messages(std::vector<oh2_mp_text_chat_event> *out) { if (out) out->clear(); }
#endif
