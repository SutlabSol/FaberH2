#ifndef __OPENH2_MASTER_BROWSER_H__
#define __OPENH2_MASTER_BROWSER_H__
#pragma once

#include <math.h>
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
	std::string content_family; /* "mcc" or "xbox" */
	int game_id = 0;
	int players = 0;
	int max_players = 0;
	int ping_ms = -1;
	int bots = -1;
	bool dedicated = false;
	bool reachable = false;
	bool in_progress = false;
	bool password = false;
	bool favourite = false;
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
	bool is_coop;
	int difficulty;
	bool native_tu15;
	uint8_t session_id[8];
	uint8_t session_key[16];
	uint64_t sync_token;
	std::string error;
};

/* Pure network-boundary name allowlists & bounded UDP rate limiter (zero heap allocation). */
static inline bool oh2_net_is_safe_map_name(char const *s)
{
	if (!s || !s[0]) return false;
	size_t n = 0;
	for (; s[n]; n++)
	{
		if (n >= 32) return false;
		unsigned char c = (unsigned char)s[n];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			  (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return false;
	}
	return n > 0;
}

static inline bool oh2_net_is_safe_variant_name(char const *s)
{
	if (!s || !s[0] || s[0] == '.' || s[0] == ' ') return false;
	size_t n = 0;
	for (; s[n]; n++)
	{
		if (n >= 32) return false;
		unsigned char c = (unsigned char)s[n];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' '))
			return false;
	}
	return n > 0;
}

struct oh2_udp_rate_slot
{
	uint32_t ip;
	uint32_t window_start_ms;
	uint32_t count;
};

struct oh2_udp_rate_limiter
{
	uint32_t global_window_start_ms;
	uint32_t global_count;
	oh2_udp_rate_slot slots[32];
};

static inline bool oh2_udp_rate_allow(
	oh2_udp_rate_limiter *rl,
	uint32_t ip,
	uint32_t now_ms,
	uint32_t per_ip_limit,
	uint32_t global_limit,
	uint32_t window_ms)
{
	if (!rl || window_ms == 0u || per_ip_limit == 0u || global_limit == 0u) return false;
	if (rl->global_count == 0u || (uint32_t)(now_ms - rl->global_window_start_ms) >= window_ms)
	{
		rl->global_window_start_ms = now_ms;
		rl->global_count = 0u;
	}
	if (rl->global_count >= global_limit) return false;

	int match = -1;
	int oldest = 0;
	for (int i = 0; i < 32; i++)
	{
		if (rl->slots[i].count > 0u && rl->slots[i].ip == ip)
		{
			match = i;
			break;
		}
		if (rl->slots[i].count == 0u ||
			(uint32_t)(now_ms - rl->slots[i].window_start_ms) > (uint32_t)(now_ms - rl->slots[oldest].window_start_ms))
		{
			oldest = i;
		}
	}
	if (match >= 0)
	{
		oh2_udp_rate_slot &sl = rl->slots[match];
		if ((uint32_t)(now_ms - sl.window_start_ms) >= window_ms)
		{
			sl.window_start_ms = now_ms;
			sl.count = 0u;
		}
		if (sl.count >= per_ip_limit) return false;
		sl.count++;
	}
	else
	{
		rl->slots[oldest].ip = ip;
		rl->slots[oldest].window_start_ms = now_ms;
		rl->slots[oldest].count = 1u;
	}
	rl->global_count++;
	return true;
}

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
bool oh2_native_session_host_start_ex(char const *map_name, char const *variant_name, char const *server_name, bool is_coop, long difficulty, int max_players);
bool oh2_native_session_get_info(uint8_t out_sid[8], uint8_t out_skey[16], uint16_t *out_game_port);
bool oh2_native_session_join(char const *host_ipv4, uint16_t game_port, uint8_t const sid[8], uint8_t const skey[16], char const *server_name);
bool oh2_native_session_has_remote_players(void);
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

