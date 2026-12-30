#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "master_browser.h"
#include "ares_live_client.h"
#include "ed25519.h"
#include "http_client.h"
#include "mp_sync.h"
#include "port/port_runtime.h"
#include "port/mcc_content.h"
#include "port_version.h"
#include "../platform/faberlive_profile.h"
#include "../rasterizer/vulkan/vk_renderer.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <algorithm>
#include <map>
#include <math.h>
#include <memory>
#include <set>
#include <string>
#include <vector>

/* ---------- Minimal JSON parser & serializer (no external deps) */

namespace {

struct jval
{
	enum kind_t { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } kind = J_NULL;
	bool b = false;
	double num = 0.0;
	std::string str;
	std::vector<jval> arr;
	std::map<std::string, jval> obj;

	jval const *get(std::string const &k) const
	{
		if (kind != J_OBJ) return nullptr;
		auto it = obj.find(k);
		return it == obj.end() ? nullptr : &it->second;
	}
	bool has(std::string const &k) const { return get(k) != nullptr; }
	std::string as_str(std::string const &def = "") const { return kind == J_STR ? str : def; }
	int as_int(int def = 0) const { return kind == J_NUM ? (int)num : def; }
	int64_t as_i64(int64_t def = 0) const { return kind == J_NUM ? (int64_t)num : def; }
	bool as_bool(bool def = false) const { return kind == J_BOOL ? b : def; }
};

class json_parser
{
public:
	explicit json_parser(std::string const &src) : s_(src), p_(0) {}
	bool parse(jval &out)
	{
		ws();
		if (!parse_val(out)) return false;
		ws();
		return p_ == s_.size();
	}

private:
	std::string const &s_;
	size_t p_;

	void ws() { while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) p_++; }
	bool peek(char c) const { return p_ < s_.size() && s_[p_] == c; }
	bool eat(char c) { if (peek(c)) { p_++; return true; } return false; }

	bool parse_str(std::string &out)
	{
		if (!eat('"')) return false;
		out.clear();
		while (p_ < s_.size())
		{
			char c = s_[p_++];
			if (c == '"') return true;
			if (c == '\\')
			{
				if (p_ >= s_.size()) return false;
				char e = s_[p_++];
				switch (e)
				{
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u':
					if (p_ + 4 > s_.size()) return false;
					{
						unsigned int cp = 0;
						for (int i = 0; i < 4; i++)
						{
							char h = s_[p_++];
							cp <<= 4;
							if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
							else if (h >= 'a' && h <= 'f') cp |= (unsigned)(10 + h - 'a');
							else if (h >= 'A' && h <= 'F') cp |= (unsigned)(10 + h - 'A');
							else return false;
						}
						out.push_back(cp < 128 ? (char)cp : '?');
					}
					break;
				default: out.push_back(e); break;
				}
			}
			else
			{
				out.push_back(c);
			}
		}
		return false;
	}

	bool parse_val(jval &out, int depth = 0)
	{
		if (depth > 32) return false;
		ws();
		if (p_ >= s_.size()) return false;
		char c = s_[p_];
		if (c == '{')
		{
			p_++;
			out = jval{};
			out.kind = jval::J_OBJ;
			ws();
			if (eat('}')) return true;
			for (;;)
			{
				ws();
				std::string k;
				if (!parse_str(k)) return false;
				ws();
				if (!eat(':')) return false;
				jval v;
				if (!parse_val(v, depth + 1)) return false;
				out.obj[k] = std::move(v);
				ws();
				if (eat('}')) return true;
				if (!eat(',')) return false;
			}
		}
		if (c == '[')
		{
			p_++;
			out = jval{};
			out.kind = jval::J_ARR;
			ws();
			if (eat(']')) return true;
			for (;;)
			{
				jval v;
				if (!parse_val(v, depth + 1)) return false;
				out.arr.push_back(std::move(v));
				ws();
				if (eat(']')) return true;
				if (!eat(',')) return false;
			}
		}
		if (c == '"')
		{
			out = jval{};
			out.kind = jval::J_STR;
			return parse_str(out.str);
		}
		if (c == 't' && s_.compare(p_, 4, "true") == 0) { p_ += 4; out = jval{}; out.kind = jval::J_BOOL; out.b = true; return true; }
		if (c == 'f' && s_.compare(p_, 5, "false") == 0) { p_ += 5; out = jval{}; out.kind = jval::J_BOOL; out.b = false; return true; }
		if (c == 'n' && s_.compare(p_, 4, "null") == 0) { p_ += 4; out = jval{}; out.kind = jval::J_NULL; return true; }
		if (c == '-' || (c >= '0' && c <= '9'))
		{
			char const *start = s_.c_str() + p_;
			char *end = nullptr;
			double v = strtod(start, &end);
			if (end == start) return false;
			p_ = (size_t)(end - s_.c_str());
			out = jval{};
			out.kind = jval::J_NUM;
			out.num = v;
			return true;
		}
		return false;
	}
};

static std::string json_escape(std::string const &s)
{
	std::string out;
	out.reserve(s.size() + 2);
	out.push_back('"');
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (c >= 0x20 && c < 0x7f) out.push_back((char)c);
			else out.push_back('?');
			break;
		}
	}
	out.push_back('"');
	return out;
}

static std::string trim_slash(std::string url)
{
	while (!url.empty() && url.back() == '/') url.pop_back();
	return url;
}

static std::string sanitize_ascii(char const *src, size_t max_len)
{
	std::string out;
	if (!src) return out;
	for (size_t i = 0; i < max_len && src[i]; i++)
	{
		unsigned char c = (unsigned char)src[i];
		out.push_back((c >= 0x20 && c < 0x7f) ? (char)c : '?');
	}
	return out;
}

static void put_be16(std::vector<uint8_t> &v, uint16_t x)
{
	v.push_back((uint8_t)(x >> 8));
	v.push_back((uint8_t)(x & 0xFF));
}

static void put_be32(std::vector<uint8_t> &v, uint32_t x)
{
	v.push_back((uint8_t)(x >> 24));
	v.push_back((uint8_t)((x >> 16) & 0xFF));
	v.push_back((uint8_t)((x >> 8) & 0xFF));
	v.push_back((uint8_t)(x & 0xFF));
}

static uint16_t get_be16(uint8_t const *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32(uint8_t const *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool parse_pubkey_text(std::string text, uint8_t out_pub[32])
{
	while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) text.erase(text.begin());
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) text.pop_back();
	for (char &c : text) c = (char)tolower((unsigned char)c);
	if (text.compare(0, 8, "ed25519:") == 0) text = text.substr(8);
	return oh2_hex_decode(text, out_pub, 32);
}

static bool load_operator_seed(char const *arg, uint8_t out_seed32[32])
{
	if (!arg || !arg[0]) return false;
	std::string s(arg);
	if (oh2_hex_decode(s, out_seed32, 32)) return true;

	FILE *fp = fopen(arg, "r");
	if (!fp) return false;
	char line[256] = {};
	bool ok = false;
	while (fgets(line, sizeof(line), fp))
	{
		char *hash = strchr(line, '#');
		if (hash) *hash = '\0';
		std::string t(line);
		while (!t.empty() && isspace((unsigned char)t.front())) t.erase(t.begin());
		while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back();
		if (!t.empty())
		{
			ok = oh2_hex_decode(t, out_seed32, 32);
			break;
		}
	}
	fclose(fp);
	return ok;
}

static std::string build_auth_header(
	uint8_t const seed32[32],
	char const *master_key_id,
	char const *method,
	char const *path,
	void const *body,
	size_t body_len)
{
	uint8_t pub[32];
	char pub_key_id[17];
	oh2_ed25519_public_key(seed32, pub);
	oh2_ed25519_key_id(pub, pub_key_id);

	uint8_t nonce_bytes[16];
	oh2_random_bytes(nonce_bytes, 16);
	std::string nonce_hex = oh2_hex_encode(nonce_bytes, 16);

	uint8_t body_hash[32];
	oh2_sha256(body ? body : "", body_len, body_hash);
	std::string body_hash_hex = oh2_hex_encode(body_hash, 32);

	int64_t ts = (int64_t)time(nullptr);
	char ts_buf[32];
	_snprintf_s(ts_buf, sizeof(ts_buf), _TRUNCATE, "%lld", (long long)ts);

	std::string canonical = std::string("OpenCE-Master-v1\n") +
		master_key_id + "\n" +
		method + "\n" +
		path + "\n" +
		ts_buf + "\n" +
		nonce_hex + "\n" +
		body_hash_hex;

	uint8_t sig[64];
	oh2_ed25519_sign(seed32, canonical.data(), canonical.size(), sig);
	std::string sig_b64 = oh2_base64_encode(sig, 64);

	return std::string("OpenCE-Ed25519 keyid=") + pub_key_id +
		", ts=" + ts_buf +
		", nonce=" + nonce_hex +
		", sig=" + sig_b64;
}

static bool parse_host_port(char const *addr, std::string &out_host, uint16_t &out_port)
{
	if (!addr || !addr[0]) return false;
	std::string s(addr);
	size_t colon = s.rfind(':');
	if (colon == std::string::npos || colon == 0 || colon + 1 >= s.size()) return false;
	out_host = s.substr(0, colon);
	long p = strtol(s.c_str() + colon + 1, nullptr, 10);
	if (p < 1 || p > 65535) return false;
	out_port = (uint16_t)p;
	return true;
}

static bool ensure_wsa(void)
{
	static bool s_started = false;
	if (s_started) return true;
	WSADATA wsa = {};
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
	s_started = true;
	return true;
}

static bool fetch_master_info(char const *master_url, char const *pinned_key, uint8_t out_pub[32], char out_key_id[17], std::string &out_err)
{
	std::string base = trim_slash(master_url ? master_url : "");
	if (base.empty()) { out_err = "empty master URL"; return false; }

	bool have_pin = false;
	uint8_t pin_pub[32] = {};
	if (pinned_key && pinned_key[0])
	{
		if (!parse_pubkey_text(pinned_key, pin_pub))
		{
			out_err = "invalid --master-key format (expected ed25519:<64hex>)";
			return false;
		}
		if (oh2_ed25519_is_small_order(pin_pub))
		{
			out_err = "master key has small order";
			return false;
		}
		have_pin = true;
	}

	oh2_http_response resp;
	std::string url = base + "/v1/master";
	if (oh2_http_request("GET", url.c_str(), nullptr, nullptr, 0, &resp, 4000) && resp.status_code == 200)
	{
		jval root;
		if (json_parser(resp.body).parse(root))
		{
			jval const *m = root.get("master");
			if (m)
			{
				std::string pk = m->get("public_key") ? m->get("public_key")->as_str() : "";
				uint8_t fetched_pub[32] = {};
				if (parse_pubkey_text(pk, fetched_pub) && !oh2_ed25519_is_small_order(fetched_pub))
				{
					if (have_pin && memcmp(pin_pub, fetched_pub, 32) != 0)
					{
						out_err = "master public key mismatch against pinned --master-key";
						return false;
					}
					memcpy(out_pub, have_pin ? pin_pub : fetched_pub, 32);
					oh2_ed25519_key_id(out_pub, out_key_id);
					return true;
				}
			}
		}
	}

	if (have_pin)
	{
		memcpy(out_pub, pin_pub, 32);
		oh2_ed25519_key_id(out_pub, out_key_id);
		return true;
	}

	out_err = "failed to fetch /v1/master and no --master-key provided";
	return false;
}

} // namespace

/* Binary "HL" listing codec moved to hl_listing.cpp so openh2_tests links it asset-free. */

/* ---------- Dedicated Server Engine */

struct s_dedicated_state
{
	bool active = false;
	SOCKET udp_sock = INVALID_SOCKET;
	uint16_t port = 11775;
	uint8_t op_seed[32] = {};
	uint8_t op_pub[32] = {};
	char op_key_id[17] = {};
	uint8_t host_seed[32] = {};
	uint8_t host_pub[32] = {};
	char host_key_id[17] = {};
	uint8_t listing_token[16] = {};
	char server_id[17] = {};
	std::string master_url;
	uint8_t master_pub[32] = {};
	char master_key_id[17] = {};
	bool master_ready = false;
	bool native_tu15_started = false;
	DWORD tu15_last_try_ms = 0;
	int tu15_try_count = 0;
	bool is_coop = false;
	int difficulty = 1;
	uint32_t sequence = 0;
	uint32_t serial = 0;
	DWORD last_publish_ms = 0;
	int connected_clients = 0;
	int max_players = 16;
	int publishes = 0;
	int probes_answered = 0;
	int pings_answered = 0;
	int joins_accepted = 0;
	oh2_udp_rate_limiter rl_probe = {};
	oh2_udp_rate_limiter rl_ping = {};
	oh2_udp_rate_limiter rl_join = {};
};

static s_dedicated_state g_ded;

static char const *dedicated_effective_map(port_config const *pcfg)
{
	if (!pcfg) return "";
	if (pcfg->current_map[0])
	{
		/* Before main_loop finishes switching from mainmenu to the configured --map, report the target map. */
		if (pcfg->dedicated && pcfg->initial_map[0] &&
			_stricmp(pcfg->current_map, "mainmenu") == 0 &&
			_stricmp(pcfg->initial_map, "mainmenu") != 0)
		{
			return pcfg->initial_map;
		}
		return pcfg->current_map;
	}
	return pcfg->initial_map[0] ? pcfg->initial_map : "";
}

static bool dedicated_publish(bool closing)
{
	if (!g_ded.master_ready || g_ded.master_url.empty()) return false;
	port_config const *pcfg = port_get_config();
	char const *map_name = dedicated_effective_map(pcfg);
	char const *variant = (pcfg && pcfg->variant_name[0]) ? pcfg->variant_name : "slayer";
	char const *srv_name = (pcfg && pcfg->server_name[0]) ? pcfg->server_name : "FaberH2 Dedicated Server";
	char const *instance = (pcfg && pcfg->instance_name[0]) ? pcfg->instance_name : "main";

	g_ded.sequence++;
	g_ded.serial++;
	uint8_t flags = (uint8_t)(k_listing_flag_open | k_listing_flag_dedicated);
	if (closing) flags |= (uint8_t)k_listing_flag_closed;

	std::vector<uint8_t> listing = oh2_listing_make(
		g_ded.host_seed,
		oh2_net_get_effective_master_version(),
		flags,
		g_ded.sequence,
		(uint32_t)time(nullptr),
		g_ded.listing_token,
		(uint8_t)std::min(g_ded.connected_clients, 255),
		(uint8_t)g_ded.max_players,
		1, /* slayer/engine id */
		srv_name,
		map_name,
		variant,
		k_openh2_game_id_openh2);

	std::string listing_b64 = oh2_base64_encode(listing.data(), listing.size());
	std::string body = "{";
	body += "\"protocol\":" + std::to_string(k_openh2_master_protocol);
	body += ",\"game_id\":" + std::to_string(k_openh2_game_id_openh2);
	body += ",\"instance\":" + json_escape(instance);
	body += ",\"listing\":" + json_escape(listing_b64);
	body += ",\"variant\":" + json_escape(variant);
	body += ",\"dedicated\":true";
	body += ",\"content\":";
	body += (mcc_content_is_active() && oh2_map_source_get() == k_oh2_map_source_mcc) ? "\"mcc\"" : "\"xbox\"";
	body += ",\"build\":" + json_escape(OPENH2_VERSION_STRING);
	body += ",\"region\":\"us\"";
	body += ",\"tunnel_port\":" + std::to_string(g_ded.port);
	body += ",\"serial\":" + std::to_string(g_ded.serial);
	if (pcfg && pcfg->public_address[0])
	{
		body += ",\"address\":" + json_escape(pcfg->public_address);
	}
	if (closing) body += ",\"closed\":true";
	body += "}";

	std::string path = std::string("/v1/servers/") + g_ded.server_id;
	std::string url = trim_slash(g_ded.master_url) + path;
	std::string auth = build_auth_header(g_ded.op_seed, g_ded.master_key_id, "PUT", path.c_str(), body.data(), body.size());
	std::string hdrs = "Content-Type: application/json\r\nAuthorization: " + auth + "\r\n";

	oh2_http_response resp;
	bool ok = oh2_http_request("PUT", url.c_str(), hdrs.c_str(), body.data(), body.size(), &resp, closing ? 3000 : 5000);
	if (ok && (resp.status_code == 200 || resp.status_code == 202))
	{
		g_ded.publishes++;
		port_log("dedicated: publish %s -> HTTP %d (server_id=%s, game_id=%d, map='%s', players=%d/%d)",
			closing ? "CLOSE" : "OK", resp.status_code, g_ded.server_id, k_openh2_game_id_openh2,
			map_name, g_ded.connected_clients, g_ded.max_players);
		return true;
	}
	port_log("dedicated: publish failed (ok=%d, status=%d, body=%s)", (int)ok, resp.status_code, resp.body.c_str());
	return false;
}

static bool dedicated_delete(void)
{
	if (!g_ded.master_ready || g_ded.master_url.empty()) return false;
	std::string path = std::string("/v1/servers/") + g_ded.server_id;
	std::string url = trim_slash(g_ded.master_url) + path;
	std::string auth = build_auth_header(g_ded.op_seed, g_ded.master_key_id, "DELETE", path.c_str(), "", 0);
	std::string hdrs = "Authorization: " + auth + "\r\n";
	oh2_http_response resp;
	bool ok = oh2_http_request("DELETE", url.c_str(), hdrs.c_str(), nullptr, 0, &resp, 3000);
	port_log("dedicated: master DELETE %s -> ok=%d HTTP %d", g_ded.server_id, (int)ok, resp.status_code);
	return ok && resp.status_code == 200;
}

static void dedicated_send_signed_reply(SOCKET s, sockaddr_in const *to, int tolen, char const *magic, uint8_t const nonce8[8], std::string const &json)
{
	/* Wire format: magic(8) | nonce(8) | json_len(u16 BE) | json | sig(64) | host_pub(32) */
	std::vector<uint8_t> pkt;
	pkt.reserve(8 + 8 + 2 + json.size() + 64 + 32);
	pkt.insert(pkt.end(), magic, magic + 8);
	pkt.insert(pkt.end(), nonce8, nonce8 + 8);
	put_be16(pkt, (uint16_t)json.size());
	pkt.insert(pkt.end(), json.begin(), json.end());
	uint8_t sig[64];
	oh2_ed25519_sign(g_ded.host_seed, pkt.data(), pkt.size(), sig);
	pkt.insert(pkt.end(), sig, sig + 64);
	pkt.insert(pkt.end(), g_ded.host_pub, g_ded.host_pub + 32);
	sendto(s, (char const *)pkt.data(), (int)pkt.size(), 0, (sockaddr const *)to, tolen);
}

bool oh2_dedicated_start(void)
{
	if (g_ded.active) return true;
	g_ded = s_dedicated_state{};
	if (!ensure_wsa())
	{
		port_log("dedicated: WSAStartup failed");
		return false;
	}

	port_config const *pcfg = port_get_config();
	g_ded.port = (pcfg && pcfg->listen_port) ? pcfg->listen_port : 11775;

	if (!load_operator_seed(pcfg ? pcfg->operator_key : nullptr, g_ded.op_seed))
	{
		oh2_random_bytes(g_ded.op_seed, 32);
		port_log("dedicated: generated ephemeral operator key");
	}
	oh2_ed25519_public_key(g_ded.op_seed, g_ded.op_pub);
	oh2_ed25519_key_id(g_ded.op_pub, g_ded.op_key_id);

	oh2_random_bytes(g_ded.host_seed, 32);
	oh2_ed25519_public_key(g_ded.host_seed, g_ded.host_pub);
	oh2_ed25519_key_id(g_ded.host_pub, g_ded.host_key_id);
	oh2_random_bytes(g_ded.listing_token, 16);

	char const *instance = (pcfg && pcfg->instance_name[0]) ? pcfg->instance_name : "main";
	oh2_ed25519_server_id(g_ded.op_key_id, instance, g_ded.server_id);

	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
	{
		port_log("dedicated: UDP socket() failed (err=%d)", WSAGetLastError());
		return false;
	}
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.S_un.S_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(g_ded.port);
	if (bind(s, (sockaddr const *)&addr, sizeof(addr)) != 0)
	{
		port_log("dedicated: UDP bind(port=%u) failed (err=%d)", (unsigned)g_ded.port, WSAGetLastError());
		closesocket(s);
		return false;
	}
	g_ded.udp_sock = s;
	g_ded.active = true;
	g_ded.native_tu15_started = false;
	g_ded.tu15_last_try_ms = 0;
	g_ded.tu15_try_count = 0;
	g_ded.is_coop = (pcfg && (_stricmp(pcfg->game_mode, "coop") == 0 || _stricmp(pcfg->game_mode, "co-op") == 0));
	g_ded.difficulty = (pcfg && pcfg->difficulty >= 0 && pcfg->difficulty <= 3) ? (int)pcfg->difficulty : 1;
	{
		int cap = g_ded.is_coop ? ((pcfg && pcfg->xbox_authentic) ? 2 : 8) : 16;
		int want = (pcfg && pcfg->max_players >= 2) ? pcfg->max_players : cap;
		if (want > cap) want = cap;
		g_ded.max_players = want;
	}
	oh2_mp_server_reset();
	oh2_mp_server_set_require_join_token(true);

	port_log("dedicated: listening UDP on port %u (game_port=%u, operator_key_id=%s, host_key_id=%s, server_id=%s)",
		(unsigned)g_ded.port, (unsigned)(g_ded.port + 1), g_ded.op_key_id, g_ded.host_key_id, g_ded.server_id);

	if (pcfg && pcfg->master_url[0])
	{
		g_ded.master_url = trim_slash(pcfg->master_url);
		std::string err;
		if (fetch_master_info(g_ded.master_url.c_str(), pcfg->master_key, g_ded.master_pub, g_ded.master_key_id, err))
		{
			g_ded.master_ready = true;
			port_log("dedicated: connected to master %s (master_key_id=%s)", g_ded.master_url.c_str(), g_ded.master_key_id);
			dedicated_publish(false);
			g_ded.last_publish_ms = GetTickCount();
		}
		else
		{
			port_log("dedicated: master init failed: %s", err.c_str());
		}
	}
	return true;
}

