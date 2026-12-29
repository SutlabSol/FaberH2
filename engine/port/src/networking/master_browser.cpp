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
	uint32_t sequence = 0;
	uint32_t serial = 0;
	DWORD last_publish_ms = 0;
	int connected_clients = 0;
	int max_players = 16;
	int publishes = 0;
	int probes_answered = 0;
	int pings_answered = 0;
	int joins_accepted = 0;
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
	oh2_mp_server_reset();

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
	if (!g_ded.native_tu15_started)
	{
		if (oh2_native_session_host_start(map_name, variant, srv_name))
		{
			g_ded.native_tu15_started = true;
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
		/* 2. Client Ping: "OH2-PING"(8) | nonce(8) */
		else if (n >= 16 && memcmp(buf, "OH2-PING", 8) == 0)
		{
			uint8_t tu_sid[8] = {};
			uint8_t tu_skey[16] = {};
			uint16_t tu_port = (uint16_t)(g_ded.port + 1);
			bool has_tu15 = false;
#if !defined(OPENH2_UNIT_TEST)
			has_tu15 = oh2_native_session_get_info(tu_sid, tu_skey, &tu_port);
#endif
			std::string json = "{";
			json += "\"name\":" + json_escape(srv_name);
			json += ",\"map\":" + json_escape(map_name);
			json += ",\"variant\":" + json_escape(variant);
			json += ",\"players\":" + std::to_string(g_ded.connected_clients);
			json += ",\"max_players\":" + std::to_string(g_ded.max_players);
			json += ",\"game_id\":" + std::to_string(k_openh2_game_id_openh2);
			json += ",\"dedicated\":true";
			json += ",\"game_port\":" + std::to_string(tu_port);
			json += ",\"native_tu15\":" + std::string(has_tu15 ? "true" : "false");
			if (has_tu15)
			{
				json += ",\"session_id\":" + json_escape(oh2_hex_encode(tu_sid, 8));
				json += ",\"session_key\":" + json_escape(oh2_hex_encode(tu_skey, 16));
			}
			json += "}";
			dedicated_send_signed_reply(g_ded.udp_sock, &from, from_len, "OH2-PONG", buf + 8, json);
			g_ded.pings_answered++;
		}
		/* 3. Client Join: "OH2-JOIN"(8) | nonce(8) | player_name... */
		else if (n >= 16 && memcmp(buf, "OH2-JOIN", 8) == 0)
		{
			static DWORD s_last_join_ms = 0;
			static uint32_t s_last_join_ip = 0;
			DWORD now_ms = GetTickCount();
			if (from.sin_addr.S_un.S_addr == s_last_join_ip && (now_ms - s_last_join_ms) < 250u)
			{
				continue;
			}
			s_last_join_ip = from.sin_addr.S_un.S_addr;
			s_last_join_ms = now_ms;
			std::string pname = (n > 16) ? sanitize_ascii((char const *)(buf + 16), (size_t)std::min(n - 16, 32)) : "Spartan";
			if (pname.size() > (size_t)(n - 16)) pname.resize((size_t)(n - 16));
			int cur_players = oh2_mp_server_peer_count();
			if (cur_players < 0) cur_players = 0;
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
			json += ",\"game_port\":" + std::to_string(tu_port);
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
		out->ok = true;
		out->rtt_ms = rtt_ms;
		out->game_port = (uint16_t)(jack_json.get("game_port") ? jack_json.get("game_port")->as_int(port + 1) : port + 1);
		out->map = jack_json.get("map") ? jack_json.get("map")->as_str("") : "";
		out->variant = jack_json.get("variant") ? jack_json.get("variant")->as_str("slayer") : "slayer";
		out->server_name = jack_json.get("name") ? jack_json.get("name")->as_str("") : "";
		out->host_key_id = hkid;
		out->players = jack_json.get("players") ? jack_json.get("players")->as_int(1) : 1;
		out->max_players = jack_json.get("max_players") ? jack_json.get("max_players")->as_int(16) : 16;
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
			uint8_t tu_sid[8] = {};
			uint8_t tu_skey[16] = {};
			uint16_t tu_port = 1000;
			bool has_tu15 = false;
#if !defined(OPENH2_UNIT_TEST)
			has_tu15 = oh2_native_session_get_info(tu_sid, tu_skey, &tu_port);
#endif
			std::string json = is_join ? "{\"ok\":true" : "{";
			if (is_join) json += ",\"name\":" + json_escape(g_listen_host.server_name);
			else json += "\"name\":" + json_escape(g_listen_host.server_name);
			json += ",\"map\":" + json_escape(g_listen_host.map_name);
			json += ",\"variant\":" + json_escape(g_listen_host.variant_name);
			json += ",\"players\":1,\"max_players\":16,\"dedicated\":false";
			json += ",\"game_id\":" + std::to_string(k_openh2_game_id_openh2);
			json += ",\"game_port\":" + std::to_string(tu_port);
			json += ",\"native_tu15\":" + std::string(has_tu15 ? "true" : "false");
			if (has_tu15)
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

struct s_browser_ui_state
{
	bool visible = false;
	bool loaded = false;
	bool ares_loaded = false;
	int view_mode = 0;    /* 0=Server Browser (6-tab), 1=Matchmaking (Ares), 2=Service Record & Stats */
	int browser_tab = 0;  /* 0=ALL, 1=DEDICATED, 2=MULTIPLAYER, 3=CO-OP, 4=FORGE, 5=LAN */
	int selected = 0;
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
	bool quit_prompt_open = false;
	int quit_choice = 0; /* 0 = Quit, 1 = Cancel */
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
};

static s_browser_ui_state g_ui;
static h2_ui_chrome g_chrome;

static int load_chrome_png(char const *exe_dir, char const *filename)
{
	char paths[2][1024];
	snprintf(paths[0], sizeof(paths[0]), "%s\\ui\\%s", exe_dir, filename);
	snprintf(paths[1], sizeof(paths[1]), "%s\\assets\\ui\\%s", exe_dir, filename);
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
	port_log("browser: loaded H2 native UI chrome (frm=%d bg=%d hdr=%d pill=%d/%d row=%d card=%d ftr=%d dlg=%d wmap=%d dot=%d)",
		g_chrome.browser_frame, g_chrome.backdrop, g_chrome.header_bar, g_chrome.tab_pill, g_chrome.tab_pill_active,
		g_chrome.row_select, g_chrome.info_card, g_chrome.footer_bar, g_chrome.dialog_frame, g_chrome.world_map, g_chrome.dot_glow);
}

static void submit_textured_rect(float vw, float vh, float x, float y, float w, float h, int tex_handle, float r, float g, float b, float a)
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
	q.ignore_pillarbox = true;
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

/* 1:1 classic 2004 Xbox Halo 2 wireframe panel: translucent deep navy fill + thin cyan border + subtle corner ticks */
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
	/* Outer cyan wireframe */
	submit_rect(vw, vh, x, y, w, t, 0.36f, 0.76f, 1.0f, 0.78f);
	submit_rect(vw, vh, x, y + h - t, w, t, 0.36f, 0.76f, 1.0f, 0.78f);
	submit_rect(vw, vh, x, y, t, h, 0.36f, 0.76f, 1.0f, 0.68f);
	submit_rect(vw, vh, x + w - t, y, t, h, 0.36f, 0.76f, 1.0f, 0.68f);
	/* Bright 2004 Xbox corner ticks */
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
	float t = std::max(1.0f, 1.1f * s);
	submit_rect(vw, vh, x, y, w, h, 0.14f, 0.40f, 0.68f, 0.72f);
	submit_rect(vw, vh, x, y, 4.0f * s, h, 0.68f, 0.92f, 1.0f, 0.96f);
	submit_rect(vw, vh, x, y, w, t, 0.56f, 0.86f, 1.0f, 0.88f);
	submit_rect(vw, vh, x, y + h - t, w, t, 0.36f, 0.72f, 0.96f, 0.65f);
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

static void submit_text(float vw, float vh, float x, float y, float scale, char const *text, float r, float g, float b, float a)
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
			q.ignore_pillarbox = true;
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

static bool server_matches_tab(oh2_server_entry const &srv, int tab, bool hide_full, bool hide_empty)
{
	if (hide_full && srv.max_players > 0 && srv.players >= srv.max_players) return false;
	if (hide_empty && srv.players <= 0) return false;
	if (tab == 0) return true; /* ALL */
	if (tab == 1) return srv.dedicated; /* DEDICATED */
	std::string mode = to_lower_copy(srv.gametype + " " + srv.variant + " " + srv.name);
	if (tab == 2) return (mode.find("coop") == std::string::npos && mode.find("co-op") == std::string::npos && mode.find("forge") == std::string::npos); /* MULTIPLAYER */
	if (tab == 3) return (mode.find("coop") != std::string::npos || mode.find("co-op") != std::string::npos || mode.find("campaign") != std::string::npos); /* CO-OP */
	if (tab == 4) return (mode.find("forge") != std::string::npos || mode.find("sandbox") != std::string::npos); /* FORGE */
	if (tab == 5) return (srv.address.compare(0, 4, "127.") == 0 || srv.address.compare(0, 8, "192.168.") == 0 || srv.address.compare(0, 3, "10.") == 0); /* LAN */
	return true;
}

static std::vector<oh2_server_entry const *> get_filtered_servers(int *out_total_players, int *out_dedi_count)
{
	std::vector<oh2_server_entry const *> out;
	int tp = 0, dc = 0;
	for (auto const &srv : g_ui.servers)
	{
		if (server_matches_tab(srv, g_ui.browser_tab, g_ui.hide_full, g_ui.hide_empty))
		{
			out.push_back(&srv);
			tp += srv.players;
			if (srv.dedicated) dc++;
		}
	}
	if (out_total_players) *out_total_players = tp;
	if (out_dedi_count) *out_dedi_count = dc;
	return out;
}

static void refresh_ui_servers(void)
{
	port_config const *pcfg = port_get_config();
	g_ui.loaded = true;
	g_ui.selected = 0;
	if (!pcfg || !pcfg->master_url[0])
	{
		g_ui.servers.clear();
		g_ui.stats = oh2_browser_stats{};
		g_ui.stats.error = "NO --MASTER URL CONFIGURED";
		return;
	}
	oh2_browser_fetch_servers(pcfg->master_url, pcfg->master_key, &g_ui.servers, &g_ui.stats);
	port_log("browser: overlay refreshed (overlay_servers=%u, rejected_p2p=%d, rejected_wrong_game=%d, sig_ok=%d)",
		(unsigned)g_ui.servers.size(), g_ui.stats.rejected_p2p, g_ui.stats.rejected_wrong_game, (int)g_ui.stats.master_sig_verified);
}

void oh2_browser_set_visible(bool visible)
{
	port_config const *pcfg = port_get_config();
	if (visible && pcfg && pcfg->xbox_authentic) return;
	g_ui.visible = visible;
	if (!visible) g_ui.quit_prompt_open = false;
	if (visible)
	{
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
		oh2_mp_client_start(addr, pname);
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
		main_game_launch_set_multiplayer_splitscreen_count(1);
		std::string safe_var = is_safe_join_name(jr.variant) ? jr.variant : std::string("slayer");
		main_game_launch_set_multiplayer_variant(safe_var.c_str());
		main_game_launch(jr.map.c_str());
	}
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
	if (vk_code == VK_F10 || vk_code == 'X')
	{
		g_ui.quit_prompt_open = true;
		g_ui.quit_choice = 0;
		return true;
	}
	if (vk_code == VK_ESCAPE || vk_code == VK_BACK)
	{
		g_ui.visible = false;
		return true;
	}
	if (vk_code == 'S') { g_ui.view_mode = (g_ui.view_mode == 2) ? 0 : 2; if (g_ui.view_mode == 2) refresh_ui_ares_stats(); return true; }
	if (vk_code == 'M') { g_ui.view_mode = (g_ui.view_mode == 1) ? 0 : 1; if (g_ui.view_mode == 1 && !g_ui.ares_loaded) refresh_ui_ares(); return true; }
	if (vk_code == 'H')
	{
		if (oh2_listen_host_is_active())
		{
			port_config const *hp = port_get_config();
			if (hp && hp->ares_url[0]) oh2_ares_host_shutdown();
			oh2_listen_host_stop();
		}
		else
		{
			port_config const *hp = port_get_config();
			char const *hmap = (hp && hp->current_map[0]) ? hp->current_map : "lockout";
			char const *hvar = (hp && hp->variant_name[0]) ? hp->variant_name : "slayer";
			if (oh2_listen_host_start(hmap, hvar, nullptr) && hp && hp->ares_url[0])
			{
				oh2_ares_host_start();
			}
		}
		return true;
	}
	if (vk_code == 'F' && g_ui.view_mode == 0) { g_ui.hide_full = !g_ui.hide_full; g_ui.selected = 0; return true; }
	if (vk_code == 'G' && g_ui.view_mode == 0) { g_ui.hide_empty = !g_ui.hide_empty; g_ui.selected = 0; return true; }
	if (vk_code == '1') { g_ui.view_mode = 0; g_ui.browser_tab = 0; g_ui.selected = 0; return true; }
	if (vk_code == '2') { g_ui.view_mode = 0; g_ui.browser_tab = 1; g_ui.selected = 0; return true; }
	if (vk_code == '3') { g_ui.view_mode = 0; g_ui.browser_tab = 2; g_ui.selected = 0; return true; }
	if (vk_code == '4') { g_ui.view_mode = 0; g_ui.browser_tab = 3; g_ui.selected = 0; return true; }
	if (vk_code == '5') { g_ui.view_mode = 0; g_ui.browser_tab = 4; g_ui.selected = 0; return true; }
	if (vk_code == '6') { g_ui.view_mode = 0; g_ui.browser_tab = 5; g_ui.selected = 0; return true; }
	if (vk_code == 'Q') { g_ui.view_mode = 0; g_ui.browser_tab = (g_ui.browser_tab + 5) % 6; g_ui.selected = 0; return true; }
	if (vk_code == 'E') { g_ui.view_mode = 0; g_ui.browser_tab = (g_ui.browser_tab + 1) % 6; g_ui.selected = 0; return true; }
	if (vk_code == VK_TAB)
	{
		g_ui.view_mode = (g_ui.view_mode + 1) % 3;
		if (g_ui.view_mode == 0 && !g_ui.loaded) refresh_ui_servers();
		if (g_ui.view_mode == 1 && !g_ui.ares_loaded) refresh_ui_ares();
		if (g_ui.view_mode == 2 && !g_ui.ares_stats_queried) refresh_ui_ares_stats();
		return true;
	}
	if (vk_code == VK_F5 || vk_code == 'R')
	{
		if (g_ui.view_mode == 0) refresh_ui_servers();
		else if (g_ui.view_mode == 1) refresh_ui_ares();
		else refresh_ui_ares_stats();
		return true;
	}
	if (g_ui.view_mode == 0)
	{
		auto filtered = get_filtered_servers(nullptr, nullptr);
		if (vk_code == VK_UP && g_ui.selected > 0) { g_ui.selected--; return true; }
		if (vk_code == VK_DOWN && g_ui.selected + 1 < (int)filtered.size()) { g_ui.selected++; return true; }
		if (vk_code == VK_RETURN && g_ui.selected >= 0 && g_ui.selected < (int)filtered.size())
		{
			oh2_server_entry const *srv = filtered[g_ui.selected];
			if (!srv->address.empty())
			{
				oh2_join_result jr;
				if (oh2_client_connect_udp(srv->address.c_str(), "Spartan", &jr, srv->host_key_id.c_str()))
				{
					launch_joined_match(jr, srv->address.c_str());
				}
			}
			return true;
		}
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

void oh2_browser_render_overlay(float viewport_w, float viewport_h)
{
	port_config const *pcfg_r = port_get_config();
	if (pcfg_r && pcfg_r->xbox_authentic) return;
	if (!g_ui.visible || !vk_renderer_is_initialized()) return;
	if (!g_ui.loaded && g_ui.view_mode == 0) refresh_ui_servers();
	if (!g_ui.ares_loaded && g_ui.view_mode == 1) refresh_ui_ares();
	ensure_font_tex();
	ensure_chrome_textures();

	float s = viewport_h / 640.0f;
	if (s < 0.70f) s = 0.70f;
	if (s > 2.25f) s = 2.25f;

	/* Classic 2004 Xbox Halo 2 wireframe frame + translucent navy fill (no clashing high-res PNG chrome) */
	submit_rect(viewport_w, viewport_h, 0.0f, 0.0f, viewport_w, viewport_h, 0.01f, 0.03f, 0.08f, 0.76f);

	float px = 32.0f * s;
	float py = 40.0f * s;
	float pw = viewport_w - px * 2.0f;
	float ph = viewport_h - py - 20.0f * s;
	draw_h2_classic_panel(viewport_w, viewport_h, px, py, pw, ph, s, 0.84f, false);

	/* Classic thin-lined Halo 2 header bar */
	float hdr_x = px + 24.0f * s;
	float hdr_y = py + 14.0f * s;
	float hdr_w = pw - 48.0f * s;
	float hdr_h = 46.0f * s;
	draw_h2_classic_panel(viewport_w, viewport_h, hdr_x, hdr_y, hdr_w, hdr_h, s, 0.90f, true);

	char const *title = (g_ui.view_mode == 0) ? "SERVER BROWSER"
		: (g_ui.view_mode == 1) ? "MATCHMAKING"
		: "SERVICE RECORD";
	submit_text(viewport_w, viewport_h, hdr_x + 21.0f * s, hdr_y + 13.0f * s, 2.2f * s, title, 0.02f, 0.05f, 0.10f, 0.90f);
	submit_text(viewport_w, viewport_h, hdr_x + 20.0f * s, hdr_y + 12.0f * s, 2.2f * s, title, 0.92f, 0.97f, 1.0f, 1.0f);

	int total_players = 0, dedi_count = 0;
	auto filtered = get_filtered_servers(&total_players, &dedi_count);
	if (g_ui.view_mode == 0)
	{
		char counts[128];
		_snprintf_s(counts, sizeof(counts), _TRUNCATE, "%d SERVERS  |  %d PLAYERS  |  %d DEDICATED",
			(int)filtered.size(), total_players, dedi_count);
		submit_text(viewport_w, viewport_h, hdr_x + hdr_w - 365.0f * s, hdr_y + 16.0f * s, 1.25f * s, counts, 0.62f, 0.88f, 1.0f, 0.95f);
	}
	else
	{
		submit_text(viewport_w, viewport_h, hdr_x + hdr_w - 200.0f * s, hdr_y + 16.0f * s, 1.3f * s, "HALO 2 // LIVE", 0.62f, 0.88f, 1.0f, 0.95f);
	}

	/* 6 Rounded-chamfer Halo 2 pill tabs */
	float bar_y = hdr_y + hdr_h + 6.0f * s;
	float bar_h = 30.0f * s;
	if (g_ui.view_mode == 0)
	{
		static char const *k_tabs[6] = { "ALL", "DEDICATED", "MULTIPLAYER", "CO-OP", "FORGE", "LAN" };
		submit_text(viewport_w, viewport_h, hdr_x + 6.0f * s, bar_y + 9.0f * s, 1.2f * s, "[Q]", 0.68f, 0.88f, 1.0f, 0.90f);
		submit_text(viewport_w, viewport_h, hdr_x + hdr_w - 32.0f * s, bar_y + 9.0f * s, 1.2f * s, "[E]", 0.68f, 0.88f, 1.0f, 0.90f);
		float tx0 = hdr_x + 40.0f * s;
		float avail_tw = hdr_w - 80.0f * s;
		float tw = avail_tw / 6.0f;
		for (int t = 0; t < 6; t++)
		{
			bool act = (g_ui.browser_tab == t);
			float tx = tx0 + (float)t * tw + 2.0f * s;
			float pill_w = tw - 4.0f * s;
			if (act)
			{
				draw_h2_classic_row_sel(viewport_w, viewport_h, tx, bar_y + 2.0f * s, pill_w, bar_h - 4.0f * s, s);
			}
			else
			{
				submit_rect(viewport_w, viewport_h, tx, bar_y + 2.0f * s, pill_w, bar_h - 4.0f * s, 0.03f, 0.09f, 0.18f, 0.72f);
				submit_rect(viewport_w, viewport_h, tx, bar_y + 2.0f * s, pill_w, 1.0f * s, 0.26f, 0.56f, 0.84f, 0.42f);
				submit_rect(viewport_w, viewport_h, tx, bar_y + bar_h - 3.0f * s, pill_w, 1.0f * s, 0.26f, 0.56f, 0.84f, 0.32f);
			}
			float lbl_len = measure_text_width(1.15f * s, k_tabs[t]);
			float lbl_x = tx + (pill_w - lbl_len) * 0.5f;
			if (lbl_x < tx + 6.0f * s) lbl_x = tx + 6.0f * s;
			submit_text(viewport_w, viewport_h, lbl_x, bar_y + 10.0f * s, 1.15f * s, k_tabs[t],
				act ? 1.0f : 0.72f, act ? 1.0f : 0.84f, act ? 1.0f : 0.95f, 1.0f);
		}
	}
	else
	{
		submit_rect(viewport_w, viewport_h, hdr_x, bar_y, hdr_w, bar_h, 0.03f, 0.08f, 0.16f, 0.78f);
		char const *hint = (g_ui.view_mode == 1)
			? "[TAB] VIEW  |  [1-6] SERVER BROWSER  |  [S] SERVICE RECORD  |  [R/F5] REFRESH"
			: "[TAB] VIEW  |  [1-6] SERVER BROWSER  |  [M] MATCHMAKING  |  [R/F5] REFRESH STATS";
		submit_text(viewport_w, viewport_h, hdr_x + 14.0f * s, bar_y + 10.0f * s, 1.15f * s, hint, 0.68f, 0.86f, 1.0f, 0.95f);
	}

	/* 2-Column Halo 2 body: Left list (~64%) + Right beveled info card (~34%) */
	float content_y = bar_y + bar_h + 10.0f * s;
	float footer_h = 40.0f * s;
	float footer_y = py + ph - footer_h - 8.0f * s;
	float body_h = footer_y - content_y - 10.0f * s;
	float left_x = hdr_x;
	float left_w = hdr_w * 0.635f;
	float card_x = left_x + left_w + hdr_w * 0.02f;
	float card_w = hdr_x + hdr_w - card_x;

	draw_h2_classic_panel(viewport_w, viewport_h, card_x, content_y, card_w, body_h, s, 0.84f, true);

	if (g_ui.view_mode == 0)
	{
		float col_h = 26.0f * s;
		float col0_x = left_x + 14.0f * s;
		float col1_x = left_x + left_w * 0.48f;
		float col2_x = left_x + left_w * 0.70f;
		float col3_x = left_x + left_w * 0.88f;
		submit_rect(viewport_w, viewport_h, left_x, content_y, left_w, col_h, 0.08f, 0.18f, 0.32f, 0.88f);
		submit_text(viewport_w, viewport_h, col0_x, content_y + 7.0f * s, 1.12f * s, "SERVER NAME", 0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col1_x, content_y + 7.0f * s, 1.12f * s, "MAP",         0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col2_x, content_y + 7.0f * s, 1.12f * s, "MODE",        0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col3_x, content_y + 7.0f * s, 1.12f * s, "PLY",         0.78f, 0.92f, 1.0f, 1.0f);

		float row_y = content_y + col_h + 6.0f * s;
		if (filtered.empty())
		{
			char const *msg = g_ui.stats.error.empty()
				? "NO MATCHING SERVERS ONLINE."
				: g_ui.stats.error.c_str();
			submit_text(viewport_w, viewport_h, left_x + 18.0f * s, row_y + 28.0f * s, 1.25f * s, msg, 0.96f, 0.80f, 0.36f, 1.0f);
			submit_text(viewport_w, viewport_h, left_x + 18.0f * s, row_y + 52.0f * s, 1.1f * s,
				"PRESS [R/F5] TO REFRESH OR [M] MATCHMAKING.", 0.72f, 0.86f, 0.98f, 0.90f);
		}
		else
		{
			float row_h = 28.0f * s;
			for (size_t i = 0; i < filtered.size() && row_y + row_h < footer_y - 36.0f * s; i++)
			{
				oh2_server_entry const &srv = *filtered[i];
				bool sel = ((int)i == g_ui.selected);
				if (sel)
				{
					draw_h2_classic_row_sel(viewport_w, viewport_h, left_x, row_y - 2.0f * s, left_w, row_h, s);
				}
				else if (i & 1)
				{
					submit_rect(viewport_w, viewport_h, left_x, row_y - 2.0f * s, left_w, row_h, 0.05f, 0.12f, 0.22f, 0.42f);
				}

				char c_name[32], c_map[20], c_mode[16], c_ply[16];
				_snprintf_s(c_name, sizeof(c_name), _TRUNCATE, "%.24s", srv.name.c_str());
				_snprintf_s(c_map, sizeof(c_map), _TRUNCATE, "%.13s", srv.map.c_str());
				_snprintf_s(c_mode, sizeof(c_mode), _TRUNCATE, "%.11s", srv.variant.c_str());
				_snprintf_s(c_ply, sizeof(c_ply), _TRUNCATE, "%d/%d", srv.players, srv.max_players);
				float tr_r = sel ? 1.0f : 0.86f, tr_g = sel ? 1.0f : 0.92f, tr_b = sel ? 1.0f : 0.98f;
				submit_text(viewport_w, viewport_h, col0_x, row_y + 6.0f * s, 1.08f * s, c_name, tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col1_x, row_y + 6.0f * s, 1.08f * s, c_map,  tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col2_x, row_y + 6.0f * s, 1.08f * s, c_mode, tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col3_x, row_y + 6.0f * s, 1.08f * s, c_ply,  tr_r, tr_g, tr_b, 1.0f);
				row_y += row_h + 2.0f * s;
			}
		}

		/* Right Info Card content inset safely inside h2_info_card.png inner border */
		float ic_x = card_x + 24.0f * s;
		float ic_w = card_w - 48.0f * s;
		submit_text(viewport_w, viewport_h, ic_x, content_y + 24.0f * s, 1.25f * s, "GAME DETAILS", 0.90f, 0.96f, 1.0f, 1.0f);
		submit_rect(viewport_w, viewport_h, ic_x, content_y + 46.0f * s, ic_w, 1.0f * s, 0.30f, 0.72f, 0.98f, 0.48f);
		float cy = content_y + 62.0f * s;
		if (!filtered.empty() && g_ui.selected >= 0 && g_ui.selected < (int)filtered.size())
		{
			oh2_server_entry const &srv = *filtered[g_ui.selected];
			char cb[128];
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.25f * s, srv.name.c_str(), 1.0f, 1.0f, 1.0f, 1.0f); cy += 28.0f * s;
			_snprintf_s(cb, sizeof(cb), _TRUNCATE, "MAP: %s", srv.map.c_str());
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.12f * s, cb, 0.66f, 0.88f, 1.0f, 1.0f); cy += 22.0f * s;
			_snprintf_s(cb, sizeof(cb), _TRUNCATE, "MODE: %s", srv.variant.c_str());
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.12f * s, cb, 0.86f, 0.93f, 1.0f, 1.0f); cy += 22.0f * s;
			_snprintf_s(cb, sizeof(cb), _TRUNCATE, "PLAYERS: %d / %d", srv.players, srv.max_players);
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.12f * s, cb, 0.86f, 0.93f, 1.0f, 1.0f); cy += 22.0f * s;
			_snprintf_s(cb, sizeof(cb), _TRUNCATE, "TYPE: %s", srv.dedicated ? "DEDICATED" : "LOBBY HOST");
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.12f * s, cb, 0.98f, 0.82f, 0.34f, 1.0f); cy += 22.0f * s;
			_snprintf_s(cb, sizeof(cb), _TRUNCATE, "ADDR: %s", srv.address.c_str());
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.02f * s, cb, 0.72f, 0.84f, 0.95f, 0.95f); cy += 30.0f * s;
			submit_rect(viewport_w, viewport_h, ic_x, cy, ic_w, 28.0f * s, 0.14f, 0.42f, 0.72f, 0.88f);
			submit_text(viewport_w, viewport_h, ic_x + 18.0f * s, cy + 8.0f * s, 1.15f * s, "[ENTER] JOIN GAME", 1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.12f * s, "MASTER STATUS:", 0.72f, 0.86f, 0.98f, 1.0f); cy += 22.0f * s;
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.18f * s,
				g_ui.stats.master_sig_verified ? "ED25519 VERIFIED" : "STANDBY",
				g_ui.stats.master_sig_verified ? 0.42f : 0.95f,
				g_ui.stats.master_sig_verified ? 0.95f : 0.80f,
				g_ui.stats.master_sig_verified ? 0.56f : 0.42f, 1.0f); cy += 30.0f * s;
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.08f * s, "SELECT A TAB [1-6]", 0.76f, 0.88f, 0.98f, 0.90f); cy += 20.0f * s;
			submit_text(viewport_w, viewport_h, ic_x, cy, 1.08f * s, "OR PRESS [R] TO SCAN.", 0.76f, 0.88f, 0.98f, 0.90f);
		}
		/* Recessed filter strip clearly separated above footer */
		float flt_y = footer_y - 30.0f * s;
		submit_rect(viewport_w, viewport_h, left_x, flt_y, left_w, 22.0f * s, 0.03f, 0.07f, 0.14f, 0.82f);
		submit_rect(viewport_w, viewport_h, left_x, flt_y, left_w, 1.0f * s, 0.24f, 0.54f, 0.82f, 0.42f);
		char flt_line[128];
		_snprintf_s(flt_line, sizeof(flt_line), _TRUNCATE, "SIG: %s   |   HIDE FULL [F]: %s   |   HIDE EMPTY [G]: %s",
			g_ui.stats.master_sig_verified ? "VERIFIED" : "STANDBY",
			g_ui.hide_full ? "ON" : "OFF", g_ui.hide_empty ? "ON" : "OFF");
		submit_text(viewport_w, viewport_h, left_x + 12.0f * s, flt_y + 5.0f * s, 1.02f * s, flt_line, 0.68f, 0.88f, 1.0f, 0.95f);
	}
	else if (g_ui.view_mode == 1)
	{
		float col_h = 26.0f * s;
		float col0_x = left_x + 14.0f * s;
		float col1_x = left_x + left_w * 0.48f;
		float col2_x = left_x + left_w * 0.70f;
		float col3_x = left_x + left_w * 0.88f;
		submit_rect(viewport_w, viewport_h, left_x, content_y, left_w, col_h, 0.08f, 0.18f, 0.32f, 0.88f);
		submit_text(viewport_w, viewport_h, col0_x, content_y + 7.0f * s, 1.12f * s, "SESSION NAME", 0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col1_x, content_y + 7.0f * s, 1.12f * s, "MAP",          0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col2_x, content_y + 7.0f * s, 1.12f * s, "MODE",         0.78f, 0.92f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, col3_x, content_y + 7.0f * s, 1.12f * s, "SLOTS",        0.78f, 0.92f, 1.0f, 1.0f);
		float row_y = content_y + col_h + 6.0f * s;
		if (g_ui.ares_sessions.empty())
		{
			submit_text(viewport_w, viewport_h, left_x + 18.0f * s, row_y + 28.0f * s, 1.2f * s,
				g_ui.ares_error.empty() ? "NO BLAM LIVE SESSIONS FOUND." : g_ui.ares_error.c_str(),
				0.96f, 0.80f, 0.36f, 1.0f);
		}
		else
		{
			float row_h = 28.0f * s;
			for (size_t i = 0; i < g_ui.ares_sessions.size() && row_y + row_h < footer_y - 12.0f * s; i++)
			{
				s_ares_ui_entry const &ent = g_ui.ares_sessions[i];
				bool sel = ((int)i == g_ui.ares_selected);
				if (sel)
				{
					draw_h2_classic_row_sel(viewport_w, viewport_h, left_x, row_y - 2.0f * s, left_w, row_h, s);
				}
				char c_name[32], c_map[20], c_mode[16], c_sl[16];
				_snprintf_s(c_name, sizeof(c_name), _TRUNCATE, "%.24s", ent.name.c_str());
				_snprintf_s(c_map, sizeof(c_map), _TRUNCATE, "%.13s", ent.map.c_str());
				_snprintf_s(c_mode, sizeof(c_mode), _TRUNCATE, "%.11s", ent.variant.c_str());
				_snprintf_s(c_sl, sizeof(c_sl), _TRUNCATE, "%u/%u",
					(unsigned)ent.filled_slots, (unsigned)(ent.filled_slots + ent.open_slots));
				float tr_r = sel ? 1.0f : 0.86f, tr_g = sel ? 1.0f : 0.92f, tr_b = sel ? 1.0f : 0.98f;
				submit_text(viewport_w, viewport_h, col0_x, row_y + 6.0f * s, 1.08f * s, c_name, tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col1_x, row_y + 6.0f * s, 1.08f * s, c_map,  tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col2_x, row_y + 6.0f * s, 1.08f * s, c_mode, tr_r, tr_g, tr_b, 1.0f);
				submit_text(viewport_w, viewport_h, col3_x, row_y + 6.0f * s, 1.08f * s, c_sl,   tr_r, tr_g, tr_b, 1.0f);
				row_y += row_h + 2.0f * s;
			}
		}
		float ic_x = card_x + 24.0f * s;
		float ic_w = card_w - 48.0f * s;
		submit_text(viewport_w, viewport_h, ic_x, content_y + 24.0f * s, 1.25f * s, "MATCHMAKING", 0.90f, 0.96f, 1.0f, 1.0f);
		submit_rect(viewport_w, viewport_h, ic_x, content_y + 46.0f * s, ic_w, 1.0f * s, 0.30f, 0.72f, 0.98f, 0.48f);
		submit_text(viewport_w, viewport_h, ic_x, content_y + 62.0f * s, 1.12f * s, "BLAM LIVE LOBBIES", 0.62f, 0.88f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, ic_x, content_y + 86.0f * s, 1.08f * s, "LIVE.HALOSTATS.CC", 0.86f, 0.93f, 1.0f, 0.95f);
	}
	else
	{
		bool ws_ok = false;
		char peer_id[128] = "-", sid_str[64] = "-", sig_state[32] = "IDLE";
		uint32_t sig_count = 0;
		oh2_ares_get_runtime_summary(&ws_ok, peer_id, sizeof(peer_id), sid_str, sizeof(sid_str), sig_state, sizeof(sig_state), &sig_count);
		oh2_mp_sync_stats cli_st = {}, srv_st = {};
		oh2_mp_client_get_stats(&cli_st);
		oh2_mp_server_get_stats(&srv_st);

		float y = content_y + 14.0f * s;
		char buf[256];
		submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.45f * s, "HALO 2 SERVICE RECORD", 0.62f, 0.88f, 1.0f, 1.0f); y += 28.0f * s;
		if (g_ui.ares_stats_queried)
		{
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "KILLS: %llu     DEATHS: %llu",
				(unsigned long long)g_ui.ares_kills, (unsigned long long)g_ui.ares_deaths);
			submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.5f * s, buf, 0.42f, 0.96f, 0.52f, 1.0f);
		}
		else
		{
			submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.25f * s,
				g_ui.ares_stats_error.empty() ? "PRESS [R/F5] TO QUERY LIVE STATS" : g_ui.ares_stats_error.c_str(),
				0.94f, 0.78f, 0.36f, 1.0f);
		}
		y += 36.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "WS: %s   SIG: %s   HANDLED: %u", ws_ok ? "YES" : "NO", sig_state, (unsigned)sig_count);
		submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.15f * s, buf, 0.90f, 0.95f, 1.0f, 1.0f); y += 24.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "CLIENT: S=%u R=%u REJ=%u REM=%u", cli_st.packets_sent, cli_st.packets_recv, cli_st.packets_rejected, cli_st.remote_player_count);
		submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.15f * s, buf, 0.90f, 0.95f, 1.0f, 1.0f); y += 24.0f * s;
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "SERVER: S=%u R=%u REJ=%u PEER=%u", srv_st.packets_sent, srv_st.packets_recv, srv_st.packets_rejected, srv_st.active_peers);
		submit_text(viewport_w, viewport_h, left_x + 12.0f * s, y, 1.15f * s, buf, 0.90f, 0.95f, 1.0f, 1.0f);

		float ic_x = card_x + 24.0f * s;
		float ic_w = card_w - 48.0f * s;
		submit_text(viewport_w, viewport_h, ic_x, content_y + 24.0f * s, 1.25f * s, "PROFILE SUMMARY", 0.90f, 0.96f, 1.0f, 1.0f);
		submit_rect(viewport_w, viewport_h, ic_x, content_y + 46.0f * s, ic_w, 1.0f * s, 0.30f, 0.72f, 0.98f, 0.48f);
		s_oh2_faberlive_profile const *flp = oh2_faberlive_get_cached_profile();
		if (flp && flp->has_gamertag)
		{
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s", flp->gamertag);
			submit_text(viewport_w, viewport_h, ic_x, content_y + 62.0f * s, 1.30f * s, buf, 1.0f, 1.0f, 1.0f, 1.0f);
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, "TOUR %d  RANK %d", flp->tour, flp->rank);
			submit_text(viewport_w, viewport_h, ic_x, content_y + 90.0f * s, 1.12f * s, buf, 0.98f, 0.82f, 0.34f, 1.0f);
		}
	}

	/* Classic 2004 Xbox Halo 2 Footer Bar */
	draw_h2_classic_panel(viewport_w, viewport_h, hdr_x, footer_y, hdr_w, footer_h, s, 0.88f, false);
	/* Circular Xbox button glyph dots spaced cleanly with measure_text_width */
	struct { float r, g, b; char const *lbl; } const k_btns[] = {
		{ 0.22f, 0.86f, 0.36f, "A/ENTER JOIN" },
		{ 0.92f, 0.26f, 0.26f, "B/ESC BACK" },
		{ 0.24f, 0.58f, 0.98f, "X/R REFRESH" },
		{ 0.96f, 0.84f, 0.26f, oh2_listen_host_is_active() ? "H STOP HOST" : "H HOST LOBBY" },
		{ 0.58f, 0.78f, 0.96f, "M MATCHMAKING" },
		{ 0.96f, 0.52f, 0.26f, "F10 QUIT" }
	};
	float bx_cur = hdr_x + 18.0f * s;
	for (size_t bi = 0; bi < sizeof(k_btns) / sizeof(k_btns[0]); bi++)
	{
		float dsz = 13.0f * s;
		if (g_chrome.dot_glow >= VK_TEX_USER_FIRST)
		{
			submit_textured_rect(viewport_w, viewport_h, bx_cur, footer_y + (footer_h - dsz) * 0.5f, dsz, dsz,
				g_chrome.dot_glow, k_btns[bi].r, k_btns[bi].g, k_btns[bi].b, 1.0f);
		}
		else
		{
			submit_rect(viewport_w, viewport_h, bx_cur + 2.0f * s, footer_y + (footer_h - 9.0f * s) * 0.5f,
				9.0f * s, 9.0f * s, k_btns[bi].r, k_btns[bi].g, k_btns[bi].b, 1.0f);
		}
		submit_text(viewport_w, viewport_h, bx_cur + dsz + 4.0f * s, footer_y + (footer_h - 11.0f * s) * 0.5f,
			1.08f * s, k_btns[bi].lbl, 0.90f, 0.96f, 1.0f, 1.0f);
		bx_cur += dsz + 4.0f * s + measure_text_width(1.08f * s, k_btns[bi].lbl) + 26.0f * s;
	}

	/* Native Halo 2 QUIT confirmation dialog modal */
	if (g_ui.quit_prompt_open)
	{
		submit_rect(viewport_w, viewport_h, 0.0f, 0.0f, viewport_w, viewport_h, 0.0f, 0.0f, 0.0f, 0.58f);
		float dw = 460.0f * s;
		float dh = 196.0f * s;
		float dx = (viewport_w - dw) * 0.5f;
		float dy = (viewport_h - dh) * 0.5f;
		draw_h2_classic_panel(viewport_w, viewport_h, dx, dy, dw, dh, s, 0.95f, true);
		submit_text(viewport_w, viewport_h, dx + 20.0f * s, dy + 12.0f * s, 2.0f * s, "QUIT", 1.0f, 1.0f, 1.0f, 1.0f);
		submit_text(viewport_w, viewport_h, dx + 22.0f * s, dy + 62.0f * s, 1.35f * s, "ARE YOU SURE YOU WANT TO QUIT HALO 2?", 0.86f, 0.94f, 1.0f, 1.0f);

		float by = dy + 102.0f * s;
		for (int opt = 0; opt < 2; opt++)
		{
			bool sel = (g_ui.quit_choice == opt);
			if (sel)
			{
				draw_h2_classic_row_sel(viewport_w, viewport_h, dx + 24.0f * s, by, dw - 48.0f * s, 28.0f * s, s);
			}
			submit_text(viewport_w, viewport_h, dx + 42.0f * s, by + 9.0f * s, 1.3f * s, opt == 0 ? "QUIT" : "CANCEL",
				sel ? 1.0f : 0.76f, sel ? 1.0f : 0.84f, sel ? 1.0f : 0.94f, 1.0f);
			by += 32.0f * s;
		}
		submit_text(viewport_w, viewport_h, dx + 22.0f * s, dy + dh - 20.0f * s, 1.05f * s, "ENTER CONFIRM   ESC CANCEL", 0.68f, 0.86f, 1.0f, 0.90f);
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
	std::string body = std::string("{\"game_id\":\"halo2\",\"session_id\":\"") + g_pop.session_id + "\"}";
	oh2_http_response post_resp = {};
	oh2_http_request("POST", "https://halostats.cc/api/population",
		"Content-Type: application/json\r\n", body.data(), body.size(), &post_resp, 4500);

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

void oh2_mp_and_map_render_overlays(float viewport_w, float viewport_h)
{
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->xbox_authentic) return;
	if (g_ui.visible || !vk_renderer_is_initialized()) return;
	if (!g_pop.lock_init) return;

	bool draw_mp_map = g_pop.mp_menu_active_frame;
	g_pop.mp_menu_active_frame = false; /* strict per-frame flag: zero linger on back-out */
	if (!draw_mp_map) return;

	ULONGLONG now = GetTickCount64();
	float s = viewport_h / 640.0f;
	if (s < 0.70f) s = 0.70f;
	if (s > 2.25f) s = 2.25f;

	/* Halo 2 Live World Population Map fitted snugly inside the native Latest news bracket */
	ensure_font_tex();
	ensure_chrome_textures();
	pop_maybe_refresh(now);

	float px = viewport_w * 0.494f;
	float py = viewport_h * 0.594f;
	float pw = viewport_w * 0.404f;
	float ph = viewport_h * 0.266f;

	draw_h2_classic_panel(viewport_w, viewport_h, px, py, pw, ph, s, 0.86f, false);
	if (g_chrome.world_map >= VK_TEX_USER_FIRST)
		submit_textured_rect(viewport_w, viewport_h, px + 2.0f * s, py + 2.0f * s, pw - 4.0f * s, ph - 4.0f * s, g_chrome.world_map, 0.65f, 0.88f, 1.0f, 0.82f);

	/* Dedicated smoked-glass footer bar for legible status text */
	float ftr_h = 24.0f * s;
	float ftr_y = py + ph - ftr_h - 3.0f * s;
	submit_rect(viewport_w, viewport_h, px + 3.0f * s, ftr_y, pw - 6.0f * s, ftr_h, 0.02f, 0.05f, 0.11f, 0.88f);
	submit_rect(viewport_w, viewport_h, px + 3.0f * s, ftr_y, pw - 6.0f * s, 1.0f * s, 0.25f, 0.82f, 1.0f, 0.72f);

	/* Map plot area inset cleanly above the footer bar */
	float mx = px + pw * 0.035f;
	float my = py + ph * 0.06f;
	float mw = pw * 0.93f;
	float mh = (ftr_y - my) - 4.0f * s;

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
		float u = (d.lon + 180.0f) / 360.0f;
		float v = (90.0f - d.lat) / 180.0f;
		float dx = mx + u * mw;
		float dy = my + v * mh;
		float sz = (6.0f + std::min(5.0f, sqrtf((float)d.count) * 1.4f)) * s;
		float halo = sz * 1.9f;
		if (g_chrome.dot_glow >= VK_TEX_USER_FIRST)
		{
			submit_textured_rect(viewport_w, viewport_h, dx - halo * 0.5f, dy - halo * 0.5f, halo, halo, g_chrome.dot_glow, 0.35f, 0.86f, 1.0f, 0.42f * pulse);
			submit_textured_rect(viewport_w, viewport_h, dx - sz * 0.5f, dy - sz * 0.5f, sz, sz, g_chrome.dot_glow, 0.85f, 0.98f, 1.0f, 0.98f);
		}
	}

	float txt_y = ftr_y + (ftr_h - 10.0f * s) * 0.5f;
	submit_text(viewport_w, viewport_h, px + 14.0f * s, txt_y, 0.96f * s, "LIVE POPULATION", 0.74f, 0.93f, 1.0f, 0.96f);
	char status_line[48];
	if (ok)
		_snprintf_s(status_line, sizeof(status_line), _TRUNCATE, "%d ONLINE", total);
	else
		_snprintf_s(status_line, sizeof(status_line), _TRUNCATE, "OFFLINE");
	float st_w = measure_text_width(0.96f * s, status_line);
	submit_text(viewport_w, viewport_h, px + pw - st_w - 14.0f * s, txt_y, 0.96f * s, status_line,
		ok ? 0.48f : 0.96f, ok ? 0.96f : 0.78f, ok ? 0.72f : 0.38f, 0.98f);
}