/* Native Halo 2 mainmenu.map bitmap & map preview texture bridge (rasterizer_native.cpp) */
int oh2_rasterizer_resolve_ui_bitmap(char const *tag_path, int sub_index, int *out_w, int *out_h);
int oh2_rasterizer_resolve_map_preview(char const *map_name, char const *content_family, int *out_w, int *out_h);

/* In-game Vulkan Select Map (fs_dialog) server browser, matchmaking & service record overlay */
void oh2_browser_set_visible(bool visible);
void oh2_browser_open_mode(int mode); /* 0 = Server Browser (ALL), 1 = Matchmaking, 2 = Service Record */
bool oh2_browser_is_visible(void);
bool oh2_browser_on_key(int vk_code);
bool oh2_browser_on_char(unsigned int ch);
void oh2_browser_on_mouse_move(float x, float y);
bool oh2_browser_on_mouse_button(int button, bool down, bool double_click, float x, float y);
bool oh2_browser_on_mouse_wheel(int delta);
void oh2_browser_seed_test_preview_entries(void);
void oh2_browser_render_overlay(float viewport_w, float viewport_h);

/* Pure layout & formatting helpers for unit testing (no renderer dependency) */
struct oh2_browser_frame_rect
{
	float x0, y0, x1, y1;          /* Main frame (h2_sb_main_frame.png: 1140x546) */
	float scale;                   /* Relative to mockup 1140x690 stack */
	float inner_x0, inner_y0, inner_x1, inner_y1;
	float tab_x1, body_y0;
	float detail_y0, detail_y1;    /* Separate bottom detail card (h2_sb_detail_card.png: 1140x86) */
	float footer_y0, footer_y1;    /* Clean 4-button footer bar (height 38) */
};

static inline oh2_browser_frame_rect oh2_browser_compute_frame_rect(float vw, float vh)
{
	oh2_browser_frame_rect f = {};
	if (vw < 320.0f) vw = 320.0f;
	if (vh < 240.0f) vh = 240.0f;
	/* Exact proportions from approved 1344x756 Halo 2 render:
	 * stack = 1140 wide x 690 tall (main 546 + gap 10 + detail 86 + gap 10 + footer 38). */
	float const k_stack_aspect = 1140.0f / 690.0f;
	float cw = vw * 0.85f;
	float ch = cw / k_stack_aspect;
	float max_h = vh * 0.915f;
	if (ch > max_h)
	{
		ch = max_h;
		cw = ch * k_stack_aspect;
	}
	float s = cw / 1140.0f;
	float x0 = (vw - cw) * 0.5f;
	float y0 = (vh - ch) * 0.5f;
	f.x0 = x0;
	f.y0 = y0;
	f.x1 = x0 + cw;
	f.y1 = y0 + 546.0f * s;
	f.scale = s;
	f.tab_x1 = x0 + 435.0f * s;
	f.body_y0 = y0 + 71.0f * s;
	f.inner_x0 = x0 + 28.0f * s;
	f.inner_y0 = f.body_y0 + 20.0f * s;
	f.inner_x1 = f.x1 - 28.0f * s;
	f.inner_y1 = f.y1 - 14.0f * s;
	f.detail_y0 = f.y1 + 10.0f * s;
	f.detail_y1 = f.detail_y0 + 86.0f * s;
	f.footer_y0 = f.detail_y1 + 10.0f * s;
	f.footer_y1 = f.footer_y0 + 38.0f * s;
	return f;
}