void oh2_dedicated_tick(void)
{
	if (!g_ded.active || g_ded.udp_sock == INVALID_SOCKET) return;
	port_config const *pcfg = port_get_config();
	char const *map_name = dedicated_effective_map(pcfg);
	char const *variant = (pcfg && pcfg->variant_name[0]) ? pcfg->variant_name : "slayer";
	char const *srv_name = (pcfg && pcfg->server_name[0]) ? pcfg->server_name : "FaberH2 Dedicated Server";
#if !defined(OPENH2_UNIT_TEST)
	if (!g_ded.native_tu15_started && g_ded.tu15_try_count < 5)
	{
		DWORD now_t = GetTickCount();
		if (g_ded.tu15_last_try_ms == 0 || (DWORD)(now_t - g_ded.tu15_last_try_ms) >= 2000u)
		{
			g_ded.tu15_last_try_ms = now_t ? now_t : 1u;
			g_ded.tu15_try_count++;
			if (oh2_native_session_host_start_ex(map_name, variant, srv_name, g_ded.is_coop, g_ded.difficulty, g_ded.max_players))
			{
				if (oh2_native_session_get_info(nullptr, nullptr, nullptr))
				{
					g_ded.native_tu15_started = true;
				}
			}
		}
	}
#endif

	uint8_t buf[1500];
	for (int iter = 0; iter < 32; iter++)
	{
		sockaddr_in from = {};
		int from_len = sizeof(from);
		int n = recvfrom(g_ded.udp_sock, (char *)buf, sizeof(buf), 0, (sockaddr *)&from, &from_len);
		if (n <= 0) break;

		char ip_str[64] = {};
		inet_ntop(AF_INET, &from.sin_addr, ip_str, sizeof(ip_str));

		/* 1. OpenCE Master UDP Probe: "OPCE-PROBE"(10) | 0x01 | master_key_id(8) | nonce(16) = 35B */
		if (n == 35 && memcmp(buf, "OPCE-PROBE", 10) == 0 && buf[10] == 1)
		{
			if (!oh2_udp_rate_allow(&g_ded.rl_probe, from.sin_addr.S_un.S_addr, (uint32_t)GetTickCount(), 4u, 20u, 1000u))
			{
				continue;
			}
			uint8_t const *mkid = buf + 11;
			uint8_t mkid_expected[8] = {};
			if (!g_ded.master_ready || !oh2_hex_decode(g_ded.master_key_id, mkid_expected, 8) ||
				memcmp(mkid, mkid_expected, 8) != 0)
			{
				continue;
			}
			uint8_t const *nonce = buf + 19;
			uint8_t msg[5 + 8 + 16];
			memcpy(msg, "probe", 5);
			memcpy(msg + 5, mkid, 8);
			memcpy(msg + 13, nonce, 16);
			uint8_t sig[64];
			oh2_ed25519_sign(g_ded.op_seed, msg, sizeof(msg), sig);

			uint8_t ack[14 + 1 + 8 + 16 + 64]; /* 103B */
			memcpy(ack, "OPCE-PROBE-ACK", 14);
			ack[14] = 1;
			memcpy(ack + 15, mkid, 8);
			memcpy(ack + 23, nonce, 16);
			memcpy(ack + 39, sig, 64);
			sendto(g_ded.udp_sock, (char const *)ack, sizeof(ack), 0, (sockaddr const *)&from, from_len);
			g_ded.probes_answered++;
			port_log("dedicated: answered OPCE-PROBE from %s:%u (total=%d)", ip_str, (unsigned)ntohs(from.sin_port), g_ded.probes_answered);
		}
		/* 2. Client Ping: "OH2-PING"(8) | nonce(8) — never expose TU1.5 session_id/session_key here */
		else if (n >= 16 && memcmp(buf, "OH2-PING", 8) == 0)
		{
			if (!oh2_udp_rate_allow(&g_ded.rl_ping, from.sin_addr.S_un.S_addr, (uint32_t)GetTickCount(), 4u, 40u, 1000u))
			{
				continue;
			}
			uint16_t tu_port = (uint16_t)(g_ded.port + 1);
			bool has_tu15 = false;
#if !defined(OPENH2_UNIT_TEST)
			has_tu15 = oh2_native_session_get_info(nullptr, nullptr, &tu_port);
#endif
			std::string json = "{";
			json += "\"name\":" + json_escape(srv_name);
			json += ",\"map\":" + json_escape(map_name);
			json += ",\"variant\":" + json_escape(variant);
			json += ",\"mode\":" + std::string(g_ded.is_coop ? "\"coop\"" : "\"mp\"");
			json += ",\"difficulty\":" + std::to_string(g_ded.difficulty);
			json += ",\"players\":" + std::to_string(g_ded.connected_clients);
			json += ",\"max_players\":" + std::to_string(g_ded.max_players);
			json += ",\"game_id\":" + std::to_string(k_openh2_game_id_openh2);
			json += ",\"dedicated\":true";
			json += ",\"game_port\":" + std::to_string(tu_port);
			json += ",\"native_tu15\":" + std::string(has_tu15 ? "true" : "false");
			json += "}";
			dedicated_send_signed_reply(g_ded.udp_sock, &from, from_len, "OH2-PONG", buf + 8, json);
			g_ded.pings_answered++;
		}
		/* 3. Client Join: "OH2-JOIN"(8) | nonce(8) | player_name... */
		else if (n >= 16 && memcmp(buf, "OH2-JOIN", 8) == 0)
		{
			if (!oh2_udp_rate_allow(&g_ded.rl_join, from.sin_addr.S_un.S_addr, (uint32_t)GetTickCount(), 2u, 20u, 1000u))
			{
				continue;
			}
			int cur_players = oh2_mp_server_peer_count();
			if (cur_players < 0) cur_players = 0;
			if (cur_players >= g_ded.max_players)
			{
				std::string full_json = "{\"ok\":false,\"error\":\"server_full\",\"players\":" + std::to_string(cur_players) + ",\"max_players\":" + std::to_string(g_ded.max_players) + "}";
				dedicated_send_signed_reply(g_ded.udp_sock, &from, from_len, "OH2-JACK", buf + 8, full_json);
				continue;
			}
			uint64_t sync_token = oh2_mp_server_issue_join_token(from.sin_addr.S_un.S_addr);
			if (sync_token == 0)
			{
				continue;
			}
			uint8_t stok_be[8];
			for (int k = 0; k < 8; k++) stok_be[k] = (uint8_t)((sync_token >> (56 - k * 8)) & 0xFFu);
			std::string pname = (n > 16) ? sanitize_ascii((char const *)(buf + 16), (size_t)std::min(n - 16, 32)) : "Spartan";
			if (pname.size() > (size_t)(n - 16)) pname.resize((size_t)(n - 16));
			g_ded.connected_clients = cur_players;
			g_ded.joins_accepted++;
			uint8_t tu_sid[8] = {};
			uint8_t tu_skey[16] = {};
			uint16_t tu_port = (uint16_t)(g_ded.port + 1);
			bool has_tu15 = false;
#if !defined(OPENH2_UNIT_TEST)
			has_tu15 = oh2_native_session_get_info(tu_sid, tu_skey, &tu_port);
#endif
			std::string json = "{";
			json += "\"ok\":true";
			json += ",\"name\":" + json_escape(srv_name);
			json += ",\"map\":" + json_escape(map_name);
			json += ",\"variant\":" + json_escape(variant);
			json += ",\"mode\":" + std::string(g_ded.is_coop ? "\"coop\"" : "\"mp\"");
			json += ",\"difficulty\":" + std::to_string(g_ded.difficulty);
			json += ",\"game_port\":" + std::to_string(tu_port);
			json += ",\"sync_token\":" + json_escape(oh2_hex_encode(stok_be, 8));
			json += ",\"native_tu15\":" + std::string(has_tu15 ? "true" : "false");
			if (has_tu15)
			{
				json += ",\"session_id\":" + json_escape(oh2_hex_encode(tu_sid, 8));
				json += ",\"session_key\":" + json_escape(oh2_hex_encode(tu_skey, 16));
			}
			json += ",\"players\":" + std::to_string(g_ded.connected_clients);
			json += ",\"max_players\":" + std::to_string(g_ded.max_players);
			json += "}";
			dedicated_send_signed_reply(g_ded.udp_sock, &from, from_len, "OH2-JACK", buf + 8, json);
			port_log("dedicated: accepted OH2-JOIN from %s:%u player='%s' (native_tu15=%d, port=%u, players=%d/%d)",
				ip_str, (unsigned)ntohs(from.sin_port), pname.c_str(), (int)has_tu15, (unsigned)tu_port, g_ded.connected_clients, g_ded.max_players);
		}
		/* 4. Real-time UDP multiplayer state sync ("OH2S") */
		else if (oh2_mp_is_sync_packet(buf, (size_t)n))
		{
			oh2_mp_server_handle_packet((uintptr_t)g_ded.udp_sock, &from, from_len, buf, n);
		}
	}

	oh2_mp_server_tick((uintptr_t)g_ded.udp_sock);

	if (g_ded.master_ready && (GetTickCount() - g_ded.last_publish_ms >= 25000u))
	{
		g_ded.last_publish_ms = GetTickCount();
		dedicated_publish(false);
	}
}

void oh2_dedicated_shutdown(void)
{
	if (!g_ded.active) return;
	if (g_ded.master_ready)
	{
		dedicated_delete();
	}
	oh2_mp_server_shutdown();
	if (g_ded.udp_sock != INVALID_SOCKET)
	{
		closesocket(g_ded.udp_sock);
		g_ded.udp_sock = INVALID_SOCKET;
	}
	SecureZeroMemory(g_ded.op_seed, sizeof(g_ded.op_seed));
	SecureZeroMemory(g_ded.host_seed, sizeof(g_ded.host_seed));
	SecureZeroMemory(g_ded.listing_token, sizeof(g_ded.listing_token));
	port_log("dedicated: shutdown (publishes=%d, probes_answered=%d, pings=%d, joins=%d)",
		g_ded.publishes, g_ded.probes_answered, g_ded.pings_answered, g_ded.joins_accepted);
	g_ded.active = false;
}

/* ---------- Dedicated-Only Server Browser (ZERO P2P) */

bool oh2_browser_fetch_servers(
	char const *master_url,
	char const *pinned_master_key,
	std::vector<oh2_server_entry> *out_servers,
	oh2_browser_stats *out_stats)
{
	if (out_servers) out_servers->clear();
	oh2_browser_stats st = {};

	uint8_t master_pub[32] = {};
	char master_key_id[17] = {};
	if (!fetch_master_info(master_url, pinned_master_key, master_pub, master_key_id, st.error))
	{
		if (out_stats) *out_stats = st;
		return false;
	}
	st.master_key_id = master_key_id;

	std::string url = trim_slash(master_url) + "/v1/servers?game_id=" + std::to_string(k_openh2_game_id_openh2) + "&dedicated=1";
	oh2_http_response resp;
	if (!oh2_http_request("GET", url.c_str(), nullptr, nullptr, 0, &resp, 5000) || resp.status_code != 200)
	{
		st.error = "HTTP GET /v1/servers failed (status=" + std::to_string(resp.status_code) + ")";
		if (out_stats) *out_stats = st;
		return false;
	}

	/* Verify master Ed25519 signature over exact raw response bytes */
	if (resp.header_signature.compare(0, 8, "ed25519=") != 0)
	{
		st.error = "missing Signature: ed25519=... header";
		if (out_stats) *out_stats = st;
		return false;
	}
	if (resp.header_signature_key != master_key_id)
	{
		st.error = "Signature-Key header does not match master key_id";
		if (out_stats) *out_stats = st;
		return false;
	}
	std::vector<uint8_t> sig_bytes;
	if (!oh2_base64_decode(resp.header_signature.substr(8), sig_bytes) || sig_bytes.size() != 64 ||
		!oh2_ed25519_verify(master_pub, resp.body.data(), resp.body.size(), sig_bytes.data()))
	{
		st.error = "master Ed25519 response signature verification failed";
		if (out_stats) *out_stats = st;
		return false;
	}

	jval root;
	if (!json_parser(resp.body).parse(root))
	{
		st.error = "invalid JSON in /v1/servers response";
		if (out_stats) *out_stats = st;
		return false;
	}
	if (!root.get("protocol") || root.get("protocol")->as_int() != k_openh2_master_protocol)
	{
		st.error = "unsupported master protocol version";
		if (out_stats) *out_stats = st;
		return false;
	}
	jval const *m = root.get("master");
	if (!m || m->get("key_id") == nullptr || m->get("key_id")->as_str() != master_key_id)
	{
		st.error = "body master.key_id mismatch";
		if (out_stats) *out_stats = st;
		return false;
	}
	int64_t mtime = m->get("time") ? m->get("time")->as_i64() : 0;
	int64_t now = (int64_t)time(nullptr);
	if (mtime == 0 || llabs(now - mtime) > 300)
	{
		st.error = "stale master response timestamp";
		if (out_stats) *out_stats = st;
		return false;
	}
	if (!resp.header_signature_time.empty() && strtoll(resp.header_signature_time.c_str(), nullptr, 10) != mtime)
	{
		st.error = "Signature-Time header does not match body master.time";
		if (out_stats) *out_stats = st;
		return false;
	}
	st.master_sig_verified = true;

	jval const *servers = root.get("servers");
	if (servers && servers->kind == jval::J_ARR)
	{
		for (jval const &item : servers->arr)
		{
			if (item.kind != jval::J_OBJ) continue;

			/* Enforce game_id == OpenH2 (2) */
			int gid = item.has("game_id") ? item.get("game_id")->as_int() : k_openh2_game_id_opence;
			if (gid != k_openh2_game_id_openh2)
			{
				st.rejected_wrong_game++;
				continue;
			}

			/* STRICT NO-P2P RULE #1: JSON dedicated flag must be true */
			if (!item.has("dedicated") || !item.get("dedicated")->as_bool())
			{
				st.rejected_p2p++;
				continue;
			}

			/* STRICT NO-P2P RULE #2: Verify binary "HL" listing signature AND FlagDedicated bit */
			std::string lb64 = item.get("listing") ? item.get("listing")->as_str() : "";
			std::vector<uint8_t> lbytes;
			oh2_listing_info li;
			if (lb64.empty() || !oh2_base64_decode(lb64, lbytes) || !oh2_listing_parse_and_verify(lbytes.data(), lbytes.size(), &li))
			{
				st.rejected_bad_sig++;
				continue;
			}
			if (!li.is_dedicated)
			{
				st.rejected_p2p++;
				continue;
			}

			oh2_server_entry e;
			e.id = item.get("id") ? item.get("id")->as_str() : "";
			e.name = li.name;
			e.map = li.map;
			e.gametype = li.gametype;
			e.variant = item.get("variant") ? item.get("variant")->as_str() : li.gametype;
			e.address = item.get("address") ? item.get("address")->as_str() : "";
			e.region = item.get("region") ? item.get("region")->as_str() : "";
			e.game_id = gid;
			e.players = li.players;
			e.max_players = li.max_players;
			e.dedicated = true;
			e.reachable = item.get("reachable") ? item.get("reachable")->as_bool() : false;
			e.in_progress = (li.flags & k_listing_flag_in_progress) != 0;
			e.password = (li.flags & k_listing_flag_password) != 0;
			e.publisher_name = "";
			e.content_family = item.get("content") ? item.get("content")->as_str("xbox") : "xbox";
			jval const *pub = item.get("publisher");
			if (pub && pub->get("name")) e.publisher_name = pub->get("name")->as_str();
			char hkid[17];
			oh2_ed25519_key_id(li.host_pub, hkid);
			e.host_key_id = hkid;

			if (out_servers) out_servers->push_back(std::move(e));
			st.accepted++;
		}
	}

	if (out_stats) *out_stats = st;
	return true;
}

/* ---------- Direct UDP Client Connect */

static bool verify_signed_reply(
	uint8_t const *buf,
	int len,
	char const *expected_magic,
	uint8_t const nonce8[8],
	jval *out_json,
	char out_host_key_id[17],
	char const *expected_host_key_id = nullptr)
{
	if (!buf || len < 8 + 8 + 2 + 64 + 32) return false;
	if (memcmp(buf, expected_magic, 8) != 0) return false;
	if (memcmp(buf + 8, nonce8, 8) != 0) return false;
	uint16_t jlen = get_be16(buf + 16);
	size_t payload_end = 18 + (size_t)jlen;
	if (payload_end + 64 + 32 != (size_t)len) return false;
	uint8_t const *sig = buf + payload_end;
	uint8_t const *pub = buf + payload_end + 64;
	if (oh2_ed25519_is_small_order(pub)) return false;
	if (!oh2_ed25519_verify(pub, buf, payload_end, sig)) return false;

	char computed_id[17] = {};
	oh2_ed25519_key_id(pub, computed_id);
	if (expected_host_key_id && expected_host_key_id[0] &&
		_stricmp(computed_id, expected_host_key_id) != 0)
	{
		return false;
	}

	std::string jstr((char const *)(buf + 18), (size_t)jlen);
	if (out_json && !json_parser(jstr).parse(*out_json)) return false;
	if (out_host_key_id) memcpy(out_host_key_id, computed_id, 17);
	return true;
}

static bool is_safe_join_name(std::string const &s)
{
	if (s.empty() || s.size() > 63 || s[0] == '.' || s[0] == ' ') return false;
	for (size_t i = 0; i < s.size(); i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' '))
			return false;
	}
	return true;
}

bool oh2_client_connect_udp(char const *address_port, char const *player_name, oh2_join_result *out, char const *expected_host_key_id)
{
	if (out) *out = oh2_join_result{};
	if (!ensure_wsa()) { if (out) out->error = "WSAStartup failed"; return false; }

	std::string host;
	uint16_t port = 0;
	if (!parse_host_port(address_port, host, port))
	{
		if (out) out->error = "invalid address (expected ip:port)";
		return false;
	}

	sockaddr_in dst = {};
	dst.sin_family = AF_INET;
	dst.sin_port = htons(port);
	if (inet_pton(AF_INET, host.c_str(), &dst.sin_addr) != 1)
	{
		if (out) out->error = "invalid IPv4 address";
		return false;
	}

	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) { if (out) out->error = "socket() failed"; return false; }
	DWORD rcv_to = 500;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char const *)&rcv_to, sizeof(rcv_to));

	/* 1. OH2-PING */
	uint8_t ping_nonce[8];
	oh2_random_bytes(ping_nonce, 8);
	uint8_t ping_pkt[16];
	memcpy(ping_pkt, "OH2-PING", 8);
	memcpy(ping_pkt + 8, ping_nonce, 8);
	DWORD t0 = GetTickCount();
	sendto(s, (char const *)ping_pkt, sizeof(ping_pkt), 0, (sockaddr const *)&dst, sizeof(dst));

	uint8_t rx[1500];
	sockaddr_in from = {};
	int from_len = sizeof(from);
	int rtt_ms = 0;
	jval pong_json;
	char hkid[17] = {};
	int n = recvfrom(s, (char *)rx, sizeof(rx), 0, (sockaddr *)&from, &from_len);
	if (n > 0 &&
		from.sin_family == AF_INET &&
		from.sin_addr.S_un.S_addr == dst.sin_addr.S_un.S_addr &&
		from.sin_port == dst.sin_port &&
		verify_signed_reply(rx, n, "OH2-PONG", ping_nonce, &pong_json, hkid, expected_host_key_id))
	{
		rtt_ms = (int)(GetTickCount() - t0);
		port_log("client: OH2-PONG from %s (%dms, host_key=%s, map='%s', players=%d/%d)",
			address_port, rtt_ms, hkid,
			pong_json.get("map") ? pong_json.get("map")->as_str().c_str() : "?",
			pong_json.get("players") ? pong_json.get("players")->as_int() : 0,
			pong_json.get("max_players") ? pong_json.get("max_players")->as_int() : 16);
	}

	/* 2. OH2-JOIN */
	std::string pname = sanitize_ascii(player_name ? player_name : "Spartan", 32);
	uint8_t join_nonce[8];
	oh2_random_bytes(join_nonce, 8);
	std::vector<uint8_t> join_pkt(16 + pname.size());
	memcpy(join_pkt.data(), "OH2-JOIN", 8);
	memcpy(join_pkt.data() + 8, join_nonce, 8);
	if (!pname.empty()) memcpy(join_pkt.data() + 16, pname.data(), pname.size());

	bool joined = false;
	jval jack_json;
	DWORD deadline = GetTickCount() + 2000u;
	while ((int32_t)(deadline - GetTickCount()) > 0)
	{
		sendto(s, (char const *)join_pkt.data(), (int)join_pkt.size(), 0, (sockaddr const *)&dst, sizeof(dst));
		from_len = sizeof(from);
		n = recvfrom(s, (char *)rx, sizeof(rx), 0, (sockaddr *)&from, &from_len);
		if (n > 0 &&
			from.sin_family == AF_INET &&
			from.sin_addr.S_un.S_addr == dst.sin_addr.S_un.S_addr &&
			from.sin_port == dst.sin_port &&
			verify_signed_reply(rx, n, "OH2-JACK", join_nonce, &jack_json, hkid, expected_host_key_id))
		{
			joined = jack_json.get("ok") && jack_json.get("ok")->as_bool();
			break;
		}
	}
	closesocket(s);

	if (!joined)
	{
		if (out) out->error = "no verified OH2-JOIN-ACK from " + std::string(address_port);
		return false;
	}

	if (out)
	{
		std::string map_str = jack_json.get("map") ? jack_json.get("map")->as_str("") : "";
		if (!map_str.empty() && !oh2_net_is_safe_map_name(map_str.c_str()))
		{
			out->ok = false;
			out->error = "unsafe map name in OH2-JOIN-ACK";
			return false;
		}
		std::string var_str = jack_json.get("variant") ? jack_json.get("variant")->as_str("slayer") : "slayer";
		if (!oh2_net_is_safe_variant_name(var_str.c_str()))
		{
			var_str = "slayer";
		}

		out->ok = true;
		out->rtt_ms = rtt_ms;
		out->game_port = (uint16_t)(jack_json.get("game_port") ? jack_json.get("game_port")->as_int(port + 1) : port + 1);
		out->map = map_str;
		out->variant = var_str;
		out->server_name = jack_json.get("name") ? jack_json.get("name")->as_str("") : "";
		out->host_key_id = hkid;
		out->players = jack_json.get("players") ? jack_json.get("players")->as_int(1) : 1;
		out->max_players = jack_json.get("max_players") ? jack_json.get("max_players")->as_int(16) : 16;
		out->is_coop = jack_json.get("mode") && jack_json.get("mode")->as_str("") == "coop";
		out->difficulty = jack_json.get("difficulty") ? jack_json.get("difficulty")->as_int(1) : 1;
		if (out->difficulty < 0 || out->difficulty > 3) out->difficulty = 1;
		out->sync_token = 0;
		if (jack_json.get("sync_token"))
		{
			uint8_t stok_be[8] = {};
			if (oh2_hex_decode(jack_json.get("sync_token")->as_str(""), stok_be, 8))
			{
				uint64_t tok = 0;
				for (int k = 0; k < 8; k++) tok = (tok << 8) | (uint64_t)stok_be[k];
				out->sync_token = tok;
			}
		}
		out->native_tu15 = false;
		if (jack_json.get("native_tu15") && jack_json.get("native_tu15")->as_bool())
		{
			std::string sid_hex = jack_json.get("session_id") ? jack_json.get("session_id")->as_str("") : "";
			std::string skey_hex = jack_json.get("session_key") ? jack_json.get("session_key")->as_str("") : "";
			if (oh2_hex_decode(sid_hex, out->session_id, 8) && oh2_hex_decode(skey_hex, out->session_key, 16))
			{
				out->native_tu15 = true;
			}
		}
	}
	port_log("client: verified OH2-JOIN-ACK from %s (host_key=%s, map='%s', variant='%s', native_tu15=%d, game_port=%u, rtt=%dms)",
		address_port, hkid,
		out ? out->map.c_str() : "",
		out ? out->variant.c_str() : "slayer",
		(int)(out ? out->native_tu15 : false),
		(unsigned)(out ? out->game_port : port + 1),
		rtt_ms);
	return true;
}

uint16_t oh2_net_get_effective_master_version(void)
{
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->master_network_version != 0)
		return pcfg->master_network_version;
	return k_openh2_network_version;
}

/* ---------- In-Game Listen Host (native TU1.5 squad + OH2-PING/JOIN UDP responder) */

struct s_listen_host_state
{
	bool active = false;
	SOCKET udp_sock = INVALID_SOCKET;
	uint16_t listen_port = 11775;
	uint8_t host_seed[32] = {};
	uint8_t host_pub[32] = {};
	std::string map_name;
	std::string variant_name;
	std::string server_name;
	oh2_udp_rate_limiter rl_ping = {};
	oh2_udp_rate_limiter rl_join = {};
};

static s_listen_host_state g_listen_host;

static void listen_send_signed(SOCKET s, sockaddr_in const *to, int tolen, char const *magic, uint8_t const nonce8[8], std::string const &json)
{
	std::vector<uint8_t> pkt;
	pkt.reserve(8 + 8 + 2 + json.size() + 64 + 32);
	pkt.insert(pkt.end(), magic, magic + 8);
	pkt.insert(pkt.end(), nonce8, nonce8 + 8);
	put_be16(pkt, (uint16_t)json.size());
	pkt.insert(pkt.end(), json.begin(), json.end());
	uint8_t sig[64];
	oh2_ed25519_sign(g_listen_host.host_seed, pkt.data(), pkt.size(), sig);
	pkt.insert(pkt.end(), sig, sig + 64);
	pkt.insert(pkt.end(), g_listen_host.host_pub, g_listen_host.host_pub + 32);
	sendto(s, (char const *)pkt.data(), (int)pkt.size(), 0, (sockaddr const *)to, tolen);
}

bool oh2_listen_host_start(char const *map_name, char const *variant_name, char const *server_name)
{
	if (g_listen_host.active) return true;
	if (!ensure_wsa()) return false;
	port_config const *pcfg = port_get_config();
	g_listen_host = s_listen_host_state{};
	g_listen_host.listen_port = (pcfg && pcfg->listen_port) ? pcfg->listen_port : 11775;
	g_listen_host.map_name = (map_name && map_name[0]) ? map_name : ((pcfg && pcfg->current_map[0]) ? pcfg->current_map : "lockout");
	g_listen_host.variant_name = (variant_name && variant_name[0]) ? variant_name : "slayer";
	g_listen_host.server_name = (server_name && server_name[0]) ? server_name : ((pcfg && pcfg->player_name[0]) ? std::string(pcfg->player_name) + "'s Lobby" : "FaberH2 Lobby");

	oh2_random_bytes(g_listen_host.host_seed, 32);
	oh2_ed25519_public_key(g_listen_host.host_seed, g_listen_host.host_pub);

	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) return false;
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.S_un.S_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(g_listen_host.listen_port);
	if (bind(s, (sockaddr const *)&addr, sizeof(addr)) != 0)
	{
		closesocket(s);
		return false;
	}
	g_listen_host.udp_sock = s;
	g_listen_host.active = true;
#if !defined(OPENH2_UNIT_TEST)
	oh2_native_session_host_start(g_listen_host.map_name.c_str(), g_listen_host.variant_name.c_str(), g_listen_host.server_name.c_str());
#endif
	port_log("listen-host: active on UDP %u (map='%s', variant='%s', name='%s')",
		(unsigned)g_listen_host.listen_port,
		g_listen_host.map_name.c_str(),
		g_listen_host.variant_name.c_str(),
		g_listen_host.server_name.c_str());
	return true;
}