static inline int oh2_browser_gametype_icon_frame(char const *gametype, char const *variant)
{
	std::string comb;
	if (gametype) { comb += gametype; comb += ' '; }
	if (variant) comb += variant;
	for (size_t i = 0; i < comb.size(); i++)
	{
		unsigned char c = (unsigned char)comb[i];
		if (c >= 'A' && c <= 'Z') comb[i] = (char)(c - 'A' + 'a');
	}
	/* Verified directly from retail mainmenu.map ui\screens\game_shell\pregame_lobby\mp_games2 (11 frames):
	 * 0=Slayer(Spartan), 1=KOTH(Crown), 2=Race(Bolt), 3=Oddball(Skull), 4=Juggernaut(Sunburst),
	 * 5=Headhunter, 6=CTF(Flag), 7=Assault(Bomb), 8=Territories(4 Diamonds), 9=Co-op/Forge(Stars), 10=Unknown(?) */
	if (comb.find("ctf") != std::string::npos || comb.find("capture") != std::string::npos || comb.find("flag") != std::string::npos) return 6;
	if (comb.find("assault") != std::string::npos || comb.find("bomb") != std::string::npos) return 7;
	if (comb.find("territories") != std::string::npos || comb.find("terr") != std::string::npos || comb.find("plot") != std::string::npos) return 8;
	if (comb.find("king") != std::string::npos || comb.find("koth") != std::string::npos || comb.find("hill") != std::string::npos) return 1;
	if (comb.find("oddball") != std::string::npos || comb.find("ball") != std::string::npos) return 3;
	if (comb.find("juggernaut") != std::string::npos || comb.find("jugg") != std::string::npos) return 4;
	if (comb.find("race") != std::string::npos) return 2;
	if (comb.find("infection") != std::string::npos || comb.find("zombie") != std::string::npos) return 3;
	if (comb.find("forge") != std::string::npos || comb.find("sandbox") != std::string::npos) return 9;
	if (comb.find("coop") != std::string::npos || comb.find("co-op") != std::string::npos || comb.find("campaign") != std::string::npos) return 9;
	if (comb.find("slayer") != std::string::npos || comb.find("swat") != std::string::npos || comb.find("snipers") != std::string::npos || comb.find("fiesta") != std::string::npos) return 0;
	return 0;
}

static inline void oh2_browser_truncate_text(char const *src, int max_chars, char *dst, size_t dst_cap)
{
	if (!dst || dst_cap == 0) return;
	dst[0] = '\0';
	if (!src || max_chars <= 0) return;
	size_t cap = dst_cap - 1;
	size_t limit = ((size_t)max_chars < cap) ? (size_t)max_chars : cap;
	size_t len = strlen(src);
	if (len <= limit)
	{
		memcpy(dst, src, len);
		dst[len] = '\0';
		return;
	}
	if (limit <= 2)
	{
		for (size_t i = 0; i < limit; i++) dst[i] = '.';
		dst[limit] = '\0';
		return;
	}
	size_t keep = limit - 2;
	memcpy(dst, src, keep);
	dst[keep] = '.';
	dst[keep + 1] = '.';
	dst[keep + 2] = '\0';
}

/* Pure XInput-to-Server-Browser edge mapper (prevents held A from Xbox Live menu triggering instant Join). */
struct oh2_browser_xinput_nav_state
{
	bool was_open = false;
	uint16_t prev_buttons = 0;
	int8_t prev_dir_y = 0; /* -1=down, 0=neutral, +1=up */
	uint32_t repeat_due_ms = 0;
};

static inline int oh2_browser_map_xinput_edges(
	oh2_browser_xinput_nav_state *st,
	bool browser_open,
	uint16_t buttons,
	int16_t thumb_ly,
	uint32_t now_ms,
	int out_vks[12])
{
	if (!st || !out_vks) return 0;
	if (!browser_open)
	{
		st->was_open = false;
		st->prev_buttons = buttons;
		st->prev_dir_y = 0;
		st->repeat_due_ms = 0;
		return 0;
	}
	int8_t dir_y = (thumb_ly > 16000 || (buttons & 0x0001u)) ? 1 :
		((thumb_ly < -16000 || (buttons & 0x0002u)) ? -1 : 0);
	if (!st->was_open)
	{
		/* Seed held state on open frame so pressing A to enter Server Browser never auto-joins. */
		st->was_open = true;
		st->prev_buttons = buttons;
		st->prev_dir_y = dir_y;
		st->repeat_due_ms = (dir_y != 0) ? (now_ms + 300u) : 0u;
		return 0;
	}
	uint16_t rising = (uint16_t)(buttons & (uint16_t)(~st->prev_buttons));
	int n = 0;
	auto push = [&](int vk) { if (n < 12) out_vks[n++] = vk; };

	if (dir_y != 0)
	{
		if (dir_y != st->prev_dir_y)
		{
			push(dir_y > 0 ? 0x26 /* VK_UP */ : 0x28 /* VK_DOWN */);
			st->repeat_due_ms = now_ms + 300u;
		}
		else if ((int32_t)(now_ms - st->repeat_due_ms) >= 0)
		{
			push(dir_y > 0 ? 0x26 /* VK_UP */ : 0x28 /* VK_DOWN */);
			st->repeat_due_ms = now_ms + 110u;
		}
	}
	else
	{
		st->repeat_due_ms = 0u;
	}

	if (rising & (0x0004u | 0x0100u)) push('Q');       /* DPAD_LEFT / LB -> prev tab */
	if (rising & (0x0008u | 0x0200u)) push('E');       /* DPAD_RIGHT / RB -> next tab */
	if (rising & 0x1000u) push(0x0D /* VK_RETURN */);  /* A -> Join */
	if (rising & 0x2000u) push(0x1B /* VK_ESCAPE */);  /* B -> Back */
	if (rising & 0x4000u) push('R');                   /* X -> Refresh */
	if (rising & 0x8000u) push('V');                   /* Y -> Favourite */
	if (rising & 0x0020u) push('C');                   /* BACK -> Cycle MAPS: ALL/XBOX/MCC */
	if (rising & 0x0010u) push('H');                   /* START -> Host / Stop Host */
	if (rising & 0x0040u) push('O');                   /* LEFT_THUMB -> Cycle Sort column */

	st->prev_buttons = buttons;
	st->prev_dir_y = dir_y;
	return n;
}

/* Halo 2 Live World Population Map overlay */
struct oh2_pop_dot
{
	float lat;
	float lon;
	int count;
};
/* Shared Kavrayskiy VII (Robinson-twin) world map projection centered at lon_0 = +11.5 E
 * (Bering Strait seam -168.5 / +191.5) matching assets/ui/h2_world_map.png exactly. */
static inline void oh2_world_map_project(float lon_deg, float lat_deg, float *out_u, float *out_v)
{
	float const k_lon0 = 11.5f;
	float const k_lat_min = -78.0f;
	float const k_lat_max = 85.0f;
	float const k_pad_u = 0.030f;
	float const k_pad_v = 0.025f;
	float const k_pi = 3.14159265358979323846f;
	float const k_x_max = 2.7206990463513265f; /* (sqrt(3)/2) * pi */

	float dlon = lon_deg - k_lon0 + 180.0f;
	while (dlon >= 360.0f) dlon -= 360.0f;
	while (dlon < 0.0f) dlon += 360.0f;
	dlon -= 180.0f;

	float clat = lat_deg;
	if (clat < k_lat_min) clat = k_lat_min;
	if (clat > k_lat_max) clat = k_lat_max;

	float lam = dlon * (k_pi / 180.0f);
	float phi = clat * (k_pi / 180.0f);
	float rad = (k_pi * k_pi) / 3.0f - phi * phi;
	if (rad < 0.0f) rad = 0.0f;
	float x = (3.0f / (2.0f * k_pi)) * lam * sqrtf(rad);

	float u = k_pad_u + ((x / k_x_max) * 0.5f + 0.5f) * (1.0f - 2.0f * k_pad_u);
	float v = k_pad_v + ((k_lat_max - clat) / (k_lat_max - k_lat_min)) * (1.0f - 2.0f * k_pad_v);
	if (u < 0.0f) u = 0.0f; if (u > 1.0f) u = 1.0f;
	if (v < 0.0f) v = 0.0f; if (v > 1.0f) v = 1.0f;
	if (out_u) *out_u = u;
	if (out_v) *out_v = v;
}

bool oh2_parse_population_json(std::string const &json, int *out_total, std::vector<oh2_pop_dot> *out_dots);
void oh2_ui_set_mp_menu_active(bool active);
void oh2_mp_set_bungie_logo_quad(void const *vk_quad_cmd_ptr);
void oh2_mp_and_map_render_overlays(float viewport_w, float viewport_h);

#endif // __OPENH2_MASTER_BROWSER_H__