void oh2_listen_host_stop(void)
{
	if (!g_listen_host.active) return;
	if (g_listen_host.udp_sock != INVALID_SOCKET)
	{
		closesocket(g_listen_host.udp_sock);
		g_listen_host.udp_sock = INVALID_SOCKET;
	}
	SecureZeroMemory(g_listen_host.host_seed, sizeof(g_listen_host.host_seed));
	g_listen_host.active = false;
	port_log("listen-host: stopped");
}

bool oh2_listen_host_is_active(void)
{
	return g_listen_host.active;
}

void oh2_listen_host_tick(void)
{
	if (!g_listen_host.active || g_listen_host.udp_sock == INVALID_SOCKET) return;
	uint8_t buf[1500];
	for (int iter = 0; iter < 16; iter++)
	{
		sockaddr_in from = {};
		int from_len = sizeof(from);
		int n = recvfrom(g_listen_host.udp_sock, (char *)buf, sizeof(buf), 0, (sockaddr *)&from, &from_len);
		if (n <= 0) break;
		if (n >= 16 && (memcmp(buf, "OH2-PING", 8) == 0 || memcmp(buf, "OH2-JOIN", 8) == 0))
		{
			bool is_join = (memcmp(buf, "OH2-JOIN", 8) == 0);
			uint32_t now_ms = (uint32_t)GetTickCount();
			if (is_join)
			{
				if (!oh2_udp_rate_allow(&g_listen_host.rl_join, from.sin_addr.S_un.S_addr, now_ms, 2u, 20u, 1000u)) continue;
			}
			else
			{
				if (!oh2_udp_rate_allow(&g_listen_host.rl_ping, from.sin_addr.S_un.S_addr, now_ms, 4u, 40u, 1000u)) continue;
			}
			uint8_t tu_sid[8] = {};
			uint8_t tu_skey[16] = {};
			uint16_t tu_port = 1000;
			bool has_tu15 = false;
#if !defined(OPENH2_UNIT_TEST)
			has_tu15 = oh2_native_session_get_info(is_join ? tu_sid : nullptr, is_join ? tu_skey : nullptr, &tu_port);
#endif
			std::string json = is_join ? "{\"ok\":true" : "{";
			if (is_join) json += ",\"name\":" + json_escape(g_listen_host.server_name);
			else json += "\"name\":" + json_escape(g_listen_host.server_name);
			json += ",\"map\":" + json_escape(g_listen_host.map_name);
			json += ",\"variant\":" + json_escape(g_listen_host.variant_name);
			json += ",\"players\":1,\"max_players\":16,\"dedicated\":false";
			json += ",\"game_id\":" + std::to_string(k_openh2_game_id_openh2);
			json += ",\"content\":";
			json += (mcc_content_is_active() && oh2_map_source_get() == k_oh2_map_source_mcc) ? "\"mcc\"" : "\"xbox\"";
			json += ",\"game_port\":" + std::to_string(tu_port);
			json += ",\"native_tu15\":" + std::string(has_tu15 ? "true" : "false");
			if (is_join && has_tu15)
			{
				json += ",\"session_id\":" + json_escape(oh2_hex_encode(tu_sid, 8));
				json += ",\"session_key\":" + json_escape(oh2_hex_encode(tu_skey, 16));
			}
			json += "}";
			listen_send_signed(g_listen_host.udp_sock, &from, from_len, is_join ? "OH2-JACK" : "OH2-PONG", buf + 8, json);
		}
	}
}

/* ---------- In-Game Vulkan 3-Tab Overlay (F2): Dedicated / Ares Matchmaking / Stats & Signalling */

struct s_ares_ui_entry
{
	oh2_ares_session_id session_id;
	std::string session_id_str;
	std::string name;
	std::string map;
	std::string variant;
	std::string address;
	uint32_t open_slots = 0;
	uint32_t filled_slots = 0;
};

struct s_ui_hit_rect
{
	float x0, y0, x1, y1;
	int kind; /* 1=tab, 2=source, 3=filter, 4=header, 5=row, 6=star, 7=action, 8=search, 9=page_prev, 10=page_next, 11=view_tab */
	int arg;
};

struct s_browser_ui_state
{
	bool visible = false;
	bool loaded = false;
	bool ares_loaded = false;
	bool test_seeded = false;
	bool favs_loaded = false;
	int view_mode = 0;       /* 0=Server Browser, 1=Matchmaking (Ares), 2=Service Record & Stats */
	int browser_tab = 0;     /* 0=ALL, 1=DEDICATED, 2=MULTIPLAYER, 3=CO-OP, 4=FORGE, 5=LAN, 6=FAVOURITES */
	int source_filter = 0;   /* 0=ALL MAPS, 1=XBOX, 2=MCC */
	int sort_col = 3;        /* 0=NAME, 1=MAP, 2=GAME, 3=PLAYERS, 4=REGION, 5=PING */
	bool sort_asc = false;   /* false=descending (default players desc) */
	int selected = 0;
	int scroll_offset = 0;
	int hovered_row = -1;
	int hovered_hit = -1;
	float mouse_x = -1.0f;
	float mouse_y = -1.0f;
	int ares_selected = 0;
	int font_tex = 0;
	bool font_is_ttf = false;
	float font_adv[96] = {};
	int font_atlas_w = 512;
	int font_atlas_h = 192;
	int font_cell_w = 32;
	int font_cell_h = 32;
	bool hide_full = false;
	bool hide_empty = false;
	bool hide_locked = false;
	bool installed_only = false;
	bool filters_modal_open = false;
	bool search_focused = false;
	std::string search_query;
	bool direct_ip_open = false;
	std::string direct_ip_text;
	std::string status_notice;
	ULONGLONG status_notice_until_ms = 0;
	bool quit_prompt_open = false;
	int quit_choice = 0; /* 0 = Quit, 1 = Cancel */
	std::set<std::string> favourites;
	std::vector<s_ui_hit_rect> hit_rects;
	std::vector<oh2_server_entry> servers;
	oh2_browser_stats stats;
	std::vector<s_ares_ui_entry> ares_sessions;
	std::string ares_error;
	bool ares_stats_queried = false;
	uint64_t ares_kills = 0;
	uint64_t ares_deaths = 0;
	std::string ares_stats_error;
};

struct h2_ui_chrome
{
	bool tried = false;
	int browser_frame = 0;
	int backdrop = 0;
	int header_bar = 0;
	int tab_pill = 0;
	int tab_pill_active = 0;
	int row_select = 0;
	int info_card = 0;
	int footer_bar = 0;
	int dialog_frame = 0;
	int world_map = 0;
	int dot_glow = 0;
	/* v0.21.0 real Nano-Banana Halo 2 Server Browser PNG assets */
	int sb_main_frame = 0;
	int sb_detail_card = 0;
	int sb_btn_normal = 0;
	int sb_btn_active = 0;
	int sb_row_selected = 0;
	int sb_filters_modal = 0;
};

static s_browser_ui_state g_ui;
static h2_ui_chrome g_chrome;

static int load_chrome_png(char const *exe_dir, char const *filename)
{
	char paths[2][1024];
	snprintf(paths[0], sizeof(paths[0]), "%s\\assets\\ui\\%s", exe_dir, filename);
	snprintf(paths[1], sizeof(paths[1]), "%s\\ui\\%s", exe_dir, filename);
	for (int i = 0; i < 2; i++)
	{
		FILE *fp = fopen(paths[i], "rb");
		if (!fp) continue;
		if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); continue; }
		long sz = ftell(fp);
		if (sz <= 0 || sz > 8 * 1024 * 1024 || fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); continue; }
		std::vector<uint8_t> raw((size_t)sz);
		size_t rd = fread(raw.data(), 1, (size_t)sz, fp);
		fclose(fp);
		if (rd != (size_t)sz) continue;
		int w = 0, h = 0;
		std::vector<uint8_t> rgba;
		if (oh2_faberlive_decode_png_rgba(raw.data(), raw.size(), &w, &h, &rgba) && w > 0 && h > 0)
		{
			return vk_texture_create_or_update(0, w, h, rgba.data(), true, false);
		}
	}
	return 0;
}

static void ensure_chrome_textures(void)
{
	if (g_chrome.tried) return;
	g_chrome.tried = true;
	char exe_path[640] = "";
	DWORD n = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path));
	if (n == 0 || n >= sizeof(exe_path)) return;
	char *sl = strrchr(exe_path, '\\');
	if (sl) *sl = '\0';
	g_chrome.browser_frame   = load_chrome_png(exe_path, "h2_browser_frame.png");
	g_chrome.backdrop        = load_chrome_png(exe_path, "h2_backdrop.png");
	g_chrome.header_bar      = load_chrome_png(exe_path, "h2_header_bar.png");
	g_chrome.tab_pill        = load_chrome_png(exe_path, "h2_tab_pill.png");
	g_chrome.tab_pill_active = load_chrome_png(exe_path, "h2_tab_pill_active.png");
	g_chrome.row_select      = load_chrome_png(exe_path, "h2_row_select.png");
	g_chrome.info_card       = load_chrome_png(exe_path, "h2_info_card.png");
	g_chrome.footer_bar      = load_chrome_png(exe_path, "h2_footer_bar.png");
	g_chrome.dialog_frame    = load_chrome_png(exe_path, "h2_dialog_frame.png");
	g_chrome.world_map       = load_chrome_png(exe_path, "h2_world_map.png");
	g_chrome.dot_glow        = load_chrome_png(exe_path, "h2_dot_glow.png");
	g_chrome.sb_main_frame   = load_chrome_png(exe_path, "h2_sb_main_frame.png");
	g_chrome.sb_detail_card  = load_chrome_png(exe_path, "h2_sb_detail_card.png");
	g_chrome.sb_btn_normal   = load_chrome_png(exe_path, "h2_sb_button_normal.png");
	g_chrome.sb_btn_active   = load_chrome_png(exe_path, "h2_sb_button_active.png");
	g_chrome.sb_row_selected = load_chrome_png(exe_path, "h2_sb_row_selected.png");
	g_chrome.sb_filters_modal= load_chrome_png(exe_path, "h2_sb_filters_modal.png");
	port_log("browser: loaded H2 UI PNGs (sb_frm=%d sb_det=%d sb_btn=%d/%d sb_row=%d sb_flt=%d wmap=%d dot=%d)",
		g_chrome.sb_main_frame, g_chrome.sb_detail_card, g_chrome.sb_btn_normal, g_chrome.sb_btn_active,
		g_chrome.sb_row_selected, g_chrome.sb_filters_modal, g_chrome.world_map, g_chrome.dot_glow);
}

static void submit_textured_rect(float vw, float vh, float x, float y, float w, float h, int tex_handle, float r, float g, float b, float a, bool ignore_pillarbox = true)
{
	vk_ui_quad_cmd q = {};
	q.verts[0] = { x,     y,     0, 0, 0, 0, r, g, b, a };
	q.verts[1] = { x + w, y,     1, 0, 0, 0, r, g, b, a };
	q.verts[2] = { x + w, y + h, 1, 1, 0, 0, r, g, b, a };
	q.verts[3] = { x,     y + h, 0, 1, 0, 0, r, g, b, a };
	q.tex0_handle = tex_handle;
	q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
	q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
	q.viewport_w = vw;
	q.viewport_h = vh;
	q.flags = 1u;
	q.blend_mode = VK_BLEND_ALPHA;
	q.point_sampled = false;
	q.ignore_pillarbox = ignore_pillarbox;
	vk_renderer_submit_2d_quad(&q);
}

/* Compact 5x7 ASCII glyph bitmap (printable 0x20..0x7E) rendered into a 16x6 cell atlas (128x64 RGBA8). */
static uint8_t const *glyph_5x7(char c)
{
	static uint8_t const k_blank[7] = { 0, 0, 0, 0, 0, 0, 0 };
	static struct { char ch; uint8_t rows[7]; } const k_tbl[] = {
		{' ',{0x00,0x00,0x00,0x00,0x00,0x00,0x00}}, {'!',{0x04,0x04,0x04,0x04,0x00,0x00,0x04}},
		{'?',{0x0E,0x11,0x01,0x02,0x04,0x00,0x04}}, {'\'',{0x04,0x04,0x08,0x00,0x00,0x00,0x00}},
		{'"',{0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}}, {'%',{0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
		{'*',{0x00,0x04,0x15,0x0E,0x15,0x04,0x00}}, {'#',{0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}},
		{'@',{0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}}, {'<',{0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
		{'>',{0x08,0x04,0x02,0x01,0x02,0x04,0x08}}, {';',{0x00,0x04,0x04,0x00,0x04,0x04,0x08}},
		{'&',{0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}}, {'+',{0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
		{'-',{0x00,0x00,0x00,0x1F,0x00,0x00,0x00}}, {'.',{0x00,0x00,0x00,0x00,0x00,0x00,0x04}},
		{'/',{0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {':',{0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
		{'|',{0x04,0x04,0x04,0x04,0x04,0x04,0x04}}, {'(',{0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
		{')',{0x08,0x04,0x02,0x02,0x02,0x04,0x08}}, {'[',{0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
		{']',{0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}}, {'=',{0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
		{'_',{0x00,0x00,0x00,0x00,0x00,0x00,0x1F}}, {',',{0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
		{'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
		{'2',{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3',{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
		{'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
		{'6',{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
		{'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
		{'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
		{'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
		{'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
		{'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
		{'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
		{'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
		{'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
		{'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
		{'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
		{'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
		{'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
		{'W',{0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
		{'Y',{0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
	};
	char u = (char)toupper((unsigned char)c);
	for (size_t i = 0; i < sizeof(k_tbl) / sizeof(k_tbl[0]); i++)
	{
		if (k_tbl[i].ch == u) return k_tbl[i].rows;
	}
	return k_blank;
}

static void ensure_font_tex(void)
{
	if (g_ui.font_tex > 0) return;

	/* Try crisp Win32 GDI TrueType antialiased atlas (512x192, 16x6 grid of 32x32 cells) */
	{
		const int aw = 512, ah = 192, cw = 32, ch = 32;
		HDC hdc = CreateCompatibleDC(NULL);
		if (hdc)
		{
			BITMAPINFO bmi = {};
			bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bmi.bmiHeader.biWidth = aw;
			bmi.bmiHeader.biHeight = -ah; /* top-down */
			bmi.bmiHeader.biPlanes = 1;
			bmi.bmiHeader.biBitCount = 32;
			bmi.bmiHeader.biCompression = BI_RGB;
			void *bits = nullptr;
			HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
			HFONT hfont = CreateFontA(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
				DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
				DEFAULT_PITCH | FF_SWISS, "Conduit ITC");
			if (!hfont)
			{
				hfont = CreateFontA(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
					DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
					DEFAULT_PITCH | FF_SWISS, "Bahnschrift SemiCondensed");
			}
			if (!hfont)
			{
				hfont = CreateFontA(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
					DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
					DEFAULT_PITCH | FF_SWISS, "Segoe UI");
			}
			if (!hfont)
			{
				hfont = CreateFontA(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
					DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
					DEFAULT_PITCH | FF_SWISS, "Arial");
			}
			if (hbm && bits && hfont)
			{
				memset(bits, 0, (size_t)aw * (size_t)ah * 4);
				HGDIOBJ old_bm = SelectObject(hdc, hbm);
				HGDIOBJ old_fn = SelectObject(hdc, hfont);
				SetBkMode(hdc, TRANSPARENT);
				SetTextColor(hdc, RGB(255, 255, 255));
				for (int code = 0x20; code <= 0x7E; code++)
				{
					int idx = code - 0x20;
					int cx = (idx % 16) * cw;
					int cy = (idx / 16) * ch;
					char sbuf[2] = { (char)code, '\0' };
					SIZE sz = {};
					GetTextExtentPoint32A(hdc, sbuf, 1, &sz);
					int adv = sz.cx;
					if (adv < 4) adv = (code == ' ') ? 7 : 8;
					if (adv > cw - 4) adv = cw - 4;
					g_ui.font_adv[idx] = (float)adv;
					RECT rc = { cx + 2, cy + 2, cx + cw - 1, cy + ch - 1 };
					DrawTextA(hdc, sbuf, 1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
				}
				GdiFlush();
				std::vector<uint8_t> rgba((size_t)aw * (size_t)ah * 4, 0);
				uint8_t const *src = (uint8_t const *)bits;
				for (size_t p = 0; p < (size_t)aw * (size_t)ah; p++)
				{
					uint8_t cov = src[p * 4 + 1];
					rgba[p * 4 + 0] = 255;
					rgba[p * 4 + 1] = 255;
					rgba[p * 4 + 2] = 255;
					rgba[p * 4 + 3] = cov;
				}
				g_ui.font_tex = vk_texture_create_or_update(0, aw, ah, rgba.data(), true, false);
				g_ui.font_is_ttf = (g_ui.font_tex > 0);
				g_ui.font_atlas_w = aw;
				g_ui.font_atlas_h = ah;
				g_ui.font_cell_w = cw;
				g_ui.font_cell_h = ch;
				SelectObject(hdc, old_fn);
				SelectObject(hdc, old_bm);
			}
			if (hfont) DeleteObject(hfont);
			if (hbm) DeleteObject(hbm);
			DeleteDC(hdc);
			if (g_ui.font_tex > 0) return;
		}
	}

	/* Fallback 5x7 ASCII bitmap if GDI is unavailable */
	const int aw = 128, ah = 64; /* 16 cols x 6 rows of 8x8 cells */
	std::vector<uint8_t> rgba(aw * ah * 4, 0);
	for (int code = 0x20; code <= 0x7E; code++)
	{
		int idx = code - 0x20;
		int cx = (idx % 16) * 8;
		int cy = (idx / 16) * 8;
		g_ui.font_adv[idx] = 6.0f;
		uint8_t const *rows = glyph_5x7((char)code);
		for (int ry = 0; ry < 7; ry++)
		{
			for (int rx = 0; rx < 5; rx++)
			{
				if (rows[ry] & (1 << (4 - rx)))
				{
					size_t p = (size_t)((cy + ry) * aw + (cx + rx)) * 4;
					rgba[p + 0] = 255;
					rgba[p + 1] = 255;
					rgba[p + 2] = 255;
					rgba[p + 3] = 255;
				}
			}
		}
	}
	g_ui.font_tex = vk_texture_create_or_update(0, aw, ah, rgba.data(), false, false);
	g_ui.font_is_ttf = false;
	g_ui.font_atlas_w = aw;
	g_ui.font_atlas_h = ah;
	g_ui.font_cell_w = 8;
	g_ui.font_cell_h = 8;
}

/* Textured quad with explicit UV crop for retail mainmenu.map bitmaps (fs_dialog, item_background, etc.) */
static void submit_textured_uv_rect(
	float vw, float vh, float x, float y, float w, float h,
	float u0, float v0, float u1, float v1,
	int tex_handle, float r, float g, float b, float a,
	bool point_sampled = false, bool ignore_pillarbox = true)
{
	if (w <= 0.1f || h <= 0.1f || tex_handle < VK_TEX_USER_FIRST) return;
	vk_ui_quad_cmd q = {};
	q.verts[0] = { x,     y,     u0, v0, 0, 0, r, g, b, a };
	q.verts[1] = { x + w, y,     u1, v0, 0, 0, r, g, b, a };
	q.verts[2] = { x + w, y + h, u1, v1, 0, 0, r, g, b, a };
	q.verts[3] = { x,     y + h, u0, v1, 0, 0, r, g, b, a };
	q.tex0_handle = tex_handle;
	q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
	q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
	q.viewport_w = vw;
	q.viewport_h = vh;
	q.flags = 1u;
	q.blend_mode = VK_BLEND_ALPHA;
	q.point_sampled = point_sampled;
	q.ignore_pillarbox = ignore_pillarbox;
	vk_renderer_submit_2d_quad(&q);
}

static void submit_rect(float vw, float vh, float x, float y, float w, float h, float r, float g, float b, float a)
{
	vk_ui_quad_cmd q = {};
	q.verts[0] = { x,     y,     0, 0, 0, 0, r, g, b, a };
	q.verts[1] = { x + w, y,     1, 0, 0, 0, r, g, b, a };
	q.verts[2] = { x + w, y + h, 1, 1, 0, 0, r, g, b, a };
	q.verts[3] = { x,     y + h, 0, 1, 0, 0, r, g, b, a };
	q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
	q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
	q.viewport_w = vw;
	q.viewport_h = vh;
	q.blend_mode = VK_BLEND_ALPHA;
	q.point_sampled = true;
	q.ignore_pillarbox = true;
	vk_renderer_submit_2d_quad(&q);
}

static int resolve_native_ui_tex(char const *tag_path, int sub_index, int *out_w = nullptr, int *out_h = nullptr)
{
#if defined(OPENH2_UNIT_TEST)
	(void)tag_path; (void)sub_index;
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	return 0;
#else
	return oh2_rasterizer_resolve_ui_bitmap(tag_path, sub_index, out_w, out_h);
#endif
}

static int resolve_native_map_preview_tex(char const *map_name, char const *content_family, int *out_w = nullptr, int *out_h = nullptr)
{
#if defined(OPENH2_UNIT_TEST)
	(void)map_name; (void)content_family;
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	return 0;
#else
	return oh2_rasterizer_resolve_map_preview(map_name, content_family, out_w, out_h);
#endif
}

/* Draws Halo 2's real Select Map dialog frame (ui\global_bitmaps\fs_dialog frame 0, 1024x512 DXT5,
 * content [0..540]x[0..404]) using exact 3-slice UV mapping so the angled top-left tab and
 * bottom-left 45-degree chamfer stay razor-sharp at every aspect ratio (4:3, 16:10, 16:9). */
static void draw_h2_fs_dialog_frame(float vw, float vh, oh2_browser_frame_rect const &f)
{
	int fs_tex = resolve_native_ui_tex("ui\\global_bitmaps\\fs_dialog", 0);
	float const s = f.scale;
	float const fw = f.x1 - f.x0;
	float const fh = f.y1 - f.y0;
	float const tab_w = f.tab_x1 - f.x0;
	float const body_y = f.body_y0;
	float const body_h = f.y1 - body_y;
	float const chamf = 32.0f * s;

	/* Subtle dark backing strictly inside the dialog silhouette to guarantee razor-sharp text contrast
	 * over the live Xbox Live background without altering the native frame border look. */
	submit_rect(vw, vh, f.x0 + 6.0f * s, body_y + 4.0f * s, fw - 12.0f * s, body_h - chamf - 4.0f * s, 0.015f, 0.042f, 0.095f, 0.68f);
	submit_rect(vw, vh, f.x0 + chamf, f.y1 - chamf, fw - chamf - 6.0f * s, chamf - 4.0f * s, 0.015f, 0.042f, 0.095f, 0.68f);

	if (fs_tex >= VK_TEX_USER_FIRST)
	{
		float const aw = 1024.0f, ah = 512.0f;
		float const v_top = 0.0f;
		float const v_mid = 36.0f / ah;
		float const v_bot = 404.0f / ah;
		float const u_l0 = 0.0f;
		float const u_tab = 344.0f / aw;
		float const u_l1 = 36.0f / aw;
		float const u_r0 = 516.0f / aw;
		float const u_r1 = 540.0f / aw;
		float const left_w = 36.0f * s;
		float const right_w = 24.0f * s;
		float const mid_w = std::max(1.0f, fw - left_w - right_w);

		/* Top-left angled Halo 2 header tab */
		submit_textured_uv_rect(vw, vh, f.x0, f.y0, tab_w, body_y - f.y0,
			u_l0, v_top, u_tab, v_mid, fs_tex, 1.0f, 1.0f, 1.0f, 0.98f);
		/* Main dialog body: 3-slice preserves left border + 45-deg bottom-left chamfer + right border */
		submit_textured_uv_rect(vw, vh, f.x0, body_y, left_w, body_h,
			u_l0, v_mid, u_l1, v_bot, fs_tex, 1.0f, 1.0f, 1.0f, 0.98f);
		submit_textured_uv_rect(vw, vh, f.x0 + left_w, body_y, mid_w, body_h,
			u_l1, v_mid, u_r0, v_bot, fs_tex, 1.0f, 1.0f, 1.0f, 0.98f);
		submit_textured_uv_rect(vw, vh, f.x0 + left_w + mid_w, body_y, right_w, body_h,
			u_r0, v_mid, u_r1, v_bot, fs_tex, 1.0f, 1.0f, 1.0f, 0.98f);

		/* Subtle top metallic sheen line completing the shelf right of the header tab */
		float t = std::max(1.0f, 1.25f * s);
		submit_rect(vw, vh, f.tab_x1 - 4.0f * s, body_y, (f.x1 - f.tab_x1) + 4.0f * s, t, 0.56f, 0.78f, 0.98f, 0.72f);
		return;
	}

	/* Fallback (only when a non-menu map is loaded and fs_dialog is not in tag cache) */
	float t = std::max(1.0f, 1.4f * s);
	submit_rect(vw, vh, f.x0, f.y0, tab_w, body_y - f.y0, 0.05f, 0.14f, 0.28f, 0.94f);
	submit_rect(vw, vh, f.x0, f.y0, tab_w, t, 0.52f, 0.80f, 1.0f, 0.90f);
	submit_rect(vw, vh, f.x0, f.y0, t, fh - chamf, 0.44f, 0.74f, 0.98f, 0.84f);
	submit_rect(vw, vh, f.x0, body_y, fw, body_h, 0.03f, 0.09f, 0.19f, 0.92f);
	submit_rect(vw, vh, f.x0, body_y, fw, t, 0.46f, 0.78f, 1.0f, 0.86f);
	submit_rect(vw, vh, f.x0 + chamf, f.y1 - t, fw - chamf, t, 0.46f, 0.78f, 1.0f, 0.86f);
	submit_rect(vw, vh, f.x1 - t, body_y, t, body_h, 0.44f, 0.74f, 0.98f, 0.84f);
}

/* Crisp Halo 2 metallic horizontal divider using real settings_framing bitmap when available */
static void draw_h2_divider(float vw, float vh, float x, float y, float w, float h, float alpha = 0.78f)
{
	int tex = resolve_native_ui_tex("ui\\screens\\game_shell\\pregame_lobby\\settings_framing", 0);
	if (tex >= VK_TEX_USER_FIRST)
	{
		submit_textured_uv_rect(vw, vh, x, y, w, std::max(1.5f, h), 0.0f, 0.0f, 1.0f, 1.0f, tex, 0.74f, 0.90f, 1.0f, alpha);
	}
	else
	{
		submit_rect(vw, vh, x, y, w, std::max(1.0f, h * 0.6f), 0.38f, 0.72f, 0.96f, alpha * 0.75f);
	}
}

/* Small sort-direction triangle drawn with horizontal scanline bars */
static void draw_h2_triangle(float vw, float vh, float cx, float cy, float sz, bool up, float r, float g, float b, float a)
{
	int steps = 4;
	float row_h = sz / (float)steps;
	for (int i = 0; i < steps; i++)
	{
		float frac = up ? ((float)(i + 1) / (float)steps) : ((float)(steps - i) / (float)steps);
		float rw = sz * frac * 1.4f;
		submit_rect(vw, vh, cx - rw * 0.5f, cy - sz * 0.5f + (float)i * row_h, rw, std::max(1.0f, row_h + 0.3f), r, g, b, a);
	}
}

/* Classic 2004 Xbox Halo 2 wireframe panel retained for the Quit Confirmation modal fallback */
static void draw_h2_classic_panel(float vw, float vh, float x, float y, float w, float h, float s, float bg_alpha, bool header_band)
{
	float t = std::max(1.0f, 1.25f * s);
	float tick = 10.0f * s;
	submit_rect(vw, vh, x, y, w, h, 0.02f, 0.07f, 0.16f, bg_alpha);
	if (header_band)
	{
		submit_rect(vw, vh, x + t, y + t, w - t * 2.0f, std::min(h * 0.45f, 34.0f * s), 0.06f, 0.17f, 0.34f, std::min(0.95f, bg_alpha + 0.08f));
		submit_rect(vw, vh, x + t, y + std::min(h * 0.45f, 34.0f * s), w - t * 2.0f, t, 0.34f, 0.72f, 0.98f, 0.55f);
	}
	submit_rect(vw, vh, x, y, w, t, 0.36f, 0.76f, 1.0f, 0.78f);
	submit_rect(vw, vh, x, y + h - t, w, t, 0.36f, 0.76f, 1.0f, 0.78f);
	submit_rect(vw, vh, x, y, t, h, 0.36f, 0.76f, 1.0f, 0.68f);
	submit_rect(vw, vh, x + w - t, y, t, h, 0.36f, 0.76f, 1.0f, 0.68f);
	float ct = std::max(1.5f, 2.0f * s);
	submit_rect(vw, vh, x, y, tick, ct, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x, y, ct, tick, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x + w - tick, y, tick, ct, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x + w - ct, y, ct, tick, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x, y + h - ct, tick, ct, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x, y + h - tick, ct, tick, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x + w - tick, y + h - ct, tick, ct, 0.72f, 0.92f, 1.0f, 0.95f);
	submit_rect(vw, vh, x + w - ct, y + h - tick, ct, tick, 0.72f, 0.92f, 1.0f, 0.95f);
}

static void draw_h2_classic_row_sel(float vw, float vh, float x, float y, float w, float h, float s)
{
	int row_tex = resolve_native_ui_tex("ui\\list_skins\\game_browser\\item_background", 2);
	if (row_tex >= VK_TEX_USER_FIRST)
	{
		submit_textured_uv_rect(vw, vh, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, row_tex, 0.88f, 0.96f, 1.0f, 0.92f);
	}
	else
	{
		submit_rect(vw, vh, x, y, w, h, 0.14f, 0.40f, 0.68f, 0.72f);
	}
	float t = std::max(1.0f, 1.1f * s);
	submit_rect(vw, vh, x, y, 3.5f * s, h, 0.72f, 0.94f, 1.0f, 0.98f);
	submit_rect(vw, vh, x, y, w, t, 0.56f, 0.86f, 1.0f, 0.86f);
	submit_rect(vw, vh, x, y + h - t, w, t, 0.36f, 0.72f, 0.96f, 0.65f);
}

static void draw_h2_arrow_horiz(float vw, float vh, float cx, float cy, float sz, bool left, float r, float g, float b, float a)
{
	/* Draw crisp Halo 2 horizontal chevron triangle pointing left or right */
	int steps = 6;
	float col_w = sz / (float)steps;
	for (int i = 0; i < steps; i++)
	{
		float frac = left ? ((float)(i + 1) / (float)steps) : ((float)(steps - i) / (float)steps);
		float ch = sz * frac * 1.15f;
		float x = cx - sz * 0.5f + (float)i * col_w;
		submit_rect(vw, vh, x, cy - ch * 0.5f, std::max(1.0f, col_w + 0.35f), std::max(1.0f, ch), r, g, b, a);
	}
}

static void draw_h2_star(float vw, float vh, float cx, float cy, float sz, bool filled, float r, float g, float b, float a)
{
	/* Crisp 5-point Halo 2 favourite star built from rotated quad points */
	float outer_r = sz * 0.52f;
	float inner_r = sz * 0.22f;
	float const pi = 3.14159265f;
	float core_sz = filled ? (outer_r * 0.85f) : (outer_r * 0.55f);
	if (filled)
	{
		submit_rect(vw, vh, cx - core_sz * 0.5f, cy - core_sz * 0.42f, core_sz, core_sz * 0.82f, r, g, b, a);
	}
	for (int p = 0; p < 5; p++)
	{
		float ang = -pi * 0.5f + (float)p * (2.0f * pi / 5.0f);
		float px = cx + cosf(ang) * outer_r;
		float py = cy + sinf(ang) * outer_r;
		float bx = cx + cosf(ang) * (filled ? inner_r * 0.3f : inner_r * 0.7f);
		float by = cy + sinf(ang) * (filled ? inner_r * 0.3f : inner_r * 0.7f);
		float dx = px - bx, dy = py - by;
		float len = sqrtf(dx * dx + dy * dy);
		if (len < 0.1f) continue;
		float nx = -dy / len, ny = dx / len;
		float hw_tip = 0.35f;
		float hw_base = filled ? (sz * 0.16f) : (sz * 0.08f);
		vk_ui_quad_cmd q = {};
		q.verts[0] = { bx + nx * hw_base, by + ny * hw_base, 0, 0, 0, 0, r, g, b, a };
		q.verts[1] = { px + nx * hw_tip,  py + ny * hw_tip,  1, 0, 0, 0, r, g, b, a };
		q.verts[2] = { px - nx * hw_tip,  py - ny * hw_tip,  1, 1, 0, 0, r, g, b, a };
		q.verts[3] = { bx - nx * hw_base, by - ny * hw_base, 0, 1, 0, 0, r, g, b, a };
		q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
		q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
		q.viewport_w = vw; q.viewport_h = vh;
		q.blend_mode = VK_BLEND_ALPHA;
		q.ignore_pillarbox = true;
		vk_renderer_submit_2d_quad(&q);
	}
}

static float measure_text_width(float scale, char const *text)
{
	if (!text) return 0.0f;
	float w = 0.0f;
	float k = g_ui.font_is_ttf ? (scale * 0.48f) : scale;
	for (size_t i = 0; text[i]; i++)
	{
		unsigned char c = (unsigned char)text[i];
		if (c < 0x20 || c > 0x7E) c = '?';
		w += (g_ui.font_is_ttf ? g_ui.font_adv[c - 0x20] : 6.0f) * k;
	}
	return w;
}

static void submit_text(float vw, float vh, float x, float y, float scale, char const *text, float r, float g, float b, float a, bool ignore_pillarbox = true)
{
	if (!text || g_ui.font_tex <= 0) return;
	float k = g_ui.font_is_ttf ? (scale * 0.48f) : scale;
	float gw = (float)g_ui.font_cell_w * k;
	float gh = (float)g_ui.font_cell_h * k;
	float y_off = g_ui.font_is_ttf ? (-3.5f * k) : 0.0f;
	float aw = (float)g_ui.font_atlas_w;
	float ah = (float)g_ui.font_atlas_h;
	float cw_f = (float)g_ui.font_cell_w;
	float ch_f = (float)g_ui.font_cell_h;
	float px = x;
	for (size_t i = 0; text[i]; i++)
	{
		unsigned char c = (unsigned char)text[i];
		if (c < 0x20 || c > 0x7E) c = '?';
		int idx = c - 0x20;
		float u0 = ((idx % 16) * cw_f) / aw;
		float v0 = ((idx / 16) * ch_f) / ah;
		float u1 = u0 + cw_f / aw;
		float v1 = v0 + ch_f / ah;
		if (c != ' ')
		{
			vk_ui_quad_cmd q = {};
			float py = y + y_off;
			q.verts[0] = { px,      py,      u0, v0, 0, 0, r, g, b, a };
			q.verts[1] = { px + gw, py,      u1, v0, 0, 0, r, g, b, a };
			q.verts[2] = { px + gw, py + gh, u1, v1, 0, 0, r, g, b, a };
			q.verts[3] = { px,      py + gh, u0, v1, 0, 0, r, g, b, a };
			q.tex0_handle = g_ui.font_tex;
			q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
			q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
			q.viewport_w = vw;
			q.viewport_h = vh;
			q.flags = 1u;
			q.blend_mode = VK_BLEND_ALPHA;
			q.point_sampled = !g_ui.font_is_ttf;
			q.is_text = true;
			q.ignore_pillarbox = ignore_pillarbox;
			vk_renderer_submit_2d_quad(&q);
		}
		px += (g_ui.font_is_ttf ? g_ui.font_adv[idx] : 6.0f) * k;
	}
}

void oh2_overlay_draw_rect(float vw, float vh, float x, float y, float w, float h, float r, float g, float b, float a)
{
	submit_rect(vw, vh, x, y, w, h, r, g, b, a);
}

void oh2_overlay_draw_text(float vw, float vh, float x, float y, float scale, char const *text, float r, float g, float b, float a)
{
	ensure_font_tex();
	submit_text(vw, vh, x, y, scale, text, r, g, b, a);
}

void oh2_overlay_draw_text_gradient(float vw, float vh, float x, float y, float scale, char const *text,
	float top_r, float top_g, float top_b, float bot_r, float bot_g, float bot_b, float a)
{
	ensure_font_tex();
	if (!text || g_ui.font_tex <= 0) return;
	float k = g_ui.font_is_ttf ? (scale * 0.48f) : scale;
	float gw = (float)g_ui.font_cell_w * k;
	float gh = (float)g_ui.font_cell_h * k;
	float y_off = g_ui.font_is_ttf ? (-3.5f * k) : 0.0f;
	float aw = (float)g_ui.font_atlas_w;
	float ah = (float)g_ui.font_atlas_h;
	float cw_f = (float)g_ui.font_cell_w;
	float ch_f = (float)g_ui.font_cell_h;
	float px = x;
	for (size_t i = 0; text[i]; i++)
	{
		unsigned char c = (unsigned char)text[i];
		if (c < 0x20 || c > 0x7E) c = '?';
		int idx = c - 0x20;
		float u0 = ((idx % 16) * cw_f) / aw;
		float v0 = ((idx / 16) * ch_f) / ah;
		float u1 = u0 + cw_f / aw;
		float v1 = v0 + ch_f / ah;
		if (c != ' ')
		{
			vk_ui_quad_cmd q = {};
			float py = y + y_off;
			q.verts[0] = { px,      py,      u0, v0, 0, 0, top_r, top_g, top_b, a };
			q.verts[1] = { px + gw, py,      u1, v0, 0, 0, top_r, top_g, top_b, a };
			q.verts[2] = { px + gw, py + gh, u1, v1, 0, 0, bot_r, bot_g, bot_b, a };
			q.verts[3] = { px,      py + gh, u0, v1, 0, 0, bot_r, bot_g, bot_b, a };
			q.tex0_handle = g_ui.font_tex;
			q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
			q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
			q.viewport_w = vw;
			q.viewport_h = vh;
			q.flags = 1u;
			q.blend_mode = VK_BLEND_ALPHA;
			q.point_sampled = !g_ui.font_is_ttf;
			q.is_text = true;
			q.ignore_pillarbox = true;
			vk_renderer_submit_2d_quad(&q);
		}
		px += (g_ui.font_is_ttf ? g_ui.font_adv[idx] : 6.0f) * k;
	}
}

static void refresh_ui_ares(void)
{
	port_config const *pcfg = port_get_config();
	g_ui.ares_loaded = true;
	g_ui.ares_selected = 0;
	g_ui.ares_sessions.clear();
	g_ui.ares_error.clear();
	if (!pcfg || !pcfg->ares_url[0])
	{
		g_ui.ares_error = "NO --ARES-URL CONFIGURED";
		return;
	}
	std::unique_ptr<oh2_blf_xssr> xssr(new oh2_blf_xssr());
	std::string err;
	if (!oh2_ares_session_search(pcfg->ares_url, "direct", xssr.get(), &err))
	{
		g_ui.ares_error = err.empty() ? "ARES SESSION SEARCH FAILED" : err;
		return;
	}
	for (uint32_t i = 0; i < xssr->result_count && i < k_ares_max_search_results; i++)
	{
		oh2_ares_search_result const &r = xssr->results[i];
		s_ares_ui_entry e;
		e.session_id = r.description.id;
		e.session_id_str = oh2_ares_format_session_id(r.description.id);
		e.open_slots = r.open_public_slots;
		e.filled_slots = r.filled_public_slots;
		std::string ip;
		uint16_t port = 0;
		if (oh2_ares_decode_secure_address(r.description.host_address, &ip, &port, &e.map, &e.variant, &e.name) && port > 0)
		{
			char addr_buf[96];
			_snprintf_s(addr_buf, sizeof(addr_buf), _TRUNCATE, "%s:%u", ip.c_str(), (unsigned)port);
			e.address = addr_buf;
		}
		if (e.name.empty()) e.name = e.session_id_str;
		g_ui.ares_sessions.push_back(std::move(e));
	}
}

static void refresh_ui_ares_stats(void)
{
	port_config const *pcfg = port_get_config();
	g_ui.ares_stats_queried = false;
	g_ui.ares_stats_error.clear();
	g_ui.ares_kills = 0;
	g_ui.ares_deaths = 0;
	if (!pcfg || !pcfg->ares_url[0])
	{
		g_ui.ares_stats_error = "NO --ARES-URL CONFIGURED";
		return;
	}
	oh2_blf_xsqq xsqq = {};
	xsqq.xuid_count = 1;
	xsqq.xuids[0] = pcfg->ares_xuid ? pcfg->ares_xuid : 0x0009000000000002ULL;
	xsqq.spec_count = 1;
	xsqq.specs[0].view_id = 1;
	xsqq.specs[0].num_column_ids = 2;
	xsqq.specs[0].column_ids[0] = 10;
	xsqq.specs[0].column_ids[1] = 11;
	std::unique_ptr<oh2_blf_xsqr> xsqr(new oh2_blf_xsqr());
	std::string err;
	if (!oh2_ares_stats_query(pcfg->ares_url, xsqq, xsqr.get(), &err))
	{
		g_ui.ares_stats_error = err.empty() ? "STATS QUERY FAILED" : err;
		return;
	}
	g_ui.ares_stats_queried = true;
	if (xsqr->leaderboard_count >= 1 && xsqr->leaderboards[0].row_count >= 1)
	{
		oh2_ares_stats_row const &row = xsqr->leaderboards[0].rows[0];
		if (row.stat_count >= 1 && row.stats[0].value.type != k_ares_data_null)
			memcpy(&g_ui.ares_kills, row.stats[0].value.data, sizeof(g_ui.ares_kills));
		if (row.stat_count >= 2 && row.stats[1].value.type != k_ares_data_null)
			memcpy(&g_ui.ares_deaths, row.stats[1].value.data, sizeof(g_ui.ares_deaths));
	}
}

static std::string to_lower_copy(std::string const &s)
{
	std::string out = s;
	for (char &c : out) c = (char)tolower((unsigned char)c);
	return out;
}

static std::string server_fav_key(oh2_server_entry const &srv)
{
	if (!srv.host_key_id.empty()) return srv.host_key_id;
	if (!srv.address.empty()) return srv.address;
	return srv.id.empty() ? srv.name : srv.id;
}

static void browser_favs_path(char *out, size_t out_cap)
{
	if (!out || out_cap == 0) return;
	out[0] = '\0';
	char la[MAX_PATH] = "";
	if (GetEnvironmentVariableA("LOCALAPPDATA", la, (DWORD)sizeof(la)) > 0)
	{
		char dir[MAX_PATH];
		_snprintf_s(dir, sizeof(dir), _TRUNCATE, "%s\\FaberOnline", la);
		CreateDirectoryA(dir, NULL);
		_snprintf_s(out, out_cap, _TRUNCATE, "%s\\faberh2_favourites.txt", dir);
	}
}

static void load_browser_favourites(void)
{
	if (g_ui.favs_loaded) return;
	g_ui.favs_loaded = true;
	g_ui.favourites.clear();
	char path[MAX_PATH];
	browser_favs_path(path, sizeof(path));
	if (!path[0]) return;
	FILE *fp = fopen(path, "r");
	if (!fp) return;
	char line[256];
	while (fgets(line, sizeof(line), fp))
	{
		size_t n = strlen(line);
		while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = '\0';
		if (n > 0) g_ui.favourites.insert(line);
	}
	fclose(fp);
}

static void save_browser_favourites(void)
{
	char path[MAX_PATH];
	browser_favs_path(path, sizeof(path));
	if (!path[0]) return;
	FILE *fp = fopen(path, "w");
	if (!fp) return;
	for (std::string const &k : g_ui.favourites)
	{
		fprintf(fp, "%s\n", k.c_str());
	}
	fclose(fp);
}

static bool server_is_favourite(oh2_server_entry const &srv)
{
	load_browser_favourites();
	return srv.favourite || g_ui.favourites.find(server_fav_key(srv)) != g_ui.favourites.end();
}

static void toggle_server_favourite(oh2_server_entry &srv)
{
	load_browser_favourites();
	std::string key = server_fav_key(srv);
	auto it = g_ui.favourites.find(key);
	if (it != g_ui.favourites.end())
	{
		g_ui.favourites.erase(it);
		srv.favourite = false;
	}
	else
	{
		g_ui.favourites.insert(key);
		srv.favourite = true;
	}
	save_browser_favourites();
}

static void set_browser_notice(char const *msg, ULONGLONG duration_ms = 4000ULL)
{
	g_ui.status_notice = msg ? msg : "";
	g_ui.status_notice_until_ms = GetTickCount64() + duration_ms;
}

static bool server_map_is_installed(oh2_server_entry const &srv)
{
#if defined(OPENH2_UNIT_TEST)
	(void)srv;
	return true;
#else
	bool is_mcc = (_stricmp(srv.content_family.c_str(), "mcc") == 0);
	if (is_mcc) return mcc_content_is_active();
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->game_dir[0])
	{
		char p[768];
		_snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\maps\\%s.map", pcfg->game_dir, srv.map.c_str());
		DWORD attr = GetFileAttributesA(p);
		if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) return true;
	}
	return (pcfg && pcfg->game_dir[0]);
#endif
}

static bool server_matches_filters(
	oh2_server_entry const &srv, int tab, int source_filter,
	bool hide_full, bool hide_empty, bool hide_locked, bool installed_only,
	std::string const &search_lower)
{
	if (hide_full && srv.max_players > 0 && srv.players >= srv.max_players) return false;
	if (hide_empty && srv.players <= 0) return false;
	if (hide_locked && srv.password) return false;
	if (installed_only && !server_map_is_installed(srv)) return false;

	bool is_mcc = (_stricmp(srv.content_family.c_str(), "mcc") == 0);
	if (source_filter == 1 && is_mcc) return false;   /* XBOX only */
	if (source_filter == 2 && !is_mcc) return false;  /* MCC only */

	if (tab == 1 && !srv.dedicated) return false;
	if (tab == 2)
	{
		std::string mode = to_lower_copy(srv.gametype + " " + srv.variant + " " + srv.name);
		if (mode.find("coop") != std::string::npos || mode.find("co-op") != std::string::npos || mode.find("forge") != std::string::npos) return false;
	}
	else if (tab == 3)
	{
		std::string mode = to_lower_copy(srv.gametype + " " + srv.variant + " " + srv.name);
		if (mode.find("coop") == std::string::npos && mode.find("co-op") == std::string::npos && mode.find("campaign") == std::string::npos) return false;
	}
	else if (tab == 4)
	{
		std::string mode = to_lower_copy(srv.gametype + " " + srv.variant + " " + srv.name);
		if (mode.find("forge") == std::string::npos && mode.find("sandbox") == std::string::npos) return false;
	}
	else if (tab == 5)
	{
		if (srv.address.compare(0, 4, "127.") != 0 &&
			srv.address.compare(0, 8, "192.168.") != 0 &&
			srv.address.compare(0, 3, "10.") != 0 &&
			to_lower_copy(srv.region) != "lan") return false;
	}
	else if (tab == 6)
	{
		if (!server_is_favourite(srv)) return false;
	}

	if (!search_lower.empty())
	{
		std::string hay = to_lower_copy(srv.name + " " + srv.map + " " + srv.gametype + " " + srv.variant + " " + srv.region + " " + srv.publisher_name);
		if (hay.find(search_lower) == std::string::npos) return false;
	}
	return true;
}

static std::vector<int> get_filtered_server_indices(int *out_total_players, int *out_dedi_count)
{
	std::vector<int> out;
	int tp = 0, dc = 0;
	std::string sl = to_lower_copy(g_ui.search_query);
	for (size_t i = 0; i < g_ui.servers.size(); i++)
	{
		oh2_server_entry const &srv = g_ui.servers[i];
		if (server_matches_filters(srv, g_ui.browser_tab, g_ui.source_filter,
			g_ui.hide_full, g_ui.hide_empty, g_ui.hide_locked, g_ui.installed_only, sl))
		{
			out.push_back((int)i);
			tp += srv.players;
			if (srv.dedicated) dc++;
		}
	}
	auto cmp_str = [](std::string const &a, std::string const &b) {
		return _stricmp(a.c_str(), b.c_str());
	};
	int scol = g_ui.sort_col;
	bool sasc = g_ui.sort_asc;
	std::stable_sort(out.begin(), out.end(), [&](int ia, int ib) {
		oh2_server_entry const &a = g_ui.servers[ia];
		oh2_server_entry const &b = g_ui.servers[ib];
		int d = 0;
		switch (scol)
		{
		case 0: d = cmp_str(a.name, b.name); break;
		case 1: d = cmp_str(a.map, b.map); break;
		case 2: d = cmp_str(a.variant.empty() ? a.gametype : a.variant, b.variant.empty() ? b.gametype : b.variant); break;
		case 3: d = (a.players != b.players) ? (a.players - b.players) : (a.max_players - b.max_players); break;
		case 4: d = cmp_str(a.region, b.region); break;
		case 5:
		{
			int pa = (a.ping_ms >= 0) ? a.ping_ms : 99999;
			int pb = (b.ping_ms >= 0) ? b.ping_ms : 99999;
			d = pa - pb;
			break;
		}
		default: d = cmp_str(a.name, b.name); break;
		}
		if (d == 0) d = cmp_str(a.name, b.name);
		return sasc ? (d < 0) : (d > 0);
	});
	if (out_total_players) *out_total_players = tp;
	if (out_dedi_count) *out_dedi_count = dc;
	return out;
}

static void refresh_ui_servers(void)
{
	if (g_ui.test_seeded) return; /* preserve --test-browser-preview fixture entries */
	port_config const *pcfg = port_get_config();
	g_ui.loaded = true;
	g_ui.selected = 0;
	g_ui.scroll_offset = 0;
	if (!pcfg || !pcfg->master_url[0])
	{
		g_ui.servers.clear();
		g_ui.stats = oh2_browser_stats{};
		g_ui.stats.error = "NO MASTER SERVER CONFIGURED";
		return;
	}
	oh2_browser_fetch_servers(pcfg->master_url, pcfg->master_key, &g_ui.servers, &g_ui.stats);
	load_browser_favourites();
	for (auto &srv : g_ui.servers)
	{
		srv.favourite = (g_ui.favourites.find(server_fav_key(srv)) != g_ui.favourites.end());
	}
	port_log("browser: overlay refreshed (overlay_servers=%u, rejected_p2p=%d, rejected_wrong_game=%d, sig_ok=%d)",
		(unsigned)g_ui.servers.size(), g_ui.stats.rejected_p2p, g_ui.stats.rejected_wrong_game, (int)g_ui.stats.master_sig_verified);
}

void oh2_browser_seed_test_preview_entries(void)
{
	g_ui.test_seeded = true;
	g_ui.loaded = true;
	g_ui.servers.clear();
	g_ui.stats = oh2_browser_stats{};
	g_ui.stats.master_sig_verified = true;
	g_ui.stats.master_key_id = "faber-prod-ed25519";

	auto add = [&](char const *name, char const *map, char const *gt, char const *var,
		char const *addr, char const *reg, char const *pub, char const *cf,
		int p, int mp, int ping, bool dedi, bool in_prog, bool pw, bool fav)
	{
		oh2_server_entry s;
		s.id = name;
		s.name = name;
		s.map = map;
		s.gametype = gt;
		s.variant = var;
		s.address = addr;
		s.region = reg;
		s.publisher_name = pub;
		s.host_key_id = name;
		s.content_family = cf;
		s.game_id = k_openh2_game_id_openh2;
		s.players = p;
		s.max_players = mp;
		s.ping_ms = ping;
		s.dedicated = dedi;
		s.reachable = true;
		s.in_progress = in_prog;
		s.password = pw;
		s.favourite = fav;
		g_ui.servers.push_back(std::move(s));
	};

	add("FaberAU 24/7 Team Slayer",   "Lockout",      "Slayer",      "Team BRs",      "103.4.18.22:27015", "OCE", "FaberAU",      "xbox", 14, 16,  24, true,  true,  false, true);
	add("MCC Classic Big Team CTF",   "Coagulation",  "CTF",         "2-Flag BTB",    "45.118.4.91:27016", "US-W","BungieNet",    "mcc",  12, 16,  68, true,  true,  false, false);
	add("MLG Hardcore Midship 4v4",   "Midship",      "Slayer",      "MLG TS",        "172.81.20.4:27015", "US-E","TeamLegacy",   "xbox",  8,  8, 112, true,  false, false, true);
	add("Zanzibar One-Bomb Assault",  "Zanzibar",     "Assault",     "1-Bomb",        "198.54.12.7:27015", "EU",  "HaloRevival",  "xbox", 10, 12, 148, true,  true,  false, false);
	add("Turf Fiesta Funhouse",       "Turf",         "Slayer",      "Fiesta",        "103.4.18.99:27018", "OCE", "Spartan117",   "mcc",   6, 12,  32, false, false, false, false);
	add("Headlong Tower of Power",    "Headlong",     "KOTH",        "Tower Power",   "91.199.42.8:27015", "EU",  "ClassicHub",   "xbox", 11, 16, 179, true,  true,  false, false);
	add("Sanctuary Snipers Private",  "Sanctuary",    "Slayer",      "Team Snipers",  "52.64.11.20:27015", "OCE", "Nightfall",    "mcc",   4,  8,  41, true,  false, true,  false);
	add("LAN Co-op Legendary Run",    "Outskirts",    "Co-op",       "Legendary",     "192.168.1.42:27015","LAN", "LocalHost",    "xbox",  2,  4,   2, false, true,  false, false);
	add("Ascension Forge Sandbox",    "Ascension",    "Forge",       "Superbounce",   "127.0.0.1:27019",   "LAN", "FaberStudio",  "xbox",  3,  8,   1, false, false, false, false);
	add("Ivory Tower Oddball",        "Ivory Tower",  "Oddball",     "FFA Ball",      "66.42.77.12:27015", "US-C","OrbitGaming",  "mcc",   5,  8,  95, true,  false, false, false);
	add("Burial Mounds Territories",  "Burial Mounds","Territories", "3-Plot",        "144.217.8.3:27015", "US-E","DeltaHalo",    "xbox",  0, 16, 134, true,  false, false, false);
	add("Containment BTB Slayer",     "Containment",  "Slayer",      "Heavy BTB",     "185.199.8.4:27015", "EU",  "IronForge",    "mcc",  15, 16, 205, true,  true,  false, false);
	g_ui.selected = 0;
	g_ui.scroll_offset = 0;
}

void oh2_browser_set_visible(bool visible)
{
	port_config const *pcfg = port_get_config();
	if (visible && pcfg && pcfg->xbox_authentic) return;
	g_ui.visible = visible;
	if (!visible)
	{
		g_ui.quit_prompt_open = false;
		g_ui.filters_modal_open = false;
		g_ui.search_focused = false;
		g_ui.direct_ip_open = false;
	}
	if (visible)
	{
		load_browser_favourites();
		if (g_ui.view_mode == 0 && !g_ui.loaded) refresh_ui_servers();
		if (g_ui.view_mode == 1 && !g_ui.ares_loaded) refresh_ui_ares();
	}
}

void oh2_browser_open_mode(int mode)
{
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->xbox_authentic) return;
	if (mode < 0 || mode > 2) mode = 0;
	g_ui.view_mode = mode;
	g_ui.visible = true;
	g_ui.quit_prompt_open = false;
	g_ui.search_focused = false;
	g_ui.direct_ip_open = false;
	load_browser_favourites();
	if (mode == 0 && !g_ui.loaded) refresh_ui_servers();
	if (mode == 1 && !g_ui.ares_loaded) refresh_ui_ares();
	if (mode == 2 && !g_ui.ares_stats_queried) refresh_ui_ares_stats();
}

bool oh2_browser_is_visible(void)
{
	return g_ui.visible;
}

static void launch_joined_match(oh2_join_result const &jr, char const *addr)
{
	port_config const *pcfg = port_get_config();
	char const *pname = (pcfg && pcfg->player_name[0]) ? pcfg->player_name : "Spartan";
	g_ui.visible = false;

	if (jr.native_tu15 && addr && addr[0])
	{
		std::string host_ip;
		uint16_t dummy_port = 0;
		if (parse_host_port(addr, host_ip, dummy_port))
		{
#if !defined(OPENH2_UNIT_TEST)
			oh2_udp_hole_punch_burst(host_ip.c_str(), jr.game_port, pcfg ? pcfg->listen_port : 0, 3);
			if (oh2_native_session_join(host_ip.c_str(), jr.game_port, jr.session_id, jr.session_key, jr.server_name.c_str()))
			{
				port_log("client: initiated native TU1.5 session join to %s:%u", host_ip.c_str(), (unsigned)jr.game_port);
				return;
			}
#endif
		}
	}

	if (addr && addr[0])
	{
		oh2_mp_client_start(addr, pname, jr.sync_token);
	}
	if (!jr.map.empty())
	{
		if (!is_safe_join_name(jr.map))
		{
			port_log("client: rejected unsafe remote map name '%s'", jr.map.c_str());
			return;
		}
		extern void main_game_launch(char const *map_name);
		extern void main_game_launch_set_multiplayer_splitscreen_count(long splitscreen_count);
		extern void main_game_launch_set_multiplayer_variant(char const *variant_name);
		extern void main_game_launch_set_difficulty(long difficulty);
		extern void main_game_launch_set_coop_player_count(long coop_player_count);
		if (jr.is_coop)
		{
			extern void main_game_launch_set_online_coop(void);
			main_game_launch_set_difficulty(jr.difficulty);
			main_game_launch_set_online_coop();
		}
		else
		{
			main_game_launch_set_multiplayer_splitscreen_count(1);
			std::string safe_var = is_safe_join_name(jr.variant) ? jr.variant : std::string("slayer");
			main_game_launch_set_multiplayer_variant(safe_var.c_str());
		}
		main_game_launch(jr.map.c_str());
	}
}

static void join_selected_server(void)
{
	auto filtered = get_filtered_server_indices(nullptr, nullptr);
	if (g_ui.selected < 0 || g_ui.selected >= (int)filtered.size()) return;
	oh2_server_entry const &srv = g_ui.servers[filtered[g_ui.selected]];
	if (srv.address.empty())
	{
		set_browser_notice("SERVER HAS NO ADDRESS");
		return;
	}
	oh2_join_result jr;
	if (oh2_client_connect_udp(srv.address.c_str(), "Spartan", &jr, srv.host_key_id.c_str()))
	{
		launch_joined_match(jr, srv.address.c_str());
	}
	else
	{
		set_browser_notice(jr.error.empty() ? "COULD NOT REACH SERVER" : jr.error.c_str());
	}
}

static void join_direct_ip(std::string const &addr)
{
	if (addr.empty()) return;
	oh2_join_result jr;
	if (oh2_client_connect_udp(addr.c_str(), "Spartan", &jr))
	{
		g_ui.direct_ip_open = false;
		launch_joined_match(jr, addr.c_str());
	}
	else
	{
		set_browser_notice(jr.error.empty() ? "DIRECT CONNECT FAILED" : jr.error.c_str());
	}
}

static void toggle_host_lobby(void)
{
	if (oh2_listen_host_is_active())
	{
		port_config const *hp = port_get_config();
		if (hp && hp->ares_url[0]) oh2_ares_host_shutdown();
		oh2_listen_host_stop();
		set_browser_notice("HOST LOBBY STOPPED");
	}
	else
	{
		port_config const *hp = port_get_config();
		char const *hmap = (hp && hp->current_map[0] && _stricmp(hp->current_map, "mainmenu") != 0) ? hp->current_map : "lockout";
		char const *hvar = (hp && hp->variant_name[0]) ? hp->variant_name : "slayer";
		if (oh2_listen_host_start(hmap, hvar, nullptr))
		{
			if (hp && hp->ares_url[0]) oh2_ares_host_start();
			set_browser_notice("HOSTING LOBBY");
		}
		else
		{
			set_browser_notice("HOST START FAILED");
		}
	}
}

static void clamp_browser_scroll(int count, int visible_rows)
{
	if (visible_rows < 1) visible_rows = 1;
	if (count <= 0) { g_ui.selected = 0; g_ui.scroll_offset = 0; return; }
	if (g_ui.selected < 0) g_ui.selected = 0;
	if (g_ui.selected >= count) g_ui.selected = count - 1;
	if (g_ui.selected < g_ui.scroll_offset) g_ui.scroll_offset = g_ui.selected;
	if (g_ui.selected >= g_ui.scroll_offset + visible_rows) g_ui.scroll_offset = g_ui.selected - visible_rows + 1;
	int max_off = std::max(0, count - visible_rows);
	if (g_ui.scroll_offset > max_off) g_ui.scroll_offset = max_off;
	if (g_ui.scroll_offset < 0) g_ui.scroll_offset = 0;
}

static void trigger_browser_action(int act_id)
{
	switch (act_id)
	{
	case 0: /* JOIN */
		if (g_ui.view_mode == 0) join_selected_server();
		else if (g_ui.view_mode == 1) oh2_browser_on_key(VK_RETURN);
		break;
	case 1: /* REFRESH */
		if (g_ui.view_mode == 0) refresh_ui_servers();
		else if (g_ui.view_mode == 1) refresh_ui_ares();
		else refresh_ui_ares_stats();
		break;
	case 2: /* FAV */
		if (g_ui.view_mode == 0)
		{
			auto filtered = get_filtered_server_indices(nullptr, nullptr);
			if (g_ui.selected >= 0 && g_ui.selected < (int)filtered.size())
			{
				toggle_server_favourite(g_ui.servers[filtered[g_ui.selected]]);
				set_browser_notice(g_ui.servers[filtered[g_ui.selected]].favourite ? "ADDED TO FAVOURITES" : "REMOVED FROM FAVOURITES");
			}
		}
		break;
	case 3: /* HOST */
		toggle_host_lobby();
		break;
	case 4: /* DIRECT IP / FILTERS toggle */
		g_ui.search_focused = false;
		g_ui.direct_ip_open = !g_ui.direct_ip_open;
		break;
	case 8: /* OPEN/CLOSE FILTERS MODAL */
		g_ui.filters_modal_open = !g_ui.filters_modal_open;
		g_ui.search_focused = false;
		g_ui.direct_ip_open = false;
		break;
	case 9: /* DIRECT IP CONNECT SUBMIT */
		join_direct_ip(g_ui.direct_ip_text);
		break;
	case 5: /* MATCHMAKING */
		g_ui.view_mode = (g_ui.view_mode == 1) ? 0 : 1;
		g_ui.filters_modal_open = false;
		g_ui.search_focused = false;
		g_ui.direct_ip_open = false;
		if (g_ui.view_mode == 1 && !g_ui.ares_loaded) refresh_ui_ares();
		break;
	case 6: /* SERVICE RECORD */
		g_ui.view_mode = (g_ui.view_mode == 2) ? 0 : 2;
		g_ui.filters_modal_open = false;
		g_ui.search_focused = false;
		g_ui.direct_ip_open = false;
		if (g_ui.view_mode == 2) refresh_ui_ares_stats();
		break;
	case 7: /* BACK */
		if (g_ui.filters_modal_open) { g_ui.filters_modal_open = false; g_ui.search_focused = false; g_ui.direct_ip_open = false; }
		else if (g_ui.view_mode != 0) { g_ui.view_mode = 0; }
		else { g_ui.visible = false; g_ui.search_focused = false; g_ui.direct_ip_open = false; }
		break;
	default:
		break;
	}
}

bool oh2_browser_on_char(unsigned int ch)
{
	port_config const *pcfg_chk = port_get_config();
	if (pcfg_chk && pcfg_chk->xbox_authentic) return false;
	if (!g_ui.visible || g_ui.quit_prompt_open) return false;
	if (g_ui.direct_ip_open)
	{
		if (ch >= 32 && ch < 127 && g_ui.direct_ip_text.size() < 64)
		{
			g_ui.direct_ip_text.push_back((char)ch);
		}
		return true;
	}
	if (g_ui.search_focused)
	{
		if (ch >= 32 && ch < 127 && g_ui.search_query.size() < 40)
		{
			g_ui.search_query.push_back((char)ch);
			g_ui.selected = 0;
			g_ui.scroll_offset = 0;
		}
		return true;
	}
	return false;
}

void oh2_browser_on_mouse_move(float x, float y)
{
	if (!g_ui.visible) return;
	g_ui.mouse_x = x;
	g_ui.mouse_y = y;
	g_ui.hovered_row = -1;
	g_ui.hovered_hit = -1;
	for (int i = (int)g_ui.hit_rects.size() - 1; i >= 0; i--)
	{
		s_ui_hit_rect const &hr = g_ui.hit_rects[i];
		if (x >= hr.x0 && x <= hr.x1 && y >= hr.y0 && y <= hr.y1)
		{
			g_ui.hovered_hit = i;
			if (hr.kind == 5 || hr.kind == 6) g_ui.hovered_row = hr.arg;
			break;
		}
	}
}

bool oh2_browser_on_mouse_button(int button, bool down, bool double_click, float x, float y)
{
	if (!g_ui.visible || button != 0 || !down) return g_ui.visible;
	oh2_browser_on_mouse_move(x, y);
	if (g_ui.quit_prompt_open)
	{
		g_ui.quit_prompt_open = false;
		return true;
	}
	bool hit_search = false;
	bool hit_direct = false;
	for (int i = (int)g_ui.hit_rects.size() - 1; i >= 0; i--)
	{
		s_ui_hit_rect const &hr = g_ui.hit_rects[i];
		if (x < hr.x0 || x > hr.x1 || y < hr.y0 || y > hr.y1) continue;
		switch (hr.kind)
		{
		case 1: /* category tab */
			g_ui.view_mode = 0;
			g_ui.browser_tab = hr.arg;
			g_ui.selected = 0;
			g_ui.scroll_offset = 0;
			g_ui.search_focused = false;
			return true;
		case 2: /* content source pill */
			g_ui.source_filter = (hr.arg >= 0 && hr.arg < 3) ? hr.arg : ((g_ui.source_filter + 1) % 3);
			g_ui.selected = 0;
			g_ui.scroll_offset = 0;
			return true;
		case 3: /* filter chip */
			if (hr.arg == 0) g_ui.hide_full = !g_ui.hide_full;
			else if (hr.arg == 1) g_ui.hide_empty = !g_ui.hide_empty;
			else if (hr.arg == 2) g_ui.hide_locked = !g_ui.hide_locked;
			else if (hr.arg == 3) g_ui.installed_only = !g_ui.installed_only;
			else if (hr.arg == 4) { g_ui.sort_col = (g_ui.sort_col + 1) % 6; g_ui.sort_asc = (g_ui.sort_col != 3); }
			g_ui.selected = 0;
			g_ui.scroll_offset = 0;
			return true;
		case 4: /* sortable column header */
			if (g_ui.sort_col == hr.arg) g_ui.sort_asc = !g_ui.sort_asc;
			else { g_ui.sort_col = hr.arg; g_ui.sort_asc = (hr.arg != 3); }
			g_ui.selected = 0;
			g_ui.scroll_offset = 0;
			return true;
		case 5: /* server row */
			g_ui.search_focused = false;
			g_ui.direct_ip_open = false;
			g_ui.selected = hr.arg;
			if (double_click && g_ui.view_mode == 0) join_selected_server();
			return true;
		case 6: /* favourite star */
		{
			auto filtered = get_filtered_server_indices(nullptr, nullptr);
			if (hr.arg >= 0 && hr.arg < (int)filtered.size())
			{
				toggle_server_favourite(g_ui.servers[filtered[hr.arg]]);
			}
			return true;
		}
		case 7: /* footer / modal action button */
			trigger_browser_action(hr.arg);
			return true;
		case 8: /* search box */
			hit_search = true;
			g_ui.direct_ip_open = false;
			g_ui.search_focused = true;
			return true;
		case 12: /* direct IP input box inside FILTERS modal */
			hit_direct = true;
			g_ui.search_focused = false;
			g_ui.direct_ip_open = true;
			return true;
		case 9: /* page prev */
			g_ui.scroll_offset = std::max(0, g_ui.scroll_offset - 11);
			return true;
		case 10: /* page next */
		{
			auto filtered = get_filtered_server_indices(nullptr, nullptr);
			int max_off = std::max(0, (int)filtered.size() - 11);
			g_ui.scroll_offset = std::min(max_off, g_ui.scroll_offset + 11);
			return true;
		}
		case 11: /* header view switcher */
			g_ui.view_mode = hr.arg;
			if (hr.arg == 1 && !g_ui.ares_loaded) refresh_ui_ares();
			if (hr.arg == 2) refresh_ui_ares_stats();
			return true;
		}
	}
	if (!hit_search) g_ui.search_focused = false;
	if (!hit_direct) g_ui.direct_ip_open = false;
	return true;
}

bool oh2_browser_on_mouse_wheel(int delta)
{
	if (!g_ui.visible) return false;
	int step = (delta > 0) ? -1 : 1;
	if (g_ui.view_mode == 0)
	{
		auto filtered = get_filtered_server_indices(nullptr, nullptr);
		g_ui.selected += step;
		clamp_browser_scroll((int)filtered.size(), 11);
	}
	else if (g_ui.view_mode == 1 && !g_ui.ares_sessions.empty())
	{
		g_ui.ares_selected = std::max(0, std::min((int)g_ui.ares_sessions.size() - 1, g_ui.ares_selected + step));
	}
	return true;
}

bool oh2_browser_on_key(int vk_code)
{
	port_config const *pcfg_chk = port_get_config();
	if (pcfg_chk && pcfg_chk->xbox_authentic) return false;
	if (vk_code == VK_F2)
	{
		oh2_browser_set_visible(!g_ui.visible);
		return true;
	}
	if (!g_ui.visible) return false;
	if (g_ui.quit_prompt_open)
	{
		if (vk_code == VK_UP || vk_code == VK_DOWN || vk_code == VK_LEFT || vk_code == VK_RIGHT || vk_code == VK_TAB)
		{
			g_ui.quit_choice = g_ui.quit_choice ? 0 : 1;
			return true;
		}
		if (vk_code == VK_ESCAPE || vk_code == VK_BACK)
		{
			g_ui.quit_prompt_open = false;
			return true;
		}
		if (vk_code == VK_RETURN || vk_code == VK_SPACE)
		{
			if (g_ui.quit_choice == 0)
			{
				extern void main_exit_game(void);
				port_log("quit: confirmed by user in server browser, exiting cleanly");
				g_ui.quit_prompt_open = false;
				g_ui.visible = false;
				port_request_exit();
				main_exit_game();
			}
			else
			{
				g_ui.quit_prompt_open = false;
			}
			return true;
		}
		return true;
	}
	/* Inline text input capture for Direct IP or Search box */
	if (g_ui.direct_ip_open)
	{
		if (vk_code == VK_ESCAPE) { g_ui.direct_ip_open = false; return true; }
		if (vk_code == VK_BACK) { if (!g_ui.direct_ip_text.empty()) g_ui.direct_ip_text.pop_back(); return true; }
		if (vk_code == VK_RETURN) { join_direct_ip(g_ui.direct_ip_text); return true; }
		return true;
	}
	if (g_ui.search_focused)
	{
		if (vk_code == VK_ESCAPE)
		{
			if (!g_ui.search_query.empty()) g_ui.search_query.clear();
			else g_ui.search_focused = false;
			g_ui.selected = 0; g_ui.scroll_offset = 0;
			return true;
		}
		if (vk_code == VK_BACK)
		{
			if (!g_ui.search_query.empty()) g_ui.search_query.pop_back();
			g_ui.selected = 0; g_ui.scroll_offset = 0;
			return true;
		}
		if (vk_code == VK_RETURN) { g_ui.search_focused = false; return true; }
		return true;
	}

	if (vk_code == VK_F10 || vk_code == 'X')
	{
		g_ui.quit_prompt_open = true;
		g_ui.quit_choice = 0;
		return true;
	}
	if (vk_code == VK_ESCAPE || vk_code == VK_BACK)
	{
		trigger_browser_action(7);
		return true;
	}
	if (vk_code == VK_OEM_2 && g_ui.view_mode == 0) { g_ui.filters_modal_open = true; g_ui.search_focused = true; return true; } /* '/' */
	if (vk_code == 'D' && g_ui.view_mode == 0) { g_ui.filters_modal_open = true; g_ui.direct_ip_open = true; return true; }
	if (vk_code == 'S') { trigger_browser_action(6); return true; }
	if (vk_code == 'M') { trigger_browser_action(5); return true; }
	if (vk_code == 'H') { trigger_browser_action(3); return true; }
	if (vk_code == 'V' && g_ui.view_mode == 0) { trigger_browser_action(2); return true; }
	if (vk_code == 'C' && g_ui.view_mode == 0) { g_ui.source_filter = (g_ui.source_filter + 1) % 3; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == 'F' && g_ui.view_mode == 0) { trigger_browser_action(8); return true; }
	if (vk_code == 'G' && g_ui.view_mode == 0) { g_ui.hide_empty = !g_ui.hide_empty; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == 'L' && g_ui.view_mode == 0) { g_ui.hide_locked = !g_ui.hide_locked; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == 'I' && g_ui.view_mode == 0) { g_ui.installed_only = !g_ui.installed_only; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == 'O' && g_ui.view_mode == 0) { g_ui.sort_col = (g_ui.sort_col + 1) % 6; g_ui.sort_asc = (g_ui.sort_col != 3); g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code >= '1' && vk_code <= '7')
	{
		g_ui.view_mode = 0;
		g_ui.browser_tab = vk_code - '1';
		g_ui.selected = 0;
		g_ui.scroll_offset = 0;
		return true;
	}
	if (vk_code == 'Q') { g_ui.view_mode = 0; g_ui.browser_tab = (g_ui.browser_tab + 6) % 7; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == 'E') { g_ui.view_mode = 0; g_ui.browser_tab = (g_ui.browser_tab + 1) % 7; g_ui.selected = 0; g_ui.scroll_offset = 0; return true; }
	if (vk_code == VK_TAB)
	{
		g_ui.view_mode = (g_ui.view_mode + 1) % 3;
		if (g_ui.view_mode == 0 && !g_ui.loaded) refresh_ui_servers();
		if (g_ui.view_mode == 1 && !g_ui.ares_loaded) refresh_ui_ares();
		if (g_ui.view_mode == 2 && !g_ui.ares_stats_queried) refresh_ui_ares_stats();
		return true;
	}
	if (vk_code == VK_F5 || vk_code == 'R') { trigger_browser_action(1); return true; }
	if (g_ui.view_mode == 0)
	{
		auto filtered = get_filtered_server_indices(nullptr, nullptr);
		if (vk_code == VK_UP) { g_ui.selected--; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_DOWN) { g_ui.selected++; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_PRIOR) { g_ui.selected -= 11; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_NEXT) { g_ui.selected += 11; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_HOME) { g_ui.selected = 0; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_END) { g_ui.selected = (int)filtered.size() - 1; clamp_browser_scroll((int)filtered.size(), 11); return true; }
		if (vk_code == VK_RETURN) { join_selected_server(); return true; }
	}
	else if (g_ui.view_mode == 1)
	{
		if (vk_code == VK_UP && g_ui.ares_selected > 0) { g_ui.ares_selected--; return true; }
		if (vk_code == VK_DOWN && g_ui.ares_selected + 1 < (int)g_ui.ares_sessions.size()) { g_ui.ares_selected++; return true; }
		if (vk_code == VK_RETURN && g_ui.ares_selected >= 0 && g_ui.ares_selected < (int)g_ui.ares_sessions.size())
		{
			port_config const *pcfg = port_get_config();
			s_ares_ui_entry const &ent = g_ui.ares_sessions[g_ui.ares_selected];
			std::string join_addr = ent.address;
			if (pcfg && pcfg->ares_url[0])
			{
				oh2_blf_xsir xsir = {};
				std::string err;
				if (oh2_ares_session_get_by_id(pcfg->ares_url, ent.session_id, &xsir, &err))
				{
					std::string ip, mp, vr, nm;
					uint16_t prt = 0;
					if (oh2_ares_decode_secure_address(xsir.secure_address, &ip, &prt, &mp, &vr, &nm) && prt > 0)
					{
						char ab[96];
						_snprintf_s(ab, sizeof(ab), _TRUNCATE, "%s:%u", ip.c_str(), (unsigned)prt);
						join_addr = ab;
					}
				}
			}
			if (!join_addr.empty())
			{
				oh2_join_result jr;
				if (oh2_client_connect_udp(join_addr.c_str(), "Spartan", &jr))
				{
					launch_joined_match(jr, join_addr.c_str());
				}
			}
			return true;
		}
	}
	return false;
}

static void draw_centered_text(float vw, float vh, float x, float y, float w, float h, float scale, char const *txt, float r, float g, float b, float a)
{
	float tw = measure_text_width(scale, txt);
	float tx = x + std::max(2.0f, (w - tw) * 0.5f);
	float ty = y + (h - 9.5f * scale) * 0.5f;
	submit_text(vw, vh, tx, ty, scale, txt, r, g, b, a);
}

static void draw_content_badge(float vw, float vh, float x, float y, float h, float s, bool is_mcc)
{
	char const *lbl = is_mcc ? "MCC" : "XBOX";
	float sc = 1.02f * s;
	float bw = is_mcc ? (38.0f * s) : (42.0f * s);
	float bh = h;
	if (is_mcc)
	{
		submit_rect(vw, vh, x, y, bw, bh, 0.34f, 0.25f, 0.06f, 0.90f);
		submit_rect(vw, vh, x, y, bw, 1.0f, 0.88f, 0.70f, 0.26f, 0.85f);
		submit_rect(vw, vh, x, y + bh - 1.0f, bw, 1.0f, 0.88f, 0.70f, 0.26f, 0.65f);
		draw_centered_text(vw, vh, x, y, bw, bh, sc, lbl, 0.98f, 0.86f, 0.44f, 1.0f);
	}
	else
	{
		submit_rect(vw, vh, x, y, bw, bh, 0.07f, 0.27f, 0.14f, 0.90f);
		submit_rect(vw, vh, x, y, bw, 1.0f, 0.36f, 0.82f, 0.48f, 0.82f);
		submit_rect(vw, vh, x, y + bh - 1.0f, bw, 1.0f, 0.36f, 0.82f, 0.48f, 0.62f);
		draw_centered_text(vw, vh, x, y, bw, bh, sc, lbl, 0.56f, 0.94f, 0.64f, 1.0f);
	}
}

/* Draws a crisp Halo 2 chamfered button using real Nano-Banana PNG textures (zero code-drawn fake chrome!). */
static void draw_h2_button(float vw, float vh, float x, float y, float w, float h, float s,
	char const *label, bool primary, bool hovered, int hit_kind, int hit_arg, float font_scale_override = 0.0f)
{
	int btn_tex = (primary || hovered) ? g_chrome.sb_btn_active : g_chrome.sb_btn_normal;
	if (btn_tex >= VK_TEX_USER_FIRST)
	{
		float tint = (hovered && !primary) ? 1.0f : (primary ? 1.0f : 0.96f);
		float al   = primary ? 0.98f : (hovered ? 0.96f : 0.94f);
		submit_textured_uv_rect(vw, vh, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, btn_tex, tint, tint, tint, al);
	}
	else
	{
		int fb_tex = resolve_native_ui_tex("ui\\screens\\game_shell\\pregame_lobby\\button", (primary || hovered) ? 1 : 0);
		if (fb_tex >= VK_TEX_USER_FIRST)
			submit_textured_uv_rect(vw, vh, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, fb_tex, 0.9f, 0.95f, 1.0f, 0.92f);
	}
	float fsc = (font_scale_override > 0.0f) ? font_scale_override : (1.36f * s);
	draw_centered_text(vw, vh, x, y, w, h, fsc, label,
		(primary || hovered) ? 1.0f : 0.92f,
		(primary || hovered) ? 1.0f : 0.95f,
		(primary || hovered) ? 1.0f : 0.99f, 1.0f);
	g_ui.hit_rects.push_back({ x, y, x + w, y + h, hit_kind, hit_arg });
}

/* Compact server-rack icon matching the approved Halo 2 mockup row dedicated icon */
static void draw_h2_server_icon(float vw, float vh, float cx, float cy, float sz, float r, float g, float b, float a)
{
	float w = sz * 0.92f;
	float h = sz * 0.25f;
	float gap = sz * 0.09f;
	float y0 = cy - (h * 3.0f + gap * 2.0f) * 0.5f;
	float x0 = cx - w * 0.5f;
	for (int k = 0; k < 3; k++)
	{
		float y = y0 + (float)k * (h + gap);
		submit_rect(vw, vh, x0, y, w, h, r, g, b, a * 0.85f);
		submit_rect(vw, vh, x0 + 1.5f, y + h * 0.35f, h * 0.6f, h * 0.35f, 0.02f, 0.08f, 0.16f, a);
	}
}

/* Small circular Xbox yellow Y badge matching the approved render's bottom-center nav prompt */
static void draw_h2_y_badge(float vw, float vh, float cx, float cy, float d, float s)
{
	/* Crisp bright Halo 2 Xbox yellow circular Y button */
	if (g_chrome.dot_glow >= VK_TEX_USER_FIRST)
	{
		submit_textured_rect(vw, vh, cx - d * 0.62f, cy - d * 0.62f, d * 1.24f, d * 1.24f,
			g_chrome.dot_glow, 1.0f, 0.86f, 0.16f, 0.72f);
		submit_textured_rect(vw, vh, cx - d * 0.5f, cy - d * 0.5f, d, d,
			g_chrome.dot_glow, 1.0f, 0.88f, 0.22f, 1.0f);
		submit_textured_rect(vw, vh, cx - d * 0.44f, cy - d * 0.44f, d * 0.88f, d * 0.88f,
			g_chrome.dot_glow, 1.0f, 0.88f, 0.22f, 1.0f);
	}
	else
	{
		submit_rect(vw, vh, cx - d * 0.46f, cy - d * 0.46f, d * 0.92f, d * 0.92f, 0.98f, 0.84f, 0.20f, 1.0f);
	}
	draw_centered_text(vw, vh, cx - d * 0.5f, cy - d * 0.5f, d, d, 1.12f * s, "Y", 0.04f, 0.06f, 0.02f, 1.0f);
}

static void uppercase_copy(char const *src, char *dst, size_t cap)
{
	if (!dst || cap == 0) return;
	size_t i = 0;
	if (src)
	{
		for (; src[i] && i + 1 < cap; i++)
		{
			unsigned char c = (unsigned char)src[i];
			dst[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : (char)c;
		}
	}
	dst[i] = '\0';
}

void oh2_browser_render_overlay(float viewport_w, float viewport_h)
{
	port_config const *pcfg_r = port_get_config();
	if (pcfg_r && pcfg_r->xbox_authentic) return;
	if (!g_ui.visible || !vk_renderer_is_initialized()) return;
	load_browser_favourites();
	if (!g_ui.loaded && g_ui.view_mode == 0) refresh_ui_servers();
	if (!g_ui.ares_loaded && g_ui.view_mode == 1) refresh_ui_ares();
	ensure_font_tex();
	ensure_chrome_textures();

	g_ui.hit_rects.clear();

	/* Soft atmospheric dim over the live Halo 2 main menu backdrop (suppresses underlying menu text bleed) */
	submit_rect(viewport_w, viewport_h, 0.0f, 0.0f, viewport_w, viewport_h, 0.008f, 0.025f, 0.065f, 0.80f);

	oh2_browser_frame_rect f = oh2_browser_compute_frame_rect(viewport_w, viewport_h);
	float const s = f.scale;
	float const fw = f.x1 - f.x0;
	float const fh = f.y1 - f.y0;

	/* 1. Main Halo 2 Select Map Frame (real extracted Nano-Banana PNG asset) */
	if (g_chrome.sb_main_frame >= VK_TEX_USER_FIRST)
	{
		submit_textured_uv_rect(viewport_w, viewport_h, f.x0, f.y0, fw, fh, 0.0f, 0.0f, 1.0f, 1.0f,
			g_chrome.sb_main_frame, 1.0f, 1.0f, 1.0f, 0.98f);
	}
	else
	{
		draw_h2_fs_dialog_frame(viewport_w, viewport_h, f);
	}

	/* Title inside raised top-left angled tab */
	char const *title = (g_ui.view_mode == 0) ? "SERVER BROWSER"
		: (g_ui.view_mode == 1) ? "MATCHMAKING"
		: "SERVICE RECORD";
	float title_sc = 3.20f * s;
	float title_y = f.y0 + 18.0f * s;
	submit_text(viewport_w, viewport_h, f.x0 + 30.0f * s, title_y + 1.5f * s, title_sc, title, 0.01f, 0.04f, 0.09f, 0.85f);
	submit_text(viewport_w, viewport_h, f.x0 + 29.0f * s, title_y, title_sc, title, 0.95f, 0.98f, 1.0f, 1.0f);

	/* Right-aligned live population counter sitting cleanly on the open shelf above the right shoulder */
	int total_players = 0, dedi_count = 0;
	auto filtered = get_filtered_server_indices(&total_players, &dedi_count);
	{
		if (g_ui.view_mode == 0)
		{
			char top_ln[64], bot_ln[96];
			if (filtered.size() != g_ui.servers.size())
				_snprintf_s(top_ln, sizeof(top_ln), _TRUNCATE, "%d OF %d SERVERS", (int)filtered.size(), (int)g_ui.servers.size());
			else
				_snprintf_s(top_ln, sizeof(top_ln), _TRUNCATE, "%d %s", (int)filtered.size(), filtered.size() == 1 ? "SERVER" : "SERVERS");
			_snprintf_s(bot_ln, sizeof(bot_ln), _TRUNCATE, "%d PLAYERS   |   %d DEDICATED", total_players, dedi_count);
			float tw1 = measure_text_width(1.92f * s, top_ln);
			float tw2 = measure_text_width(1.32f * s, bot_ln);
			submit_text(viewport_w, viewport_h, f.x1 - tw1 - 12.0f * s, f.y0 + 16.0f * s, 1.92f * s, top_ln, 0.97f, 0.99f, 1.0f, 1.0f);
			submit_text(viewport_w, viewport_h, f.x1 - tw2 - 12.0f * s, f.y0 + 44.0f * s, 1.32f * s, bot_ln, 0.72f, 0.85f, 0.96f, 0.94f);
		}
		else
		{
			char const *rtag = "FABERLIVE NETWORK";
			float tw = measure_text_width(1.42f * s, rtag);
			submit_text(viewport_w, viewport_h, f.x1 - tw - 12.0f * s, f.y0 + 36.0f * s, 1.42f * s, rtag, 0.72f, 0.88f, 0.98f, 0.94f);
		}
	}

	float const ix = f.inner_x0;
	float const iy = f.inner_y0;
	float const iw = f.inner_x1 - f.inner_x0;
	float const ih = f.inner_y1 - f.inner_y0;
	int lock_tex = resolve_native_ui_tex("ui\\list_skins\\variants\\lock", 0);
	int const visible_rows = 11;

	if (g_ui.view_mode == 0)
	{
		/* ---- Column Header Strip (exact clean OpenCE/Halo 2 proportion) ---- */
		float const hdr_h = 30.0f * s;
		float const hdr_y = iy;
		static float const k_col_pct[7] = { 0.00f, 0.31f, 0.54f, 0.72f, 0.82f, 0.90f, 1.00f };
		static char const *k_col_titles[6] = { "SERVER NAME", "MAP", "GAME", "PLAYERS", "REGION", "PING" };
		float col_x[7];
		for (int k = 0; k < 7; k++) col_x[k] = ix + iw * k_col_pct[k];

		submit_rect(viewport_w, viewport_h, ix, hdr_y, iw, hdr_h, 0.06f, 0.16f, 0.28f, 0.52f);
		submit_rect(viewport_w, viewport_h, ix, hdr_y, iw, 1.0f, 0.58f, 0.76f, 0.92f, 0.42f);
		submit_rect(viewport_w, viewport_h, ix, hdr_y + hdr_h - 1.2f, iw, 1.2f, 0.68f, 0.84f, 0.96f, 0.62f);

		for (int c = 0; c < 6; c++)
		{
			bool sorted = (g_ui.sort_col == c);
			float x0 = col_x[c];
			float x1 = col_x[c + 1];
			float cw = x1 - x0;
			float sc = 1.38f * s;
			float tw = measure_text_width(sc, k_col_titles[c]);
			float tx = (c < 3) ? (x0 + (c == 0 ? 50.0f * s : 6.0f * s))
				: (c == 5 ? (x1 - tw - (sorted ? 18.0f * s : 12.0f * s))
				          : (x0 + (cw - tw - (sorted ? 12.0f * s : 0.0f)) * 0.5f));
			submit_text(viewport_w, viewport_h, tx, hdr_y + (hdr_h - 13.0f * s) * 0.5f, sc, k_col_titles[c],
				sorted ? 0.98f : 0.78f, sorted ? 1.0f : 0.88f, 1.0f, 1.0f);
			if (sorted)
			{
				draw_h2_triangle(viewport_w, viewport_h, tx + tw + 13.0f * s, hdr_y + hdr_h * 0.52f, 8.0f * s, g_ui.sort_asc, 0.82f, 0.94f, 1.0f, 1.0f);
			}
			g_ui.hit_rects.push_back({ x0, hdr_y, x1, hdr_y + hdr_h, 4, c });
		}

		/* ---- 11 Spacious Server Rows + Bottom Navigation Strip inside Main Frame ---- */
		float const nav_h = 40.0f * s;
		float const nav_y = f.inner_y1 - nav_h + 2.0f * s;
		float const rows_y = hdr_y + hdr_h + 3.0f * s;
		float const rows_h = std::max(80.0f, nav_y - rows_y - 6.0f * s);
		float const row_h = rows_h / (float)visible_rows;
		clamp_browser_scroll((int)filtered.size(), visible_rows);

		if (filtered.empty())
		{
			char const *empty_title = g_ui.stats.error.empty()
				? (g_ui.browser_tab == 6 ? "NO FAVOURITE SERVERS SAVED YET." : "NO SERVERS MATCH YOUR CURRENT FILTERS.")
				: g_ui.stats.error.c_str();
			draw_centered_text(viewport_w, viewport_h, ix, rows_y + rows_h * 0.34f, iw, 28.0f * s, 1.72f * s, empty_title, 0.96f, 0.84f, 0.42f, 1.0f);
			draw_centered_text(viewport_w, viewport_h, ix, rows_y + rows_h * 0.50f, iw, 22.0f * s, 1.32f * s,
				"CLICK REFRESH, OR OPEN FILTERS FOR DIRECT IP AND HOST.", 0.72f, 0.86f, 0.98f, 0.90f);
		}
		else
		{
			for (int vi = 0; vi < visible_rows; vi++)
			{
				int fi = g_ui.scroll_offset + vi;
				if (fi >= (int)filtered.size()) break;
				oh2_server_entry const &srv = g_ui.servers[filtered[fi]];
				float ry = rows_y + (float)vi * row_h;
				bool sel = (fi == g_ui.selected);
				bool hov = (fi == g_ui.hovered_row && !sel);
				bool is_fav = server_is_favourite(srv);
				bool is_mcc = (_stricmp(srv.content_family.c_str(), "mcc") == 0);

				if (sel && g_chrome.sb_row_selected >= VK_TEX_USER_FIRST)
				{
					submit_textured_uv_rect(viewport_w, viewport_h, ix, ry, iw, row_h, 0.0f, 0.0f, 1.0f, 1.0f,
						g_chrome.sb_row_selected, 1.0f, 1.0f, 1.0f, 0.96f);
				}
				else if (hov && g_chrome.sb_row_selected >= VK_TEX_USER_FIRST)
				{
					submit_textured_uv_rect(viewport_w, viewport_h, ix, ry, iw, row_h, 0.0f, 0.0f, 1.0f, 1.0f,
						g_chrome.sb_row_selected, 0.92f, 0.96f, 1.0f, 0.36f);
				}
				else if (vi < visible_rows - 1)
				{
					submit_rect(viewport_w, viewport_h, ix + 6.0f * s, ry + row_h - 1.0f, iw - 12.0f * s, 1.0f,
						0.45f, 0.66f, 0.86f, 0.22f);
				}

				float rsc = 1.44f * s;
				float text_y = ry + (row_h - 14.0f * s) * 0.5f;
				float tr = sel ? 1.0f : 0.90f, tg = sel ? 1.0f : 0.94f, tb = sel ? 1.0f : 0.98f;

				/* Star (gold filled when favourited, outline on selected/hovered) */
				if (is_fav || sel || hov)
				{
					draw_h2_star(viewport_w, viewport_h, col_x[0] + 15.0f * s, ry + row_h * 0.5f, 13.5f * s, is_fav,
						is_fav ? 0.98f : 0.78f, is_fav ? 0.80f : 0.90f, is_fav ? 0.24f : 1.0f, is_fav ? 1.0f : 0.90f);
				}
				g_ui.hit_rects.push_back({ col_x[0], ry, col_x[0] + 28.0f * s, ry + row_h, 6, fi });

				/* Lock or dedicated server-rack icon */
				float icon_cx = col_x[0] + 35.0f * s;
				if (srv.password)
				{
					float lw = 11.0f * s, lh = 14.5f * s;
					if (lock_tex >= VK_TEX_USER_FIRST)
						submit_textured_uv_rect(viewport_w, viewport_h, icon_cx - lw * 0.5f, ry + (row_h - lh) * 0.5f, lw, lh, 0, 0, 1, 1, lock_tex, 0.86f, 0.92f, 0.98f, 0.95f);
					else
						submit_rect(viewport_w, viewport_h, icon_cx - 5.0f * s, ry + (row_h - 11.0f * s) * 0.5f, 10.0f * s, 11.0f * s, 0.90f, 0.92f, 0.96f, 0.95f);
				}
				else if (srv.dedicated && sel)
				{
					draw_h2_server_icon(viewport_w, viewport_h, icon_cx, ry + row_h * 0.5f, 14.0f * s, 0.72f, 0.88f, 1.0f, 0.96f);
				}

				char name_buf[48];
				int max_name_c = std::max(10, (int)((col_x[1] - (col_x[0] + 50.0f * s)) / (7.5f * s)));
				oh2_browser_truncate_text(srv.name.c_str(), max_name_c, name_buf, sizeof(name_buf));
				submit_text(viewport_w, viewport_h, col_x[0] + 50.0f * s, text_y, rsc, name_buf, tr, tg, tb, 1.0f);

				/* Map badge + Map name */
				float badge_h = 17.5f * s;
				draw_content_badge(viewport_w, viewport_h, col_x[1] + 4.0f * s, ry + (row_h - badge_h) * 0.5f, badge_h, s, is_mcc);
				float map_tx = col_x[1] + (is_mcc ? 50.0f : 54.0f) * s;
				char map_buf[32];
				int max_map_c = std::max(8, (int)((col_x[2] - map_tx - 6.0f * s) / (7.5f * s)));
				oh2_browser_truncate_text(srv.map.c_str(), max_map_c, map_buf, sizeof(map_buf));
				submit_text(viewport_w, viewport_h, map_tx, text_y, rsc, map_buf, tr, tg, tb, 1.0f);

				/* Uppercase Mode name */
				char mode_up[28];
				char const *mode_src = srv.gametype.empty() ? srv.variant.c_str() : srv.gametype.c_str();
				uppercase_copy(mode_src, mode_up, sizeof(mode_up));
				if (strcmp(mode_up, "KOTH") == 0) strcpy_s(mode_up, "KING OF THE HILL");
				char mode_buf[24];
				int max_mode_c = std::max(6, (int)((col_x[3] - col_x[2] - 8.0f * s) / (7.2f * s)));
				oh2_browser_truncate_text(mode_up, max_mode_c, mode_buf, sizeof(mode_buf));
				submit_text(viewport_w, viewport_h, col_x[2] + 6.0f * s, text_y, 1.38f * s, mode_buf, tr, tg, tb, 1.0f);

				/* Players (centered) */
				char ply_buf[20];
				_snprintf_s(ply_buf, sizeof(ply_buf), _TRUNCATE, "%d / %d", srv.players, srv.max_players);
				draw_centered_text(viewport_w, viewport_h, col_x[3], ry, col_x[4] - col_x[3], row_h, 1.40f * s, ply_buf, tr, tg, tb, 1.0f);

				/* Region (centered) */
				char reg_buf[12];
				oh2_browser_truncate_text(srv.region.empty() ? "---" : srv.region.c_str(), 6, reg_buf, sizeof(reg_buf));
				draw_centered_text(viewport_w, viewport_h, col_x[4], ry, col_x[5] - col_x[4], row_h, 1.38f * s, reg_buf, 0.80f, 0.90f, 0.98f, 0.96f);

				/* Color-coded Ping (right-aligned) */
				char ping_buf[16];
				float pr = 0.70f, pg = 0.82f, pb = 0.94f;
				if (srv.ping_ms >= 0)
				{
					_snprintf_s(ping_buf, sizeof(ping_buf), _TRUNCATE, "%d ms", srv.ping_ms);
					if (srv.ping_ms < 80)       { pr = 0.36f; pg = 0.86f; pb = 0.56f; }
					else if (srv.ping_ms < 160) { pr = 0.94f; pg = 0.78f; pb = 0.28f; }
					else                        { pr = 0.93f; pg = 0.42f; pb = 0.35f; }
				}
				else
				{
					_snprintf_s(ping_buf, sizeof(ping_buf), _TRUNCATE, "---");
				}
				float ptw = measure_text_width(1.40f * s, ping_buf);
				submit_text(viewport_w, viewport_h, col_x[6] - ptw - 10.0f * s, text_y, 1.40f * s, ping_buf, pr, pg, pb, 1.0f);

				g_ui.hit_rects.push_back({ col_x[0] + 28.0f * s, ry, col_x[6], ry + row_h, 5, fi });
			}
		}

		/* ---- Bottom Navigation Strip inside Main Frame: < ALL GAMES >  |  (Y) ADD FAVOURITE  |  < PAGE 1 / 3 > ---- */
		static char const *k_tab_names[7] = { "ALL GAMES", "DEDICATED", "MULTIPLAYER", "CO-OP", "FORGE", "LAN", "FAVOURITES" };
		char const *tab_lbl = k_tab_names[g_ui.browser_tab];
		float nav_mid_y = nav_y + nav_h * 0.5f;
		float lx = ix + 48.0f * s;
		draw_h2_arrow_horiz(viewport_w, viewport_h, lx, nav_mid_y, 12.0f * s, true, 0.76f, 0.88f, 0.98f, 0.95f);
		g_ui.hit_rects.push_back({ lx - 14.0f * s, nav_y, lx + 14.0f * s, nav_y + nav_h, 1, (g_ui.browser_tab + 6) % 7 });
		draw_centered_text(viewport_w, viewport_h, lx + 16.0f * s, nav_y, 118.0f * s, nav_h, 1.38f * s, tab_lbl, 0.92f, 0.96f, 1.0f, 1.0f);
		g_ui.hit_rects.push_back({ lx + 16.0f * s, nav_y, lx + 134.0f * s, nav_y + nav_h, 1, (g_ui.browser_tab + 1) % 7 });
		draw_h2_arrow_horiz(viewport_w, viewport_h, lx + 148.0f * s, nav_mid_y, 12.0f * s, false, 0.76f, 0.88f, 0.98f, 0.95f);
		g_ui.hit_rects.push_back({ lx + 134.0f * s, nav_y, lx + 162.0f * s, nav_y + nav_h, 1, (g_ui.browser_tab + 1) % 7 });

		/* Center (Y) ADD FAVOURITE */
		if (!filtered.empty() && g_ui.selected >= 0 && g_ui.selected < (int)filtered.size())
		{
			bool sel_fav = server_is_favourite(g_ui.servers[filtered[g_ui.selected]]);
			char const *fav_lbl = sel_fav ? "REMOVE FAVOURITE" : "ADD FAVOURITE";
			float flw = measure_text_width(1.38f * s, fav_lbl);
			float d = 19.0f * s;
			float total_fw = d + 10.0f * s + flw;
			float fx = ix + (iw - total_fw) * 0.5f;
			draw_h2_y_badge(viewport_w, viewport_h, fx + d * 0.5f, nav_mid_y, d, s);
			submit_text(viewport_w, viewport_h, fx + d + 10.0f * s, nav_y + (nav_h - 13.0f * s) * 0.5f, 1.38f * s, fav_lbl, 0.82f, 0.91f, 0.99f, 0.96f);
			g_ui.hit_rects.push_back({ fx - 8.0f * s, nav_y, fx + total_fw + 8.0f * s, nav_y + nav_h, 7, 2 });
		}

		/* Right < PAGE X / Y > */
		int total_pages = std::max(1, ((int)filtered.size() + visible_rows - 1) / visible_rows);
		int cur_page = (g_ui.scroll_offset / visible_rows) + 1;
		char pg_buf[24];
		_snprintf_s(pg_buf, sizeof(pg_buf), _TRUNCATE, "PAGE %d / %d", cur_page, total_pages);
		float r_edge = f.inner_x1 - 36.0f * s;
		draw_h2_arrow_horiz(viewport_w, viewport_h, r_edge, nav_mid_y, 12.0f * s, false,
			cur_page < total_pages ? 0.84f : 0.40f, cur_page < total_pages ? 0.92f : 0.50f, 1.0f, cur_page < total_pages ? 0.96f : 0.55f);
		g_ui.hit_rects.push_back({ r_edge - 14.0f * s, nav_y, r_edge + 14.0f * s, nav_y + nav_h, 10, 0 });
		draw_centered_text(viewport_w, viewport_h, r_edge - 122.0f * s, nav_y, 108.0f * s, nav_h, 1.36f * s, pg_buf, 0.90f, 0.95f, 1.0f, 1.0f);
		draw_h2_arrow_horiz(viewport_w, viewport_h, r_edge - 134.0f * s, nav_mid_y, 12.0f * s, true,
			cur_page > 1 ? 0.84f : 0.40f, cur_page > 1 ? 0.92f : 0.50f, 1.0f, cur_page > 1 ? 0.96f : 0.55f);
		g_ui.hit_rects.push_back({ r_edge - 148.0f * s, nav_y, r_edge - 120.0f * s, nav_y + nav_h, 9, 0 });
	}
	else if (g_ui.view_mode == 1)
	{
		/* ---- MATCHMAKING VIEW INSIDE REAL h2_sb_main_frame.png ---- */
		float list_y = iy + 10.0f * s;
		submit_text(viewport_w, viewport_h, ix + 10.0f * s, list_y, 1.48f * s, "BLAM LIVE MATCHMAKING  |  LIVE.HALOSTATS.CC", 0.78f, 0.92f, 1.0f, 0.96f);
		list_y += 32.0f * s;
		submit_rect(viewport_w, viewport_h, ix, list_y, iw, 28.0f * s, 0.06f, 0.16f, 0.28f, 0.54f);
		submit_rect(viewport_w, viewport_h, ix, list_y + 27.0f * s, iw, 1.2f, 0.68f, 0.84f, 0.96f, 0.62f);
		submit_text(viewport_w, viewport_h, ix + 16.0f * s, list_y + 8.0f * s, 1.32f * s, "SESSION NAME", 0.86f, 0.94f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, ix + iw * 0.46f, list_y + 8.0f * s, 1.32f * s, "MAP", 0.86f, 0.94f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, ix + iw * 0.68f, list_y + 8.0f * s, 1.32f * s, "MODE", 0.86f, 0.94f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, ix + iw * 0.88f, list_y + 8.0f * s, 1.32f * s, "SLOTS", 0.86f, 0.94f, 1.0f, 1.0f);
		list_y += 34.0f * s;
		if (g_ui.ares_sessions.empty())
		{
			draw_centered_text(viewport_w, viewport_h, ix, list_y + 60.0f * s, iw, 34.0f * s, 1.65f * s,
				g_ui.ares_error.empty() ? "NO BLAM LIVE SESSIONS FOUND." : g_ui.ares_error.c_str(), 0.96f, 0.84f, 0.42f, 1.0f);
		}
		else
		{
			float rh = 34.0f * s;
			for (size_t i = 0; i < g_ui.ares_sessions.size() && list_y + rh < f.inner_y1 - 10.0f * s; i++)
			{
				s_ares_ui_entry const &ent = g_ui.ares_sessions[i];
				bool sel = ((int)i == g_ui.ares_selected);
				if (sel && g_chrome.sb_row_selected >= VK_TEX_USER_FIRST)
					submit_textured_uv_rect(viewport_w, viewport_h, ix, list_y, iw, rh, 0, 0, 1, 1, g_chrome.sb_row_selected, 1, 1, 1, 0.96f);
				char c_sl[16];
				_snprintf_s(c_sl, sizeof(c_sl), _TRUNCATE, "%u / %u", (unsigned)ent.filled_slots, (unsigned)(ent.filled_slots + ent.open_slots));
				submit_text(viewport_w, viewport_h, ix + 16.0f * s, list_y + 10.0f * s, 1.40f * s, ent.name.c_str(), 1, 1, 1, 1);
				submit_text(viewport_w, viewport_h, ix + iw * 0.46f, list_y + 10.0f * s, 1.40f * s, ent.map.c_str(), 0.86f, 0.94f, 1, 1);
				submit_text(viewport_w, viewport_h, ix + iw * 0.68f, list_y + 10.0f * s, 1.40f * s, ent.variant.c_str(), 0.86f, 0.94f, 1, 1);
				submit_text(viewport_w, viewport_h, ix + iw * 0.88f, list_y + 10.0f * s, 1.40f * s, c_sl, 0.86f, 0.94f, 1, 1);
				list_y += rh + 2.0f * s;
			}
		}
	}
	else
	{
		/* ---- SERVICE RECORD VIEW INSIDE REAL h2_sb_main_frame.png ---- */
		bool ws_ok = false;
		char peer_id[128] = "-", sid_str[64] = "-", sig_state[32] = "IDLE";
		uint32_t sig_count = 0;
		oh2_ares_get_runtime_summary(&ws_ok, peer_id, sizeof(peer_id), sid_str, sizeof(sid_str), sig_state, sizeof(sig_state), &sig_count);
		oh2_mp_sync_stats cli_st = {}, srv_st = {};
		oh2_mp_client_get_stats(&cli_st);
		oh2_mp_server_get_stats(&srv_st);
		s_oh2_faberlive_profile const *flp = oh2_faberlive_get_cached_profile();
		float y = iy + 18.0f * s;
		char buf[256];
		if (flp && flp->has_gamertag)
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s   —   TOUR %d  /  RANK %d", flp->gamertag, flp->tour, flp->rank);
		else
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "HALO 2 SERVICE RECORD  (SIGN IN VIA FABERONLINE)");
		submit_text(viewport_w, viewport_h, ix + 18.0f * s, y, 2.00f * s, buf, 1.0f, 0.90f, 0.46f, 1.0f); y += 44.0f * s;
		submit_rect(viewport_w, viewport_h, ix + 12.0f * s, y, iw - 24.0f * s, 1.0f, 0.68f, 0.84f, 0.96f, 0.45f); y += 26.0f * s;
		if (g_ui.ares_stats_queried)
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "LIFETIME KILLS: %llu     |     LIFETIME DEATHS: %llu", (unsigned long long)g_ui.ares_kills, (unsigned long long)g_ui.ares_deaths);
		else
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s", g_ui.ares_stats_error.empty() ? "CLICK REFRESH TO QUERY LIVE STATS" : g_ui.ares_stats_error.c_str());
		submit_text(viewport_w, viewport_h, ix + 18.0f * s, y, 1.65f * s, buf, g_ui.ares_stats_queried ? 0.42f : 0.96f, g_ui.ares_stats_queried ? 0.94f : 0.84f, g_ui.ares_stats_queried ? 0.56f : 0.42f, 1.0f); y += 48.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "WEBSOCKET: %s    |    SIGNALLING: %s    |    HANDLED: %u", ws_ok ? "CONNECTED" : "OFFLINE", sig_state, (unsigned)sig_count);
		submit_text(viewport_w, viewport_h, ix + 18.0f * s, y, 1.42f * s, buf, 0.84f, 0.92f, 1.0f, 1.0f); y += 34.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "CLIENT SYNC: SENT=%u  RECV=%u  REJ=%u  REMOTE=%u", cli_st.packets_sent, cli_st.packets_recv, cli_st.packets_rejected, cli_st.remote_player_count);
		submit_text(viewport_w, viewport_h, ix + 18.0f * s, y, 1.42f * s, buf, 0.84f, 0.92f, 1.0f, 1.0f); y += 34.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "SERVER SYNC: SENT=%u  RECV=%u  REJ=%u  PEERS=%u", srv_st.packets_sent, srv_st.packets_recv, srv_st.packets_rejected, srv_st.active_peers);
		submit_text(viewport_w, viewport_h, ix + 18.0f * s, y, 1.42f * s, buf, 0.84f, 0.92f, 1.0f, 1.0f);
	}

	/* ---- 2. Separate Bottom Detail Card (real extracted h2_sb_detail_card.png!) ---- */
	float const dy0 = f.detail_y0;
	float const dh = f.detail_y1 - f.detail_y0;
	if (g_chrome.sb_detail_card >= VK_TEX_USER_FIRST)
	{
		submit_textured_uv_rect(viewport_w, viewport_h, f.x0, dy0, fw, dh, 0.0f, 0.0f, 1.0f, 1.0f,
			g_chrome.sb_detail_card, 1.0f, 1.0f, 1.0f, 0.98f);
	}
	if (g_ui.view_mode == 0 && !filtered.empty() && g_ui.selected >= 0 && g_ui.selected < (int)filtered.size())
	{
		oh2_server_entry const &sel_srv = g_ui.servers[filtered[g_ui.selected]];
		bool is_mcc = (_stricmp(sel_srv.content_family.c_str(), "mcc") == 0);
		float pad = 10.0f * s;
		float thumb_h = dh - pad * 2.0f;
		float thumb_w = thumb_h * (134.0f / 66.0f); /* wide crisp preview matching approved render */
		float tx = f.x0 + 12.0f * s;
		float ty = dy0 + pad;
		int map_tex = resolve_native_map_preview_tex(sel_srv.map.c_str(), sel_srv.content_family.c_str());
		if (map_tex >= VK_TEX_USER_FIRST)
		{
			/* Slight vertical center crop on 220x207 previews to keep full skyline + Warthog framed cleanly */
			submit_textured_uv_rect(viewport_w, viewport_h, tx, ty, thumb_w, thumb_h, 0.0f, 0.06f, 1.0f, 0.94f, map_tex, 1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			submit_rect(viewport_w, viewport_h, tx, ty, thumb_w, thumb_h, 0.04f, 0.12f, 0.24f, 0.88f);
			draw_centered_text(viewport_w, viewport_h, tx, ty, thumb_w, thumb_h, 1.08f * s, "MAP", 0.60f, 0.78f, 0.94f, 0.90f);
		}
		submit_rect(viewport_w, viewport_h, tx, ty, thumb_w, 1.0f, 0.72f, 0.86f, 0.98f, 0.88f);
		submit_rect(viewport_w, viewport_h, tx, ty + thumb_h - 1.0f, thumb_w, 1.0f, 0.72f, 0.86f, 0.98f, 0.88f);
		submit_rect(viewport_w, viewport_h, tx, ty, 1.0f, thumb_h, 0.72f, 0.86f, 0.98f, 0.88f);
		submit_rect(viewport_w, viewport_h, tx + thumb_w - 1.0f, ty, 1.0f, thumb_h, 0.72f, 0.86f, 0.98f, 0.88f);

		float cx0 = tx + thumb_w + 22.0f * s;
		submit_text(viewport_w, viewport_h, cx0, dy0 + 18.0f * s, 2.02f * s, sel_srv.name.c_str(), 1.0f, 1.0f, 1.0f, 1.0f);
		draw_content_badge(viewport_w, viewport_h, cx0, dy0 + 48.0f * s, 18.0f * s, s, is_mcc);
		char sub_ln[128];
		char var_up[48];
		uppercase_copy(sel_srv.variant.empty() ? sel_srv.gametype.c_str() : sel_srv.variant.c_str(), var_up, sizeof(var_up));
		_snprintf_s(sub_ln, sizeof(sub_ln), _TRUNCATE, "%s    %s", sel_srv.map.c_str(), var_up);
		submit_text(viewport_w, viewport_h, cx0 + (is_mcc ? 46.0f : 52.0f) * s, dy0 + 49.0f * s, 1.44f * s, sub_ln, 0.76f, 0.88f, 0.98f, 0.98f);

		/* Right-aligned status + server type */
		float rx_end = f.x1 - 28.0f * s;
		bool full = (sel_srv.max_players > 0 && sel_srv.players >= sel_srv.max_players);
		char const *status_txt = full ? "Game full"
			: sel_srv.password ? "Password required"
			: sel_srv.in_progress ? "Game in progress"
			: "Waiting for players";
		if (!g_ui.status_notice.empty() && GetTickCount64() < g_ui.status_notice_until_ms)
			status_txt = g_ui.status_notice.c_str();
		float stw = measure_text_width(1.94f * s, status_txt);
		submit_text(viewport_w, viewport_h, rx_end - stw, dy0 + 19.0f * s, 1.94f * s, status_txt, 0.96f, 0.98f, 1.0f, 1.0f);
		char const *type_txt = sel_srv.dedicated ? "Dedicated server" : "P2P host";
		float ttw = measure_text_width(1.42f * s, type_txt);
		submit_text(viewport_w, viewport_h, rx_end - ttw, dy0 + 49.0f * s, 1.42f * s, type_txt, 0.72f, 0.85f, 0.96f, 0.94f);
	}
	else if (g_ui.view_mode == 0)
	{
		draw_centered_text(viewport_w, viewport_h, f.x0 + 20.0f * s, dy0, fw - 40.0f * s, dh, 1.48f * s,
			g_ui.stats.master_sig_verified ? "Master server verified — select a server to inspect" : "Master server standby",
			0.78f, 0.90f, 0.98f, 0.94f);
	}
	else
	{
		draw_centered_text(viewport_w, viewport_h, f.x0 + 20.0f * s, dy0, fw - 40.0f * s, dh, 1.44f * s,
			g_ui.view_mode == 1 ? "Blam Live matchmaking lobbies" : "Live Halo 2 profile and sync telemetry",
			0.78f, 0.90f, 0.98f, 0.94f);
	}

	/* ---- 3. Bottom Action Bar: ONLY 4 clean Halo 2 PNG buttons (REFRESH | FILTERS  JOIN GAME  BACK) ---- */
	float const fy0 = f.footer_y0;
	float const bh = f.footer_y1 - f.footer_y0;
	float const bw = 154.0f * s;
	float const bgap = 15.0f * s;

	auto is_hov = [&](float bx) {
		return g_ui.mouse_x >= bx && g_ui.mouse_x <= bx + bw && g_ui.mouse_y >= fy0 && g_ui.mouse_y <= fy0 + bh;
	};
	draw_h2_button(viewport_w, viewport_h, f.x0, fy0, bw, bh, s, "REFRESH", false, is_hov(f.x0), 7, 1);

	float bx_back = f.x1 - bw;
	float bx_join = bx_back - bgap - bw;
	float bx_flt  = bx_join - bgap - bw;
	if (g_ui.view_mode == 0)
	{
		draw_h2_button(viewport_w, viewport_h, bx_flt,  fy0, bw, bh, s, "FILTERS",   g_ui.filters_modal_open, is_hov(bx_flt),  7, 8);
		draw_h2_button(viewport_w, viewport_h, bx_join, fy0, bw, bh, s, "JOIN GAME", !filtered.empty(),       is_hov(bx_join), 7, 0);
		draw_h2_button(viewport_w, viewport_h, bx_back, fy0, bw, bh, s, "BACK",      false,                   is_hov(bx_back), 7, 7);
	}
	else
	{
		draw_h2_button(viewport_w, viewport_h, bx_join, fy0, bw, bh, s, "BROWSER",   true,  is_hov(bx_join), 7, 5 + (g_ui.view_mode == 2 ? 1 : 0));
		draw_h2_button(viewport_w, viewport_h, bx_back, fy0, bw, bh, s, "BACK",      false, is_hov(bx_back), 7, 7);
	}

	/* ---- 4. Matching Halo 2 FILTERS & TOOLS Modal (real h2_sb_filters_modal.png!) ---- */
	if (g_ui.filters_modal_open)
	{
		g_ui.hit_rects.clear(); /* trap clicks strictly inside open modal */
		submit_rect(viewport_w, viewport_h, 0.0f, 0.0f, viewport_w, viewport_h, 0.0f, 0.02f, 0.05f, 0.64f);
		float mw = 640.0f * s;
		float mh = 460.0f * s;
		float mx = (viewport_w - mw) * 0.5f;
		float my = (viewport_h - mh) * 0.5f;
		if (g_chrome.sb_filters_modal >= VK_TEX_USER_FIRST)
		{
			submit_textured_uv_rect(viewport_w, viewport_h, mx, my, mw, mh, 0.0f, 0.0f, 1.0f, 1.0f,
				g_chrome.sb_filters_modal, 1.0f, 1.0f, 1.0f, 0.99f);
		}
		else
		{
			draw_h2_classic_panel(viewport_w, viewport_h, mx, my, mw, mh, s, 0.95f, true);
		}
		submit_text(viewport_w, viewport_h, mx + 26.0f * s, my + 12.0f * s, 2.25f * s, "FILTERS & TOOLS", 0.96f, 0.99f, 1.0f, 1.0f);

		float cx = mx + 30.0f * s;
		float cw = mw - 60.0f * s;
		float ry = my + 68.0f * s;

		/* Search box */
		submit_text(viewport_w, viewport_h, cx, ry, 1.24f * s, "SEARCH", 0.72f, 0.86f, 0.98f, 1.0f); ry += 20.0f * s;
		submit_rect(viewport_w, viewport_h, cx, ry, cw, 34.0f * s, 0.02f, 0.06f, 0.13f, g_ui.search_focused ? 0.96f : 0.82f);
		submit_rect(viewport_w, viewport_h, cx, ry + 33.0f * s, cw, 1.2f, g_ui.search_focused ? 0.72f : 0.45f, g_ui.search_focused ? 0.92f : 0.68f, 1.0f, 0.92f);
		char sdisp[64];
		if (g_ui.search_query.empty() && !g_ui.search_focused)
			_snprintf_s(sdisp, sizeof(sdisp), _TRUNCATE, "Type server name, map, or mode...");
		else
			_snprintf_s(sdisp, sizeof(sdisp), _TRUNCATE, "%s%s", g_ui.search_query.c_str(), g_ui.search_focused ? "_" : "");
		submit_text(viewport_w, viewport_h, cx + 12.0f * s, ry + 10.0f * s, 1.32f * s, sdisp,
			(g_ui.search_query.empty() && !g_ui.search_focused) ? 0.54f : 1.0f,
			(g_ui.search_query.empty() && !g_ui.search_focused) ? 0.70f : 1.0f,
			(g_ui.search_query.empty() && !g_ui.search_focused) ? 0.84f : 1.0f, 1.0f);
		g_ui.hit_rects.push_back({ cx, ry, cx + cw, ry + 34.0f * s, 8, 0 });
		ry += 48.0f * s;

		/* Map Source selector: ALL MAPS / XBOX ONLY / MCC ONLY */
		submit_text(viewport_w, viewport_h, cx, ry, 1.24f * s, "MAP SOURCE", 0.72f, 0.86f, 0.98f, 1.0f); ry += 20.0f * s;
		static char const *k_srcs[3] = { "ALL MAPS", "XBOX ONLY", "MCC ONLY" };
		float sw = (cw - 16.0f * s) / 3.0f;
		for (int i = 0; i < 3; i++)
		{
			float sx = cx + (float)i * (sw + 8.0f * s);
			draw_h2_button(viewport_w, viewport_h, sx, ry, sw, 34.0f * s, s, k_srcs[i], g_ui.source_filter == i, false, 2, i, 1.22f * s);
		}
		ry += 48.0f * s;

		/* Toggle grid (2x2) */
		submit_text(viewport_w, viewport_h, cx, ry, 1.24f * s, "FILTER OPTIONS", 0.72f, 0.86f, 0.98f, 1.0f); ry += 20.0f * s;
		float tw = (cw - 10.0f * s) * 0.5f;
		draw_h2_button(viewport_w, viewport_h, cx,               ry, tw, 32.0f * s, s, g_ui.hide_full      ? "HIDE FULL: ON"      : "HIDE FULL: OFF",      g_ui.hide_full,      false, 3, 0, 1.18f * s);
		draw_h2_button(viewport_w, viewport_h, cx + tw + 10.0f*s,ry, tw, 32.0f * s, s, g_ui.hide_empty     ? "HIDE EMPTY: ON"     : "HIDE EMPTY: OFF",     g_ui.hide_empty,     false, 3, 1, 1.18f * s);
		ry += 38.0f * s;
		draw_h2_button(viewport_w, viewport_h, cx,               ry, tw, 32.0f * s, s, g_ui.hide_locked    ? "HIDE LOCKED: ON"    : "HIDE LOCKED: OFF",    g_ui.hide_locked,    false, 3, 2, 1.18f * s);
		draw_h2_button(viewport_w, viewport_h, cx + tw + 10.0f*s,ry, tw, 32.0f * s, s, g_ui.installed_only ? "INSTALLED ONLY: ON" : "INSTALLED ONLY: OFF", g_ui.installed_only, false, 3, 3, 1.18f * s);
		ry += 46.0f * s;

		/* Direct IP Connect */
		submit_text(viewport_w, viewport_h, cx, ry, 1.24f * s, "DIRECT IP", 0.72f, 0.86f, 0.98f, 1.0f); ry += 20.0f * s;
		float ip_w = cw - 140.0f * s;
		submit_rect(viewport_w, viewport_h, cx, ry, ip_w, 34.0f * s, 0.02f, 0.06f, 0.13f, g_ui.direct_ip_open ? 0.96f : 0.82f);
		submit_rect(viewport_w, viewport_h, cx, ry + 33.0f * s, ip_w, 1.2f, g_ui.direct_ip_open ? 0.72f : 0.45f, g_ui.direct_ip_open ? 0.92f : 0.68f, 1.0f, 0.92f);
		char ipd[96];
		if (g_ui.direct_ip_text.empty() && !g_ui.direct_ip_open)
			_snprintf_s(ipd, sizeof(ipd), _TRUNCATE, "ip:port");
		else
			_snprintf_s(ipd, sizeof(ipd), _TRUNCATE, "%s%s", g_ui.direct_ip_text.c_str(), g_ui.direct_ip_open ? "_" : "");
		submit_text(viewport_w, viewport_h, cx + 12.0f * s, ry + 10.0f * s, 1.32f * s, ipd,
			(g_ui.direct_ip_text.empty() && !g_ui.direct_ip_open) ? 0.54f : 1.0f,
			(g_ui.direct_ip_text.empty() && !g_ui.direct_ip_open) ? 0.70f : 1.0f,
			(g_ui.direct_ip_text.empty() && !g_ui.direct_ip_open) ? 0.84f : 1.0f, 1.0f);
		g_ui.hit_rects.push_back({ cx, ry, cx + ip_w, ry + 34.0f * s, 12, 0 });
		draw_h2_button(viewport_w, viewport_h, cx + ip_w + 10.0f * s, ry, 130.0f * s, 34.0f * s, s, "CONNECT", false, false, 7, 9, 1.22f * s);
		ry += 48.0f * s;

		/* Bottom tools row: HOST LOBBY | MATCHMAKING | SERVICE RECORD | DONE */
		float b4w = (cw - 24.0f * s) / 4.0f;
		draw_h2_button(viewport_w, viewport_h, cx,                        ry, b4w, 34.0f * s, s, oh2_listen_host_is_active() ? "STOP HOST" : "HOST LOBBY", oh2_listen_host_is_active(), false, 7, 3, 1.12f * s);
		draw_h2_button(viewport_w, viewport_h, cx + (b4w + 8.0f * s),     ry, b4w, 34.0f * s, s, "MATCHMAKING",    false, false, 7, 5, 1.10f * s);
		draw_h2_button(viewport_w, viewport_h, cx + (b4w + 8.0f * s) * 2, ry, b4w, 34.0f * s, s, "SERVICE RECORD", false, false, 7, 6, 1.04f * s);
		draw_h2_button(viewport_w, viewport_h, cx + (b4w + 8.0f * s) * 3, ry, b4w, 34.0f * s, s, "CLOSE",          true,  false, 7, 8, 1.18f * s);
	}

	/* Quit confirmation modal */
	if (g_ui.quit_prompt_open)
	{
		submit_rect(viewport_w, viewport_h, 0.0f, 0.0f, viewport_w, viewport_h, 0.0f, 0.0f, 0.0f, 0.62f);
		float dw = 420.0f * s;
		float dh = 180.0f * s;
		float dx = (viewport_w - dw) * 0.5f;
		float dy = (viewport_h - dh) * 0.5f;
		if (g_chrome.sb_filters_modal >= VK_TEX_USER_FIRST)
			submit_textured_uv_rect(viewport_w, viewport_h, dx, dy, dw, dh, 0, 0, 1, 1, g_chrome.sb_filters_modal, 1, 1, 1, 0.99f);
		else
			draw_h2_classic_panel(viewport_w, viewport_h, dx, dy, dw, dh, s, 0.95f, true);
		submit_text(viewport_w, viewport_h, dx + 20.0f * s, dy + 10.0f * s, 1.55f * s, "QUIT HALO 2", 1.0f, 1.0f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, dx + 20.0f * s, dy + 54.0f * s, 1.05f * s, "ARE YOU SURE YOU WANT TO QUIT?", 0.86f, 0.94f, 1.0f, 1.0f);
		float by = dy + 92.0f * s;
		for (int opt = 0; opt < 2; opt++)
		{
			bool sel = (g_ui.quit_choice == opt);
			if (sel) draw_h2_classic_row_sel(viewport_w, viewport_h, dx + 22.0f * s, by, dw - 44.0f * s, 26.0f * s, s);
			submit_text(viewport_w, viewport_h, dx + 40.0f * s, by + 8.0f * s, 1.05f * s, opt == 0 ? "QUIT" : "CANCEL",
				sel ? 1.0f : 0.78f, sel ? 1.0f : 0.86f, sel ? 1.0f : 0.96f, 1.0f);
			by += 30.0f * s;
		}
		submit_text(viewport_w, viewport_h, dx + 22.0f * s, dy + dh - 18.0f * s, 0.85f * s, "ENTER CONFIRM   ESC CANCEL", 0.68f, 0.86f, 1.0f, 0.92f);
	}
}

/* ---------- Halo 2 Live World Population Map Overlay ---------- */

namespace {

struct s_pop_state
{
	CRITICAL_SECTION lock;
	bool lock_init = false;
	volatile long fetching = 0;
	bool online_ok = false;
	int total_online = 0;
	std::vector<oh2_pop_dot> dots;
	ULONGLONG last_fetch_ms = 0;
	bool mp_menu_active_frame = false;
	bool has_bungie_quad = false;
	vk_ui_quad_cmd bungie_quad = {};
	char session_id[48] = "";
};

static s_pop_state g_pop;

static void pop_ensure_init(void)
{
	if (g_pop.lock_init) return;
	InitializeCriticalSection(&g_pop.lock);
	g_pop.lock_init = true;
	_snprintf_s(g_pop.session_id, sizeof(g_pop.session_id), _TRUNCATE,
		"h2_%lu_%lu", (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
}

static DWORD WINAPI pop_fetch_thread(LPVOID)
{
	port_config const *pcfg = port_get_config();
	bool share_region = (!pcfg || pcfg->live_population_share);
	if (share_region)
	{
		std::string body = std::string("{\"game_id\":\"halo2\",\"session_id\":\"") + g_pop.session_id + "\"}";
		oh2_http_response post_resp = {};
		oh2_http_request("POST", "https://halostats.cc/api/population",
			"Content-Type: application/json\r\n", body.data(), body.size(), &post_resp, 4500);
	}

	oh2_http_response get_resp = {};
	bool ok = oh2_http_request("GET", "https://halostats.cc/api/population?game=halo2",
		nullptr, nullptr, 0, &get_resp, 4500) && get_resp.status_code >= 200 && get_resp.status_code < 300;
	int total = 0;
	std::vector<oh2_pop_dot> parsed;
	if (ok)
	{
		ok = oh2_parse_population_json(get_resp.body, &total, &parsed);
	}
	pop_ensure_init();
	EnterCriticalSection(&g_pop.lock);
	g_pop.online_ok = ok;
	if (ok)
	{
		g_pop.total_online = total;
		g_pop.dots = std::move(parsed);
	}
	LeaveCriticalSection(&g_pop.lock);
	InterlockedExchange(&g_pop.fetching, 0L);
	return 0;
}

static void pop_maybe_refresh(ULONGLONG now_ms)
{
	if (g_pop.last_fetch_ms != 0 && (now_ms - g_pop.last_fetch_ms) < 45000ULL) return;
	if (InterlockedCompareExchange(&g_pop.fetching, 1L, 0L) != 0L) return;
	g_pop.last_fetch_ms = now_ms;
	HANDLE th = CreateThread(NULL, 0, pop_fetch_thread, NULL, 0, NULL);
	if (th) CloseHandle(th);
	else InterlockedExchange(&g_pop.fetching, 0L);
}

} // namespace

bool oh2_parse_population_json(std::string const &json, int *out_total, std::vector<oh2_pop_dot> *out_dots)
{
	if (out_total) *out_total = 0;
	if (out_dots) out_dots->clear();
	jval root;
	json_parser p(json);
	if (!p.parse(root) || root.kind != jval::J_OBJ) return false;
	if (jval const *okv = root.get("ok"))
	{
		if (okv->kind == jval::J_BOOL && !okv->b) return false;
	}
	if (out_total)
	{
		if (jval const *tv = root.get("total_online"))
			*out_total = tv->as_int(0);
	}
	if (out_dots)
	{
		jval const *dv = root.get("dots");
		if (dv && dv->kind == jval::J_ARR)
		{
			for (jval const &item : dv->arr)
			{
				if (item.kind == jval::J_ARR && item.arr.size() >= 3)
				{
					oh2_pop_dot d;
					d.lat = (float)item.arr[0].num;
					d.lon = (float)item.arr[1].num;
					d.count = item.arr[2].as_int(1);
					if (d.lat >= -90.0f && d.lat <= 90.0f && d.lon >= -180.0f && d.lon <= 180.0f && d.count > 0)
						out_dots->push_back(d);
				}
			}
		}
	}
	return true;
}

void oh2_ui_set_mp_menu_active(bool active)
{
	pop_ensure_init();
	g_pop.mp_menu_active_frame = active;
}

void oh2_mp_set_bungie_logo_quad(void const *vk_quad_cmd_ptr)
{
	if (!vk_quad_cmd_ptr) return;
	pop_ensure_init();
	memcpy(&g_pop.bungie_quad, vk_quad_cmd_ptr, sizeof(vk_ui_quad_cmd));
	g_pop.has_bungie_quad = true;
}

/* Emits a crisp 1-quad rotated stroke along any horizontal, vertical, or diagonal segment. */
static void submit_line_quad(
	float vw, float vh,
	float x0, float y0, float x1, float y1,
	float thickness,
	float r, float g, float b, float a,
	bool ignore_pillarbox = true)
{
	float dx = x1 - x0;
	float dy = y1 - y0;
	float len = sqrtf(dx * dx + dy * dy);
	if (len < 0.01f || thickness <= 0.01f) return;
	float nx = (-dy / len) * (thickness * 0.5f);
	float ny = (dx / len) * (thickness * 0.5f);
	vk_ui_quad_cmd q = {};
	q.verts[0] = { x0 + nx, y0 + ny, 0, 0, 0, 0, r, g, b, a };
	q.verts[1] = { x1 + nx, y1 + ny, 1, 0, 0, 0, r, g, b, a };
	q.verts[2] = { x1 - nx, y1 - ny, 1, 1, 0, 0, r, g, b, a };
	q.verts[3] = { x0 - nx, y0 - ny, 0, 1, 0, 0, r, g, b, a };
	q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
	q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
	q.viewport_w = vw;
	q.viewport_h = vh;
	q.blend_mode = VK_BLEND_ALPHA;
	q.point_sampled = false;
	q.ignore_pillarbox = ignore_pillarbox;
	vk_renderer_submit_2d_quad(&q);
}

/* Submits a chamfered rectangle (straight top-right cut c_tr_x x c_tr_y, bottom-left cut c_bl_x x c_bl_y)
 * as 3 clean quads with exact linear UVs. */
static void submit_chamfered_quad(
	float vw, float vh,
	float x, float y, float w, float h,
	float c_tr_x, float c_tr_y, float c_bl_x, float c_bl_y,
	int tex_handle, float r, float g, float b, float a,
	float u0_crop = 0.0f, float u1_crop = 1.0f, float v0_crop = 0.0f, float v1_crop = 1.0f,
	bool ignore_pillarbox = true)
{
	if (w <= 1.0f || h <= 1.0f) return;
	auto emit_strip = [&](float x0_t, float x1_t, float y_t, float x0_b, float x1_b, float y_b)
	{
		if (y_b <= y_t + 0.01f) return;
		auto mu = [&](float px_v) { return u0_crop + ((px_v - x) / w) * (u1_crop - u0_crop); };
		auto mv = [&](float py_v) { return v0_crop + ((py_v - y) / h) * (v1_crop - v0_crop); };
		vk_ui_quad_cmd q = {};
		q.verts[0] = { x0_t, y_t, mu(x0_t), mv(y_t), 0, 0, r, g, b, a };
		q.verts[1] = { x1_t, y_t, mu(x1_t), mv(y_t), 0, 0, r, g, b, a };
		q.verts[2] = { x1_b, y_b, mu(x1_b), mv(y_b), 0, 0, r, g, b, a };
		q.verts[3] = { x0_b, y_b, mu(x0_b), mv(y_b), 0, 0, r, g, b, a };
		q.tex0_handle = tex_handle;
		q.flags = (tex_handle >= VK_TEX_USER_FIRST) ? 1u : 0u;
		q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
		q.tint1[0] = q.tint1[1] = q.tint1[2] = q.tint1[3] = 1.0f;
		q.viewport_w = vw;
		q.viewport_h = vh;
		q.blend_mode = VK_BLEND_ALPHA;
		q.point_sampled = (tex_handle < VK_TEX_USER_FIRST);
		q.ignore_pillarbox = ignore_pillarbox;
		vk_renderer_submit_2d_quad(&q);
	};

	float tr_x = std::max(0.0f, std::min(c_tr_x, w * 0.45f));
	float tr_y = std::max(0.0f, std::min(c_tr_y, h * 0.45f));
	float bl_x = std::max(0.0f, std::min(c_bl_x, w * 0.45f));
	float bl_y = std::max(0.0f, std::min(c_bl_y, h * 0.45f));
	float y_top = y;
	float y_tr = y + tr_y;
	float y_bl = y + h - bl_y;
	float y_bot = y + h;
	if (y_bl < y_tr) y_bl = y_tr;
	/* Top strip: straight top-right chamfer */
	emit_strip(x, x + w - tr_x, y_top, x, x + w, y_tr);
	/* Middle strip: full width */
	emit_strip(x, x + w, y_tr, x, x + w, y_bl);
	/* Bottom strip: straight bottom-left chamfer */
	emit_strip(x, x + w, y_bl, x + bl_x, x + w, y_bot);
}

void oh2_mp_and_map_render_overlays(float viewport_w, float viewport_h)
{
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->xbox_authentic) return;
	if (g_ui.visible || !vk_renderer_is_initialized()) return;
	if (!g_pop.lock_init) return;

	bool draw_mp_map = g_pop.mp_menu_active_frame;
	bool draw_bungie = g_pop.has_bungie_quad;
	vk_ui_quad_cmd bungie_q = g_pop.bungie_quad;
	g_pop.mp_menu_active_frame = false; /* strict per-frame flag: zero linger on back-out */
	g_pop.has_bungie_quad = false;
	if (!draw_mp_map) return;

	ULONGLONG now = GetTickCount64();
	float ov_vw = viewport_w;
	float ov_vh = viewport_h;
	bool ov_ignore_pb = true;

	float qx0 = 0.0f, qy0 = 0.0f, qx1 = 0.0f, qy1 = 0.0f;
	float qw = 0.0f, qh = 0.0f;
	bool anchored_to_bungie = false;
	if (draw_bungie)
	{
		qx0 = qx1 = bungie_q.verts[0].x;
		qy0 = qy1 = bungie_q.verts[0].y;
		for (int i = 1; i < 4; i++)
		{
			if (bungie_q.verts[i].x < qx0) qx0 = bungie_q.verts[i].x;
			if (bungie_q.verts[i].x > qx1) qx1 = bungie_q.verts[i].x;
			if (bungie_q.verts[i].y < qy0) qy0 = bungie_q.verts[i].y;
			if (bungie_q.verts[i].y > qy1) qy1 = bungie_q.verts[i].y;
		}
		qw = qx1 - qx0;
		qh = qy1 - qy0;
		if (qw > 32.0f && qh > 16.0f)
		{
			anchored_to_bungie = true;
			ov_vw = (bungie_q.viewport_w > 1.0f) ? bungie_q.viewport_w : viewport_w;
			ov_vh = (bungie_q.viewport_h > 1.0f) ? bungie_q.viewport_h : viewport_h;
			ov_ignore_pb = bungie_q.ignore_pillarbox;
		}
	}

	float s = ov_vh / 640.0f;
	if (s < 0.70f) s = 0.70f;
	if (s > 2.25f) s = 2.25f;

	ensure_font_tex();
	ensure_chrome_textures();
	pop_maybe_refresh(now);

	/* Anchor directly inside Halo 2's native xbox_live_menu frame 7 (512x256) brackets with equal
	 * ~6px gaps on all 4 sides, bracket-parallel chamfers, and bungie.net 'g' descender overlapping
	 * the top edge of the panel. */
	float px, py, pw, ph, c_tr_x, c_tr_y, c_bl_x, c_bl_y;
	if (anchored_to_bungie)
	{
		px = qx0 + qw * (12.0f / 512.0f);
		py = qy0 + qh * (51.0f / 256.0f);
		pw = qw * (273.0f / 512.0f);
		ph = qh * (124.0f / 256.0f);
		c_tr_x = qw * (10.0f / 512.0f);
		c_tr_y = qh * (10.0f / 256.0f);
		c_bl_x = qw * (13.0f / 512.0f);
		c_bl_y = qh * (15.0f / 256.0f);
	}
	else
	{
		px = ov_vw * 0.485f;
		py = ov_vh * 0.600f;
		pw = ov_vw * 0.365f;
		ph = ov_vh * 0.250f;
		c_tr_x = c_tr_y = 10.0f * s;
		c_bl_x = 13.0f * s;
		c_bl_y = 15.0f * s;
	}

	/* Translucent Halo 2 cobalt-navy chamfered glass panel */
	submit_chamfered_quad(ov_vw, ov_vh, px, py, pw, ph, c_tr_x, c_tr_y, c_bl_x, c_bl_y,
		0, 0.045f, 0.095f, 0.195f, 0.82f, 0.0f, 1.0f, 0.0f, 1.0f, ov_ignore_pb);

	/* Scale the map uniformly up from the panel center so Antarctica's bottom cutoff (v = 0.975)
	 * aligns flush with the bottom border (py + ph) while keeping all continents inside the frame. */
	float const k_v_bot = 0.975f; /* 1.0f - k_pad_v */
	float const old_w_frac = 1.0f - 2.0f * 0.022f; /* 0.956f */
	float const old_h_frac = 1.0f - 2.0f * 0.028f; /* 0.944f */
	float const map_h = (0.5f / (k_v_bot - 0.5f)) * ph; /* ~1.05263f * ph */
	float const scale_k = (map_h / ph) / old_h_frac;    /* ~1.11508f uniform scale from center */
	float const map_w = pw * old_w_frac * scale_k;      /* ~1.06601f * pw */
	float const map_x = px + (pw - map_w) * 0.5f;
	float const map_y = py + (ph - map_h) * 0.5f;

	float const u0_crop = (px - map_x) / map_w;
	float const u1_crop = (px + pw - map_x) / map_w;
	float const v0_crop = (py - map_y) / map_h;
	float const v1_crop = (py + ph - map_y) / map_h;

	if (g_chrome.world_map >= VK_TEX_USER_FIRST)
	{
		submit_chamfered_quad(ov_vw, ov_vh, px, py, pw, ph,
			c_tr_x, c_tr_y, c_bl_x, c_bl_y,
			g_chrome.world_map, 0.94f, 0.98f, 1.0f, 0.96f,
			u0_crop, u1_crop, v0_crop, v1_crop, ov_ignore_pb);
	}

	/* Continuous 6-edge straight border drawn over the map so Antarctica sits cleanly flush inside it */
	float bth = std::max(1.0f, 1.15f * s);
	float const br = 0.46f, bg = 0.64f, bb = 0.82f, ba = 0.58f;
	submit_line_quad(ov_vw, ov_vh, px, py, px + pw - c_tr_x, py, bth, br, bg, bb, ba, ov_ignore_pb);
	submit_line_quad(ov_vw, ov_vh, px + pw - c_tr_x, py, px + pw, py + c_tr_y, bth, br, bg, bb, ba, ov_ignore_pb);
	submit_line_quad(ov_vw, ov_vh, px + pw, py + c_tr_y, px + pw, py + ph, bth, br, bg, bb, ba, ov_ignore_pb);
	submit_line_quad(ov_vw, ov_vh, px + c_bl_x, py + ph, px + pw, py + ph, bth, br, bg, bb, ba, ov_ignore_pb);
	submit_line_quad(ov_vw, ov_vh, px, py + ph - c_bl_y, px + c_bl_x, py + ph, bth, br, bg, bb, ba, ov_ignore_pb);
	submit_line_quad(ov_vw, ov_vh, px, py, px, py + ph - c_bl_y, bth, br, bg, bb, ba, ov_ignore_pb);

	/* Map plot area matches the exact Kavrayskiy VII world map rectangle [map_x, map_y, map_w, map_h]
	 * centered at lon_0 = +11.5 E (Bering Strait seam) with zero cut-off side landmasses. */
	bool ok = false;
	int total = 0;
	std::vector<oh2_pop_dot> dots;
	EnterCriticalSection(&g_pop.lock);
	ok = g_pop.online_ok;
	total = g_pop.total_online;
	dots = g_pop.dots;
	LeaveCriticalSection(&g_pop.lock);

	float pulse = 0.72f + 0.28f * sinf((float)(now % 2000ULL) * 0.00314159f);
	for (oh2_pop_dot const &d : dots)
	{
		float u = 0.0f, v = 0.0f;
		oh2_world_map_project(d.lon, d.lat, &u, &v);
		float dx = map_x + u * map_w;
		float dy = map_y + v * map_h;
		float sz = (5.5f + std::min(4.5f, sqrtf((float)d.count) * 1.2f)) * s;
		float halo = sz * 1.9f;
		if (g_chrome.dot_glow >= VK_TEX_USER_FIRST)
		{
			submit_textured_rect(ov_vw, ov_vh, dx - halo * 0.5f, dy - halo * 0.5f, halo, halo, g_chrome.dot_glow, 0.45f, 0.78f, 1.0f, 0.42f * pulse, ov_ignore_pb);
			submit_textured_rect(ov_vw, ov_vh, dx - sz * 0.5f, dy - sz * 0.5f, sz, sz, g_chrome.dot_glow, 0.90f, 0.97f, 1.0f, 0.98f, ov_ignore_pb);
		}
	}

	/* Only the floating right-aligned online count (no "LIVE POPULATION" label) */
	char status_line[48];
	if (ok)
		_snprintf_s(status_line, sizeof(status_line), _TRUNCATE, "%d ONLINE", total);
	else
		_snprintf_s(status_line, sizeof(status_line), _TRUNCATE, "OFFLINE");
	float txt_scale = 0.88f * s;
	float st_w = measure_text_width(txt_scale, status_line);
	submit_text(ov_vw, ov_vh, px + pw - st_w - 7.0f * s, py + ph - 11.5f * s, txt_scale, status_line,
		ok ? 0.68f : 0.92f, ok ? 0.88f : 0.74f, ok ? 1.0f : 0.42f, 0.94f, ov_ignore_pb);

	/* Re-submit ONLY the bungie.net logo sub-rect of native xbox_live_menu frame 7
	 * (x=18..176, y=22..56 in 512x256) ON TOP of the panel and map so the 'g' descender
	 * sits cleanly OVER the top edge of the map panel with zero MOTD grid bleed. */
	if (anchored_to_bungie)
	{
		float const uf0 = 18.0f / 512.0f, uf1 = 176.0f / 512.0f;
		float const vf0 = 22.0f / 256.0f, vf1 = 56.0f / 256.0f;

		float u0_min = bungie_q.verts[0].u0, u0_max = bungie_q.verts[0].u0;
		float v0_min = bungie_q.verts[0].v0, v0_max = bungie_q.verts[0].v0;
		float u1_min = bungie_q.verts[0].u1, u1_max = bungie_q.verts[0].u1;
		float v1_min = bungie_q.verts[0].v1, v1_max = bungie_q.verts[0].v1;
		for (int i = 1; i < 4; i++)
		{
			if (bungie_q.verts[i].u0 < u0_min) u0_min = bungie_q.verts[i].u0;
			if (bungie_q.verts[i].u0 > u0_max) u0_max = bungie_q.verts[i].u0;
			if (bungie_q.verts[i].v0 < v0_min) v0_min = bungie_q.verts[i].v0;
			if (bungie_q.verts[i].v0 > v0_max) v0_max = bungie_q.verts[i].v0;
			if (bungie_q.verts[i].u1 < u1_min) u1_min = bungie_q.verts[i].u1;
			if (bungie_q.verts[i].u1 > u1_max) u1_max = bungie_q.verts[i].u1;
			if (bungie_q.verts[i].v1 < v1_min) v1_min = bungie_q.verts[i].v1;
			if (bungie_q.verts[i].v1 > v1_max) v1_max = bungie_q.verts[i].v1;
		}
		vk_ui_quad_cmd lq = bungie_q;
		float const sx0 = qx0 + qw * uf0, sx1 = qx0 + qw * uf1;
		float const sy0 = qy0 + qh * vf0, sy1 = qy0 + qh * vf1;
		float const su0_0 = u0_min + (u0_max - u0_min) * uf0, su0_1 = u0_min + (u0_max - u0_min) * uf1;
		float const sv0_0 = v0_min + (v0_max - v0_min) * vf0, sv0_1 = v0_min + (v0_max - v0_min) * vf1;
		float const su1_0 = u1_min + (u1_max - u1_min) * uf0, su1_1 = u1_min + (u1_max - u1_min) * uf1;
		float const sv1_0 = v1_min + (v1_max - v1_min) * vf0, sv1_1 = v1_min + (v1_max - v1_min) * vf1;
		/* Determine whether source v increases with y */
		bool v0_inv = false;
		bool u0_inv = false;
		for (int i = 0; i < 4; i++)
		{
			if (bungie_q.verts[i].y < qy0 + qh * 0.5f && bungie_q.verts[i].v0 > v0_min + (v0_max - v0_min) * 0.5f) v0_inv = true;
			if (bungie_q.verts[i].x < qx0 + qw * 0.5f && bungie_q.verts[i].u0 > u0_min + (u0_max - u0_min) * 0.5f) u0_inv = true;
		}
		float lu0 = u0_inv ? su0_1 : su0_0, ru0 = u0_inv ? su0_0 : su0_1;
		float tv0 = v0_inv ? sv0_1 : sv0_0, bv0 = v0_inv ? sv0_0 : sv0_1;
		float lu1 = u0_inv ? su1_1 : su1_0, ru1 = u0_inv ? su1_0 : su1_1;
		float tv1 = v0_inv ? sv1_1 : sv1_0, bv1 = v0_inv ? sv1_0 : sv1_1;
		vk_ui_vertex const &vsrc = bungie_q.verts[0];
		lq.verts[0] = { sx0, sy0, lu0, tv0, lu1, tv1, vsrc.r, vsrc.g, vsrc.b, vsrc.a };
		lq.verts[1] = { sx1, sy0, ru0, tv0, ru1, tv1, vsrc.r, vsrc.g, vsrc.b, vsrc.a };
		lq.verts[2] = { sx1, sy1, ru0, bv0, ru1, bv1, vsrc.r, vsrc.g, vsrc.b, vsrc.a };
		lq.verts[3] = { sx0, sy1, lu0, bv0, lu1, bv1, vsrc.r, vsrc.g, vsrc.b, vsrc.a };
		vk_renderer_submit_2d_quad(&lq);
	}
}
