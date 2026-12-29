/* Clean-room Ares Live client matching Blam-Network/api (src/ares_live)
 * Implements exact BLF-over-HTTP framing, all 10 REST endpoints, and RFC 6455 /ws signalling.
 */

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include "ares_live_client.h"
#include "ed25519.h"
#include "http_client.h"
#include "master_browser.h"
#include "port/port_runtime.h"
#include "port_version.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

static char const k_ws_guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
static char const k_blam_title_headers[] = "X-Blam-Title-Id: 4D530064\r\nX-Blam-Game-Id: 2\r\n";
static std::mutex g_ticket_mtx;
static std::string g_blam_live_ticket;

static std::string get_ticket_copy(void)
{
	std::lock_guard<std::mutex> lk(g_ticket_mtx);
	if (!g_blam_live_ticket.empty()) return g_blam_live_ticket;
	char buf[1024] = {};
	DWORD n = GetEnvironmentVariableA("HALO_FABER_BLAM_LIVE_TICKET", buf, (DWORD)sizeof(buf));
	if (n > 0 && n < sizeof(buf)) return std::string(buf, n);
	return "";
}

static std::string build_blam_headers(char const *extra_crlf)
{
	std::string hdrs = extra_crlf ? extra_crlf : "";
	hdrs += k_blam_title_headers;
	std::string tok = get_ticket_copy();
	if (!tok.empty() && tok.size() <= 1024u)
	{
		bool clean = true;
		for (unsigned char c : tok)
		{
			if (c <= 0x20u || c == 0x7Fu) { clean = false; break; }
		}
		if (clean) hdrs += "X-Faber-Ticket: " + tok + "\r\n";
	}
	return hdrs;
}

static bool has_ctrl_or_ws(std::string const &s)
{
	for (unsigned char c : s)
	{
		if (c <= 0x20u || c == 0x7Fu) return true;
	}
	return false;
}

static bool is_loopback_host(std::string const &host)
{
	return _stricmp(host.c_str(), "127.0.0.1") == 0 ||
		_stricmp(host.c_str(), "localhost") == 0 ||
		_stricmp(host.c_str(), "::1") == 0 ||
		_stricmp(host.c_str(), "[::1]") == 0;
}

static bool allow_insecure_http_env(void)
{
	char allow_http[8] = "";
	DWORD an = GetEnvironmentVariableA("HALO_FABER_ALLOW_INSECURE_HTTP", allow_http, (DWORD)sizeof(allow_http));
	return (an == 1 && allow_http[0] == '1');
}

static std::wstring utf8_to_wide_ares(std::string const &s)
{
	if (s.empty()) return L"";
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0);
	if (n <= 0) return L"";
	std::wstring w((size_t)n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}

/* ---------- big-endian helpers */

inline void write_be16(uint8_t *dst, uint16_t v)
{
	dst[0] = (uint8_t)((v >> 8) & 0xFF);
	dst[1] = (uint8_t)(v & 0xFF);
}

inline void write_be32(uint8_t *dst, uint32_t v)
{
	dst[0] = (uint8_t)((v >> 24) & 0xFF);
	dst[1] = (uint8_t)((v >> 16) & 0xFF);
	dst[2] = (uint8_t)((v >> 8) & 0xFF);
	dst[3] = (uint8_t)(v & 0xFF);
}

inline uint16_t read_be16(uint8_t const *src)
{
	return (uint16_t)(((uint16_t)src[0] << 8) | src[1]);
}

inline uint32_t read_be32(uint8_t const *src)
{
	return ((uint32_t)src[0] << 24) |
		((uint32_t)src[1] << 16) |
		((uint32_t)src[2] << 8) |
		(uint32_t)src[3];
}

/* ---------- minimal FIPS 180-4 SHA-1 (for RFC 6455 Sec-WebSocket-Accept) */

inline uint32_t rotl32(uint32_t x, int n)
{
	return (x << n) | (x >> (32 - n));
}

void oh2_sha1(void const *data, size_t len, uint8_t out20[20])
{
	uint32_t h0 = 0x67452301u;
	uint32_t h1 = 0xEFCDAB89u;
	uint32_t h2 = 0x98BADCFEu;
	uint32_t h3 = 0x10325476u;
	uint32_t h4 = 0xC3D2E1F0u;

	std::vector<uint8_t> msg((uint8_t const *)data, (uint8_t const *)data + len);
	uint64_t bit_len = (uint64_t)len * 8ULL;
	msg.push_back(0x80);
	while ((msg.size() % 64) != 56) msg.push_back(0x00);
	for (int i = 7; i >= 0; i--) msg.push_back((uint8_t)((bit_len >> (i * 8)) & 0xFF));

	for (size_t off = 0; off < msg.size(); off += 64)
	{
		uint32_t w[80];
		for (int i = 0; i < 16; i++)
		{
			w[i] = read_be32(&msg[off + (size_t)i * 4]);
		}
		for (int i = 16; i < 80; i++)
		{
			w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
		}
		uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
		for (int i = 0; i < 80; i++)
		{
			uint32_t f = 0, k = 0;
			if (i < 20)      { f = (b & c) | ((~b) & d);          k = 0x5A827999u; }
			else if (i < 40) { f = b ^ c ^ d;                     k = 0x6ED9EBA1u; }
			else if (i < 60) { f = (b & c) | (b & d) | (c & d);   k = 0x8F1BBCDCu; }
			else             { f = b ^ c ^ d;                     k = 0xCA62C1D6u; }
			uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
			e = d; d = c; c = rotl32(b, 30); b = a; a = tmp;
		}
		h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
	}

	write_be32(out20 + 0, h0);
	write_be32(out20 + 4, h1);
	write_be32(out20 + 8, h2);
	write_be32(out20 + 12, h3);
	write_be32(out20 + 16, h4);
}

std::string trim_base_url(char const *base_url)
{
	return oh2_ares_scope_halo2_url(base_url);
}

bool parse_url_host_port(char const *base_url, std::string *out_host, uint16_t *out_port, std::string *out_base_path, bool *out_tls = nullptr)
{
	if (!base_url || !base_url[0]) return false;
	std::string u = base_url;
	bool is_tls = false;
	size_t scheme_pos = u.find("://");
	if (scheme_pos != std::string::npos)
	{
		std::string scheme = u.substr(0, scheme_pos);
		if (_stricmp(scheme.c_str(), "https") == 0 || _stricmp(scheme.c_str(), "wss") == 0)
		{
			is_tls = true;
		}
		else if (_stricmp(scheme.c_str(), "http") != 0 && _stricmp(scheme.c_str(), "ws") != 0)
		{
			return false;
		}
		u = u.substr(scheme_pos + 3);
	}
	size_t slash_pos = u.find('/');
	std::string hostport = (slash_pos == std::string::npos) ? u : u.substr(0, slash_pos);
	std::string base_path = (slash_pos == std::string::npos) ? "" : u.substr(slash_pos);
	while (!base_path.empty() && base_path.back() == '/') base_path.pop_back();

	uint16_t port = is_tls ? 443 : k_ares_default_port;
	std::string host = hostport;
	size_t colon = hostport.rfind(':');
	if (colon != std::string::npos)
	{
		host = hostport.substr(0, colon);
		int p = atoi(hostport.substr(colon + 1).c_str());
		if (p <= 0 || p > 65535) return false;
		port = (uint16_t)p;
	}
	if (host.empty() || has_ctrl_or_ws(host) || has_ctrl_or_ws(base_path)) return false;
	if (out_host) *out_host = host;
	if (out_port) *out_port = port;
	if (out_base_path) *out_base_path = base_path;
	if (out_tls) *out_tls = is_tls;
	return true;
}

std::string json_escape(std::string const &s)
{
	std::string out;
	out.reserve(s.size() + 8);
	for (unsigned char c : s)
	{
		if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back((char)c); }
		else if (c == '\n') out += "\\n";
		else if (c == '\r') out += "\\r";
		else if (c == '\t') out += "\\t";
		else if (c < 0x20u)
		{
			char hex[8];
			_snprintf_s(hex, sizeof(hex), _TRUNCATE, "\\u%04x", (unsigned)c);
			out += hex;
		}
		else out.push_back((char)c);
	}
	return out;
}

static bool json_parse_string_token(std::string const &json, size_t *io_pos, std::string *out)
{
	size_t pos = *io_pos;
	if (pos >= json.size() || json[pos] != '"') return false;
	pos++;
	std::string val;
	while (pos < json.size() && json[pos] != '"')
	{
		if (json[pos] == '\\' && pos + 1 < json.size())
		{
			char next = json[++pos];
			if (next == 'n') val.push_back('\n');
			else if (next == 'r') val.push_back('\r');
			else if (next == 't') val.push_back('\t');
			else val.push_back(next);
		}
		else
		{
			val.push_back(json[pos]);
		}
		pos++;
	}
	if (pos >= json.size() || json[pos] != '"') return false;
	*io_pos = pos + 1;
	if (out) *out = std::move(val);
	return true;
}

bool json_extract_string(std::string const &json, char const *key, std::string *out)
{
	if (!key || !key[0]) return false;
	size_t pos = 0;
	int depth = 0;
	bool expect_key = false;
	while (pos < json.size())
	{
		char c = json[pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { pos++; continue; }
		if (c == '{')
		{
			depth++;
			if (depth > 32) return false;
			expect_key = (depth == 1);
			pos++;
			continue;
		}
		if (c == '}')
		{
			if (depth == 0) return false;
			depth--;
			expect_key = false;
			pos++;
			continue;
		}
		if (c == ',' && depth == 1)
		{
			expect_key = true;
			pos++;
			continue;
		}
		if (c == '"')
		{
			std::string tok;
			if (!json_parse_string_token(json, &pos, &tok)) return false;
			if (depth == 1 && expect_key)
			{
				expect_key = false;
				while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
				if (pos < json.size() && json[pos] == ':')
				{
					pos++;
					while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
					if (tok == key && pos < json.size() && json[pos] == '"')
					{
						return json_parse_string_token(json, &pos, out);
					}
				}
			}
			continue;
		}
		pos++;
	}
	return false;
}

void set_err(std::string *out_err, std::string const &msg)
{
	if (out_err) *out_err = msg;
}

bool ares_post_blf(
	char const *base_url,
	char const *route,
	std::vector<uint8_t> const &blf_bytes,
	oh2_http_response *out_resp,
	std::string *out_err)
{
	std::string url = trim_base_url(base_url) + route;
	uint8_t b_rand[8];
	oh2_random_bytes(b_rand, sizeof(b_rand));
	char boundary[48];
	_snprintf_s(boundary, sizeof(boundary), _TRUNCATE,
		"----OpenH2Ares_%02x%02x%02x%02x%02x%02x%02x%02x",
		b_rand[0], b_rand[1], b_rand[2], b_rand[3],
		b_rand[4], b_rand[5], b_rand[6], b_rand[7]);

	std::string body;
	body.reserve(blf_bytes.size() + 256);
	body += "--";
	body += boundary;
	body += "\r\nContent-Disposition: form-data; name=\"upload\"; filename=\"upload.blf\"\r\n";
	body += "Content-Type: application/octet-stream\r\n\r\n";
	if (!blf_bytes.empty())
	{
		body.append((char const *)blf_bytes.data(), blf_bytes.size());
	}
	body += "\r\n--";
	body += boundary;
	body += "--\r\n";

	std::string headers = build_blam_headers((std::string("Content-Type: multipart/form-data; boundary=") + boundary + "\r\n").c_str());
	if (!oh2_http_request("POST", url.c_str(), headers.c_str(), body.data(), body.size(), out_resp, 5000))
	{
		set_err(out_err, std::string("HTTP request failed: ") + url);
		return false;
	}
	if (out_resp->status_code < 200 || out_resp->status_code >= 300)
	{
		char buf[128];
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "HTTP %d on %s", out_resp->status_code, route);
		set_err(out_err, buf);
		return false;
	}
	return true;
}

void write_u64_data(oh2_ares_online_data *d, uint8_t type, uint64_t val)
{
	memset(d, 0, sizeof(*d));
	d->type = type;
	memcpy(d->data, &val, sizeof(val));
}

bool read_u64_data(oh2_ares_online_data const &d, uint64_t *out)
{
	if (!out) return false;
	if (d.type == k_ares_data_null) return false;
	memcpy(out, d.data, sizeof(*out));
	return true;
}

bool send_all(SOCKET s, uint8_t const *buf, size_t len)
{
	size_t sent = 0;
	while (sent < len)
	{
		int n = send(s, (char const *)(buf + sent), (int)(len - sent), 0);
		if (n <= 0) return false;
		sent += (size_t)n;
	}
	return true;
}

bool recv_exact_timeout(SOCKET s, uint8_t *buf, size_t len, int timeout_ms)
{
	size_t got = 0;
	DWORD start = GetTickCount();
	while (got < len)
	{
		int remain = timeout_ms - (int)(GetTickCount() - start);
		if (remain < 0) remain = 0;
		fd_set fds;
		FD_ZERO(&fds);
		FD_SET(s, &fds);
		timeval tv;
		tv.tv_sec = remain / 1000;
		tv.tv_usec = (remain % 1000) * 1000;
		int sel = select(0, &fds, NULL, NULL, &tv);
		if (sel <= 0) return false;
		int n = recv(s, (char *)(buf + got), (int)(len - got), 0);
		if (n <= 0) return false;
		got += (size_t)n;
	}
	return true;
}

} // namespace

uint64_t oh2_blam_derive_xuid_from_player_id(char const *player_id)
{
	uint64_t h = 0xCBF29CE484222325ULL;
	if (player_id)
	{
		for (size_t i = 0; player_id[i] != '\0'; i++)
		{
			unsigned char c = (unsigned char)player_id[i];
			if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
			h ^= (uint64_t)c;
			h *= 0x100000001B3ULL;
		}
	}
	return 0x0009000000000000ULL | (h & 0x0000FFFFFFFFFFFFULL);
}

std::string oh2_ares_format_xuid_hex(uint64_t xuid)
{
	char buf[17];
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%016llX", (unsigned long long)xuid);
	return std::string(buf);
}

bool oh2_ares_is_valid_session_id_hex(char const *s)
{
	if (!s) return false;
	for (int i = 0; i < 16; i++)
	{
		unsigned char c = (unsigned char)s[i];
		bool ok = ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
		if (!ok) return false;
	}
	return s[16] == '\0';
}

std::string oh2_ares_scope_halo2_url(char const *base_url)
{
	std::string s = base_url ? base_url : "";
	while (!s.empty() && s.back() == '/') s.pop_back();
	if (s.empty()) return s;
	if (s.size() >= 8 && _stricmp(s.c_str() + s.size() - 8, "/t/halo2") == 0) return s;
	if (s.find("/t/") != std::string::npos) return s;
	return s + "/t/halo2";
}

void oh2_ares_set_ticket(char const *ticket)
{
	std::lock_guard<std::mutex> lk(g_ticket_mtx);
	g_blam_live_ticket = (ticket && ticket[0]) ? ticket : "";
}

std::string oh2_ares_redact_ticket_url(std::string const &url)
{
	size_t pos = url.find("ticket=");
	if (pos == std::string::npos) return url;
	size_t end = url.find('&', pos);
	if (end == std::string::npos) end = url.size();
	return url.substr(0, pos + 7) + "[REDACTED]" + url.substr(end);
}

std::vector<uint8_t> oh2_ares_encode_h2gr_pgcr_blf(oh2_h2gr_match_pgcr const &match)
{
	static const size_t k_hdr_size = 144;
	static const size_t k_player_fixed = 268;
	static const size_t k_weapon_size = 16;
	size_t p_count = std::min<size_t>(16u, match.players.size());
	size_t total = k_hdr_size;
	for (size_t i = 0; i < p_count; i++)
	{
		size_t wc = std::min<size_t>(16u, match.players[i].weapons.size());
		total += k_player_fixed + wc * k_weapon_size;
	}
	std::vector<uint8_t> body(total, 0);
	uint16_t ver = 1;
	uint8_t mode = match.is_campaign ? 1u : 0u;
	uint8_t pc = (uint8_t)p_count;
	memcpy(body.data() + 0, &ver, 2);
	body[2] = mode;
	body[3] = pc;
	memcpy(body.data() + 4, &match.hopper_id, 4);
	memcpy(body.data() + 8, &match.duration_sec, 4);
	memcpy(body.data() + 12, &match.finished_at_sec, 8);
	memcpy(body.data() + 20, match.map_name, std::min<size_t>(31u, strnlen(match.map_name, 31u)));
	memcpy(body.data() + 52, match.gametype, std::min<size_t>(31u, strnlen(match.gametype, 31u)));
	memcpy(body.data() + 84, match.session_id, std::min<size_t>(16u, strnlen(match.session_id, 16u)));
	for (int t = 0; t < 8; t++)
	{
		memcpy(body.data() + 108 + (size_t)t * 4, &match.team_scores[t], 4);
	}

	size_t off = k_hdr_size;
	for (size_t i = 0; i < p_count; i++)
	{
		oh2_h2gr_player_stat const &p = match.players[i];
		memcpy(body.data() + off + 0, &p.xuid, 8);
		memcpy(body.data() + off + 8, p.gamertag, std::min<size_t>(15u, strnlen(p.gamertag, 15u)));
		memcpy(body.data() + off + 24, &p.team, 2);
		memcpy(body.data() + off + 26, &p.standing, 2);
		memcpy(body.data() + off + 28, &p.score, 4);
		memcpy(body.data() + off + 32, p.stats, 45u * 4u);
		memcpy(body.data() + off + 212, p.medals, 24u * 2u);
		uint8_t wc = (uint8_t)std::min<size_t>(16u, p.weapons.size());
		body[off + 260] = wc;
		memcpy(body.data() + off + 264, &p.flags, 4);
		off += k_player_fixed;
		for (size_t w = 0; w < wc; w++)
		{
			oh2_h2gr_weapon_stat const &ws = p.weapons[w];
			body[off + 0] = ws.weapon_id;
			memcpy(body.data() + off + 2, &ws.kills, 2);
			memcpy(body.data() + off + 4, &ws.deaths, 2);
			memcpy(body.data() + off + 6, &ws.headshots, 2);
			memcpy(body.data() + off + 8, &ws.shots_fired, 4);
			memcpy(body.data() + off + 12, &ws.shots_hit, 4);
			off += k_weapon_size;
		}
	}
	return oh2_ares_blf_wrap("h2gr", body.data(), body.size(), "h2_pgcr");
}

bool oh2_ares_upload_pgcr_blf(char const *base_url, std::vector<uint8_t> const &blf_bytes, std::string *out_err)
{
	if (!base_url || !base_url[0] || blf_bytes.empty()) return false;
	oh2_http_response resp;
	return ares_post_blf(base_url, "/upload_server/stats.ashx", blf_bytes, &resp, out_err);
}

void oh2_ares_upload_pgcr_blf_async(std::vector<uint8_t> blf_bytes)
{
#ifndef OPENH2_UNIT_TEST
	if (blf_bytes.empty()) return;
	std::string url;
	port_config const *cfg = port_get_config();
	if (cfg && cfg->ares_url[0])
	{
		url = cfg->ares_url;
	}
	else
	{
		char url_buf[512] = {};
		DWORD un = GetEnvironmentVariableA("HALO_FABER_BLAM_LIVE_URL", url_buf, (DWORD)sizeof(url_buf));
		if (un == 0 || un >= sizeof(url_buf)) return;
		url.assign(url_buf, un);
	}
	std::thread([url, blf_bytes = std::move(blf_bytes)]() {
		std::string err;
		oh2_ares_upload_pgcr_blf(url.c_str(), blf_bytes, &err);
	}).detach();
#else
	(void)blf_bytes;
#endif
}

bool oh2_ares_update_session_slots(
	char const *base_url,
	char const *session_id_hex,
	int filled_pub,
	int filled_priv,
	char const *map_name,
	char const *gametype,
	char const *host_gt,
	std::string *out_err)
{
	if (!base_url || !base_url[0] || !oh2_ares_is_valid_session_id_hex(session_id_hex))
	{
		set_err(out_err, "Invalid session_id for slot sync");
		return false;
	}
	char body[512];
	_snprintf_s(body, sizeof(body), _TRUNCATE,
		"{\"sessionId\":\"%s\",\"filledPublicSlots\":%d,\"filledPrivateSlots\":%d,"
		"\"mapName\":\"%s\",\"gametype\":\"%s\",\"hostGamertag\":\"%s\"}",
		session_id_hex,
		std::max(0, filled_pub),
		std::max(0, filled_priv),
		json_escape(map_name ? map_name : "").c_str(),
		json_escape(gametype ? gametype : "").c_str(),
		json_escape(host_gt ? host_gt : "").c_str());
	std::string url = oh2_ares_scope_halo2_url(base_url) + "/api/session/slots";
	std::string headers = build_blam_headers("Content-Type: application/json\r\n");
	oh2_http_response resp;
	if (!oh2_http_request("POST", url.c_str(), headers.c_str(), body, strlen(body), &resp, 5000))
	{
		set_err(out_err, "POST /api/session/slots failed");
		return false;
	}
	return resp.status_code >= 200 && resp.status_code < 300;
}

/* ---------- public helpers */

std::string oh2_ares_format_session_id(oh2_ares_session_id const &id)
{
	char buf[32];
	_snprintf_s(buf, sizeof(buf), _TRUNCATE,
		"%02X%02X%02X%02X:%02X%02X%02X%02X",
		id.data[0], id.data[1], id.data[2], id.data[3],
		id.data[4], id.data[5], id.data[6], id.data[7]);
	return buf;
}

void oh2_ares_encode_secure_address(
	oh2_ares_secure_address *out_addr,
	char const *ipv4_str,
	uint16_t game_port,
	char const *map_name,
	char const *variant_name,
	char const *server_name)
{
	memset(out_addr, 0, sizeof(*out_addr));
	struct in_addr ina = {};
	if (ipv4_str && ipv4_str[0])
	{
		inet_pton(AF_INET, ipv4_str, &ina);
	}
	if (ina.S_un.S_addr == 0)
	{
		ina.S_un.S_addr = htonl(INADDR_LOOPBACK);
	}
	uint16_t port_net = htons(game_port);
	/* [0..35]: Halo 2 XNADDR layout */
	memcpy(out_addr->data + 0, &ina.S_un.S_addr, 4);
	memcpy(out_addr->data + 4, &ina.S_un.S_addr, 4);
	memcpy(out_addr->data + 8, &port_net, 2);
	out_addr->data[10] = 0x02;
	out_addr->data[11] = 'H';
	out_addr->data[12] = '2';

	/* [36..237]: OpenH2 metadata block */
	memcpy(out_addr->data + 36, "OH2A", 4);
	memcpy(out_addr->data + 40, &ina.S_un.S_addr, 4);
	memcpy(out_addr->data + 44, &game_port, 2);
	if (map_name)     _snprintf_s((char *)(out_addr->data + 46),  64, _TRUNCATE, "%s", map_name);
	if (variant_name) _snprintf_s((char *)(out_addr->data + 110), 64, _TRUNCATE, "%s", variant_name);
	if (server_name)  _snprintf_s((char *)(out_addr->data + 174), 64, _TRUNCATE, "%s", server_name);
}

bool oh2_ares_decode_secure_address(
	oh2_ares_secure_address const &addr,
	std::string *out_ipv4,
	uint16_t *out_game_port,
	std::string *out_map,
	std::string *out_variant,
	std::string *out_server_name)
{
	if (memcmp(addr.data + 36, "OH2A", 4) == 0)
	{
		struct in_addr ina = {};
		memcpy(&ina.S_un.S_addr, addr.data + 40, 4);
		char ipbuf[64] = {};
		inet_ntop(AF_INET, &ina, ipbuf, sizeof(ipbuf));
		uint16_t port = 0;
		memcpy(&port, addr.data + 44, 2);
		if (out_ipv4) *out_ipv4 = ipbuf;
		if (out_game_port) *out_game_port = port;
		if (out_map) *out_map = std::string((char const *)(addr.data + 46), strnlen((char const *)(addr.data + 46), 63));
		if (out_variant) *out_variant = std::string((char const *)(addr.data + 110), strnlen((char const *)(addr.data + 110), 63));
		if (out_server_name) *out_server_name = std::string((char const *)(addr.data + 174), strnlen((char const *)(addr.data + 174), 63));
		return true;
	}
	/* Fallback: read XNADDR fields at offset 0 */
	struct in_addr ina = {};
	memcpy(&ina.S_un.S_addr, addr.data + 0, 4);
	if (ina.S_un.S_addr == 0) return false;
	uint16_t port_net = 0;
	memcpy(&port_net, addr.data + 8, 2);
	char ipbuf[64] = {};
	inet_ntop(AF_INET, &ina, ipbuf, sizeof(ipbuf));
	if (out_ipv4) *out_ipv4 = ipbuf;
	if (out_game_port) *out_game_port = ntohs(port_net);
	if (out_map) out_map->clear();
	if (out_variant) out_variant->clear();
	if (out_server_name) out_server_name->clear();
	return true;
}

void oh2_ares_encode_native_session_meta(
	oh2_ares_secure_address *io_addr,
	uint8_t const sid[8],
	uint8_t const skey[16],
	uint16_t tu15_game_port)
{
	if (!io_addr || !sid || !skey) return;
	/* Bytes [238..267] inside OH2A 320-byte opaque secure_address */
	memcpy(io_addr->data + 238, "TU15", 4);
	memcpy(io_addr->data + 242, sid, 8);
	memcpy(io_addr->data + 250, skey, 16);
	memcpy(io_addr->data + 266, &tu15_game_port, 2);
}

bool oh2_ares_decode_native_session_meta(
	oh2_ares_secure_address const &addr,
	uint8_t out_sid[8],
	uint8_t out_skey[16],
	uint16_t *out_tu15_game_port)
{
	if (memcmp(addr.data + 238, "TU15", 4) != 0) return false;
	if (out_sid) memcpy(out_sid, addr.data + 242, 8);
	if (out_skey) memcpy(out_skey, addr.data + 250, 16);
	if (out_tu15_game_port)
	{
		uint16_t prt = 0;
		memcpy(&prt, addr.data + 266, 2);
		*out_tu15_game_port = prt;
	}
	return true;
}

/* ---------- RFC 5389 STUN Binding codec & UDP NAT traversal helpers */

std::vector<uint8_t> oh2_stun_build_binding_request(uint8_t const txid12[12])
{
	std::vector<uint8_t> pkt(20, 0);
	/* Message Type: Binding Request (0x0001), Message Length: 0x0000 */
	pkt[0] = 0x00; pkt[1] = 0x01;
	pkt[2] = 0x00; pkt[3] = 0x00;
	/* Magic Cookie: 0x2112A442 (big-endian) */
	pkt[4] = 0x21; pkt[5] = 0x12; pkt[6] = 0xA4; pkt[7] = 0x42;
	if (txid12) memcpy(pkt.data() + 8, txid12, 12);
	return pkt;
}

bool oh2_stun_parse_binding_response(
	uint8_t const *bytes,
	size_t len,
	uint8_t const expected_txid12[12],
	std::string *out_ipv4,
	uint16_t *out_port)
{
	if (!bytes || len < 20) return false;
	/* Binding Success Response = 0x0101 */
	if (bytes[0] != 0x01 || bytes[1] != 0x01) return false;
	uint16_t msg_len = (uint16_t)(((uint16_t)bytes[2] << 8) | bytes[3]);
	if ((size_t)msg_len + 20u > len) return false;
	if (bytes[4] != 0x21 || bytes[5] != 0x12 || bytes[6] != 0xA4 || bytes[7] != 0x42) return false;
	if (expected_txid12 && memcmp(bytes + 8, expected_txid12, 12) != 0) return false;

	size_t pos = 20;
	size_t end = 20 + (size_t)msg_len;
	bool found_mapped = false;
	uint32_t mapped_ip_be = 0;
	uint16_t mapped_port = 0;

	while (pos + 4 <= end)
	{
		uint16_t attr_type = (uint16_t)(((uint16_t)bytes[pos] << 8) | bytes[pos + 1]);
		uint16_t attr_len = (uint16_t)(((uint16_t)bytes[pos + 2] << 8) | bytes[pos + 3]);
		pos += 4;
		if (pos + attr_len > end) break;
		/* XOR-MAPPED-ADDRESS (0x0020) preferred, MAPPED-ADDRESS (0x0001) fallback */
		if (attr_type == 0x0020 && attr_len >= 8 && bytes[pos + 1] == 0x01)
		{
			uint16_t xp = (uint16_t)(((uint16_t)bytes[pos + 2] << 8) | bytes[pos + 3]);
			mapped_port = (uint16_t)(xp ^ (uint16_t)(k_oh2_stun_magic_cookie >> 16));
			uint8_t ipb[4];
			ipb[0] = (uint8_t)(bytes[pos + 4] ^ 0x21);
			ipb[1] = (uint8_t)(bytes[pos + 5] ^ 0x12);
			ipb[2] = (uint8_t)(bytes[pos + 6] ^ 0xA4);
			ipb[3] = (uint8_t)(bytes[pos + 7] ^ 0x42);
			memcpy(&mapped_ip_be, ipb, 4);
			found_mapped = true;
			break;
		}
		else if (attr_type == 0x0001 && attr_len >= 8 && bytes[pos + 1] == 0x01 && !found_mapped)
		{
			mapped_port = (uint16_t)(((uint16_t)bytes[pos + 2] << 8) | bytes[pos + 3]);
			memcpy(&mapped_ip_be, bytes + pos + 4, 4);
			found_mapped = true;
		}
		pos += (attr_len + 3u) & ~3u;
	}

	if (!found_mapped) return false;
	struct in_addr ina = {};
	ina.S_un.S_addr = mapped_ip_be;
	char ipbuf[64] = {};
	inet_ntop(AF_INET, &ina, ipbuf, sizeof(ipbuf));
	if (out_ipv4) *out_ipv4 = ipbuf;
	if (out_port) *out_port = mapped_port;
	return true;
}

bool oh2_stun_discover_mapped_endpoint(
	char const *stun_host,
	uint16_t stun_port,
	uint16_t local_port,
	std::string *out_ipv4,
	uint16_t *out_port)
{
	if (!stun_host || !stun_host[0] || stun_port == 0) return false;
	WSADATA wsa = {};
	WSAStartup(MAKEWORD(2, 2), &wsa);

	struct addrinfo hints = {};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_protocol = IPPROTO_UDP;
	char port_str[16];
	_snprintf_s(port_str, sizeof(port_str), _TRUNCATE, "%u", (unsigned)stun_port);
	struct addrinfo *res = NULL;
	if (getaddrinfo(stun_host, port_str, &hints, &res) != 0 || !res) return false;

	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) { freeaddrinfo(res); return false; }

	DWORD to_ms = 600;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char const *)&to_ms, sizeof(to_ms));
	if (local_port != 0)
	{
		BOOL reuse = TRUE;
		setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char const *)&reuse, sizeof(reuse));
		sockaddr_in la = {};
		la.sin_family = AF_INET;
		la.sin_addr.S_un.S_addr = htonl(INADDR_ANY);
		la.sin_port = htons(local_port);
		bind(s, (sockaddr const *)&la, sizeof(la));
	}

	uint8_t txid[12] = {};
	DWORD t = GetTickCount();
	memcpy(txid, &t, 4);
	uint32_t pid = (uint32_t)GetCurrentProcessId();
	memcpy(txid + 4, &pid, 4);
	uint32_t seq = (uint32_t)(local_port ^ 0xA5A5u);
	memcpy(txid + 8, &seq, 4);

	std::vector<uint8_t> req = oh2_stun_build_binding_request(txid);
	sendto(s, (char const *)req.data(), (int)req.size(), 0, res->ai_addr, (int)res->ai_addrlen);
	freeaddrinfo(res);

	uint8_t rx[512];
	sockaddr_in from = {};
	int from_len = sizeof(from);
	int n = recvfrom(s, (char *)rx, sizeof(rx), 0, (sockaddr *)&from, &from_len);
	closesocket(s);
	if (n <= 0) return false;
	return oh2_stun_parse_binding_response(rx, (size_t)n, txid, out_ipv4, out_port);
}

bool oh2_udp_hole_punch_burst(
	char const *remote_ip,
	uint16_t remote_port,
	uint16_t local_port,
	int probes)
{
	if (!remote_ip || !remote_ip[0] || remote_port == 0) return false;
	if (probes <= 0) probes = 3;
	if (probes > 8) probes = 8;

	WSADATA wsa = {};
	WSAStartup(MAKEWORD(2, 2), &wsa);

	sockaddr_in dst = {};
	dst.sin_family = AF_INET;
	dst.sin_port = htons(remote_port);
	if (inet_pton(AF_INET, remote_ip, &dst.sin_addr) != 1) return false;

	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) return false;
	if (local_port != 0)
	{
		BOOL reuse = TRUE;
		setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char const *)&reuse, sizeof(reuse));
		sockaddr_in la = {};
		la.sin_family = AF_INET;
		la.sin_addr.S_un.S_addr = htonl(INADDR_ANY);
		la.sin_port = htons(local_port);
		bind(s, (sockaddr const *)&la, sizeof(la));
	}
	char const k_punch[8] = { 'F', 'B', 'P', 'U', 'N', 'C', 'H', 0 };
	int sent = 0;
	for (int i = 0; i < probes; i++)
	{
		if (sendto(s, k_punch, (int)sizeof(k_punch), 0, (sockaddr const *)&dst, sizeof(dst)) == (int)sizeof(k_punch))
			sent++;
	}
	closesocket(s);
	return sent > 0;
}

std::vector<uint8_t> oh2_relay_wrap_packet(uint8_t const session_id[8], uint8_t const *payload, size_t payload_len)
{
	std::vector<uint8_t> out;
	if (!session_id || (payload_len > 0 && !payload) || payload_len > 1400) return out;
	out.reserve(k_oh2_relay_header_size + payload_len);
	out.push_back('F'); out.push_back('B'); out.push_back('R'); out.push_back('1');
	out.insert(out.end(), session_id, session_id + 8);
	if (payload_len > 0) out.insert(out.end(), payload, payload + payload_len);
	return out;
}

bool oh2_relay_unwrap_packet(
	uint8_t const *packet,
	size_t packet_len,
	uint8_t out_session_id[8],
	uint8_t const **out_payload,
	size_t *out_payload_len)
{
	if (!packet || packet_len < k_oh2_relay_header_size) return false;
	if (memcmp(packet, "FBR1", 4) != 0) return false;
	if (out_session_id) memcpy(out_session_id, packet + 4, 8);
	if (out_payload) *out_payload = packet + k_oh2_relay_header_size;
	if (out_payload_len) *out_payload_len = packet_len - k_oh2_relay_header_size;
	return true;
}

/* ---------- BLF framing (_blf -> athr -> <payload> -> _eof) */

std::vector<uint8_t> oh2_ares_blf_wrap(char const magic4[4], void const *payload, size_t payload_len, char const *name)
{
	uint32_t const blf_size = 48;
	uint32_t const athr_size = 80;
	uint32_t const payload_chunk_size = (uint32_t)(12 + payload_len);
	uint32_t const eof_offset = blf_size + athr_size + payload_chunk_size;
	uint32_t const eof_size = 17;

	std::vector<uint8_t> out(eof_offset + eof_size, 0);
	uint8_t *p = out.data();

	/* _blf (size=48, v1.2, BE BOM 0xFEFF + name[34]) */
	memcpy(p + 0, "_blf", 4);
	write_be32(p + 4, blf_size);
	write_be16(p + 8, 1);
	write_be16(p + 10, 2);
	p[12] = 0xFE;
	p[13] = 0xFF;
	if (name && name[0])
	{
		size_t n = std::min<size_t>(strlen(name), 33);
		memcpy(p + 14, name, n);
	}
	p += blf_size;

	/* athr (size=80, v3.1) */
	memcpy(p + 0, "athr", 4);
	write_be32(p + 4, athr_size);
	write_be16(p + 8, 3);
	write_be16(p + 10, 1);
	memcpy(p + 12, "openh2", 6);
	write_be32(p + 28, 1); /* build_number_sequence */
	write_be32(p + 32, 0); /* build_number */
	_snprintf_s((char *)(p + 36), 28, _TRUNCATE, "%s", OPENH2_VERSION_STRING);
	memcpy(p + 64, "OpenH2", 6);
	p += athr_size;

	/* payload chunk (size=12+payload_len, v1.0, LE body) */
	memcpy(p + 0, magic4, 4);
	write_be32(p + 4, payload_chunk_size);
	write_be16(p + 8, 1);
	write_be16(p + 10, 0);
	if (payload && payload_len > 0)
	{
		memcpy(p + 12, payload, payload_len);
	}
	p += payload_chunk_size;

	/* _eof (size=17, v1.1, BE file_size + auth_type=0) */
	memcpy(p + 0, "_eof", 4);
	write_be32(p + 4, eof_size);
	write_be16(p + 8, 1);
	write_be16(p + 10, 1);
	write_be32(p + 12, eof_offset);
	p[16] = 0;

	return out;
}

bool oh2_ares_blf_unwrap(
	uint8_t const *bytes,
	size_t len,
	char const expected_magic4[4],
	std::vector<uint8_t> *out_payload,
	std::string *out_err)
{
	if (!bytes || len < 48 + 80 + 12 + 17)
	{
		set_err(out_err, "BLF buffer too small");
		return false;
	}
	size_t off = 0;
	bool saw_blf = false, saw_athr = false, saw_payload = false, saw_eof = false;
	while (len >= 12 && off <= len - 12)
	{
		char const *magic = (char const *)(bytes + off);
		uint32_t size = read_be32(bytes + off + 4);
		if (size < 12 || (size_t)size > len - off)
		{
			set_err(out_err, "Invalid BLF chunk size");
			return false;
		}
		if (memcmp(magic, "_blf", 4) == 0)
		{
			if (off != 0 || saw_blf)
			{
				set_err(out_err, "Duplicate or misplaced BLF _blf chunk");
				return false;
			}
			saw_blf = true;
		}
		else if (memcmp(magic, "athr", 4) == 0)
		{
			if (saw_athr)
			{
				set_err(out_err, "Duplicate BLF athr chunk");
				return false;
			}
			saw_athr = true;
		}
		else if (expected_magic4 && memcmp(magic, expected_magic4, 4) == 0)
		{
			if (saw_payload)
			{
				set_err(out_err, "Duplicate BLF payload chunk");
				return false;
			}
			if (out_payload)
			{
				out_payload->assign(bytes + off + 12, bytes + off + size);
			}
			saw_payload = true;
		}
		else if (memcmp(magic, "_eof", 4) == 0)
		{
			if (size < 17 || off > len - 17)
			{
				set_err(out_err, "Invalid BLF _eof chunk size");
				return false;
			}
			uint32_t file_size = read_be32(bytes + off + 12);
			if (file_size != (uint32_t)off)
			{
				set_err(out_err, "BLF _eof file_size mismatch");
				return false;
			}
			saw_eof = true;
			break;
		}
		off += size;
	}
	if (!saw_blf || !saw_athr || !saw_payload || !saw_eof)
	{
		set_err(out_err, "BLF missing required chunk(s)");
		return false;
	}
	return true;
}

/* ---------- HTTP REST endpoints */

bool oh2_ares_get_ip(char const *base_url, std::string *out_ip, std::string *out_err)
{
	std::string url = trim_base_url(base_url) + "/ip";
	std::string headers = build_blam_headers(NULL);
	oh2_http_response resp;
	if (!oh2_http_request("GET", url.c_str(), headers.c_str(), NULL, 0, &resp, 5000))
	{
		set_err(out_err, "GET /ip failed");
		return false;
	}
	if (resp.status_code != 200)
	{
		set_err(out_err, "GET /ip returned non-200");
		return false;
	}
	std::string ip = resp.body;
	while (!ip.empty() && (ip.back() == '\r' || ip.back() == '\n' || ip.back() == ' ')) ip.pop_back();
	if (out_ip) *out_ip = ip;
	return !ip.empty();
}

bool oh2_ares_session_create(char const *base_url, oh2_blf_xscc const &req, oh2_blf_xscr *out_resp, std::string *out_err)
{
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xscc", &req, sizeof(req), "session create");
	oh2_http_response resp;
	if (!ares_post_blf(base_url, "/api/session/create", blf, &resp, out_err)) return false;
	std::vector<uint8_t> payload;
	if (!oh2_ares_blf_unwrap((uint8_t const *)resp.body.data(), resp.body.size(), "xscr", &payload, out_err)) return false;
	if (payload.size() != sizeof(oh2_blf_xscr))
	{
		set_err(out_err, "xscr payload size mismatch");
		return false;
	}
	if (out_resp) memcpy(out_resp, payload.data(), sizeof(oh2_blf_xscr));
	return true;
}

bool oh2_ares_session_modify(char const *base_url, oh2_blf_xscm const &req, std::string *out_err)
{
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xscm", &req, sizeof(req), "session modify");
	oh2_http_response resp;
	return ares_post_blf(base_url, "/api/session/modify", blf, &resp, out_err);
}

bool oh2_ares_session_search(char const *base_url, char const *transport, oh2_blf_xssr *out_resp, std::string *out_err)
{
	std::string url = trim_base_url(base_url) + "/api/session/search?transport=" + (transport && transport[0] ? transport : "direct");
	std::string headers = build_blam_headers(NULL);
	oh2_http_response resp;
	if (!oh2_http_request("GET", url.c_str(), headers.c_str(), NULL, 0, &resp, 5000))
	{
		set_err(out_err, "GET /api/session/search failed");
		return false;
	}
	if (resp.status_code != 200)
	{
		set_err(out_err, "GET /api/session/search returned non-200");
		return false;
	}
	std::vector<uint8_t> payload;
	if (!oh2_ares_blf_unwrap((uint8_t const *)resp.body.data(), resp.body.size(), "xssr", &payload, out_err)) return false;
	if (payload.size() != sizeof(oh2_blf_xssr))
	{
		set_err(out_err, "xssr payload size mismatch");
		return false;
	}
	if (out_resp) memcpy(out_resp, payload.data(), sizeof(oh2_blf_xssr));
	return true;
}

bool oh2_ares_session_get_by_id(char const *base_url, oh2_ares_session_id const &id, oh2_blf_xsir *out_resp, std::string *out_err)
{
	oh2_blf_xsgi req;
	req.session_id = id;
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xsgi", &req, sizeof(req), "session get by id");
	oh2_http_response resp;
	if (!ares_post_blf(base_url, "/api/session/get-by-id", blf, &resp, out_err)) return false;
	std::vector<uint8_t> payload;
	if (!oh2_ares_blf_unwrap((uint8_t const *)resp.body.data(), resp.body.size(), "xsir", &payload, out_err)) return false;
	if (payload.size() != sizeof(oh2_blf_xsir))
	{
		set_err(out_err, "xsir payload size mismatch");
		return false;
	}
	if (out_resp) memcpy(out_resp, payload.data(), sizeof(oh2_blf_xsir));
	return true;
}

bool oh2_ares_session_migrate_host(char const *base_url, oh2_blf_xsmh const &req, oh2_blf_xsmr *out_resp, std::string *out_err)
{
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xsmh", &req, sizeof(req), "session migrate host");
	oh2_http_response resp;
	if (!ares_post_blf(base_url, "/api/session/migrate-host", blf, &resp, out_err)) return false;
	std::vector<uint8_t> payload;
	if (!oh2_ares_blf_unwrap((uint8_t const *)resp.body.data(), resp.body.size(), "xsmr", &payload, out_err)) return false;
	if (payload.size() != sizeof(oh2_blf_xsmr))
	{
		set_err(out_err, "xsmr payload size mismatch");
		return false;
	}
	if (out_resp) memcpy(out_resp, payload.data(), sizeof(oh2_blf_xsmr));
	return true;
}

bool oh2_ares_session_end(char const *base_url, oh2_ares_session_id const &id, std::string *out_err)
{
	oh2_blf_xsse req;
	req.session_id = id;
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xsse", &req, sizeof(req), "session end");
	oh2_http_response resp;
	return ares_post_blf(base_url, "/api/session/end", blf, &resp, out_err);
}

bool oh2_ares_session_delete(char const *base_url, oh2_ares_session_id const &id, std::string *out_err)
{
	oh2_blf_xsdl req;
	req.session_id = id;
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xsdl", &req, sizeof(req), "session delete");
	oh2_http_response resp;
	return ares_post_blf(base_url, "/api/session/delete", blf, &resp, out_err);
}

bool oh2_ares_stats_write(char const *base_url, oh2_blf_xswq const &req, std::string *out_err)
{
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xswq", &req, sizeof(req), "stats write");
	oh2_http_response resp;
	return ares_post_blf(base_url, "/api/stats/write", blf, &resp, out_err);
}

bool oh2_ares_stats_query(char const *base_url, oh2_blf_xsqq const &req, oh2_blf_xsqr *out_resp, std::string *out_err)
{
	std::vector<uint8_t> blf = oh2_ares_blf_wrap("xsqq", &req, sizeof(req), "stats query");
	oh2_http_response resp;
	if (!ares_post_blf(base_url, "/api/stats/query", blf, &resp, out_err)) return false;
	std::vector<uint8_t> payload;
	if (!oh2_ares_blf_unwrap((uint8_t const *)resp.body.data(), resp.body.size(), "xsqr", &payload, out_err)) return false;
	if (payload.size() != sizeof(oh2_blf_xsqr))
	{
		set_err(out_err, "xsqr payload size mismatch");
		return false;
	}
	if (out_resp) memcpy(out_resp, payload.data(), sizeof(oh2_blf_xsqr));
	return true;
}

/* ---------- RFC 6455 WebSocket framing & handshake primitives */

std::string oh2_ws_compute_accept(char const *client_key_b64)
{
	if (!client_key_b64 || !client_key_b64[0]) return "";
	std::string in = std::string(client_key_b64) + k_ws_guid;
	uint8_t digest[20];
	oh2_sha1(in.data(), in.size(), digest);
	return oh2_base64_encode(digest, sizeof(digest));
}

std::vector<uint8_t> oh2_ws_encode_frame(
	uint8_t opcode,
	uint8_t const *payload,
	size_t len,
	bool mask_client,
	uint8_t const *explicit_mask4)
{
	std::vector<uint8_t> frame;
	frame.reserve(len + 14);
	frame.push_back((uint8_t)(0x80u | (opcode & 0x0Fu)));
	uint8_t mask_bit = mask_client ? 0x80u : 0x00u;
	if (len <= 125)
	{
		frame.push_back((uint8_t)(mask_bit | len));
	}
	else if (len <= 65535)
	{
		frame.push_back((uint8_t)(mask_bit | 126u));
		frame.push_back((uint8_t)((len >> 8) & 0xFF));
		frame.push_back((uint8_t)(len & 0xFF));
	}
	else
	{
		frame.push_back((uint8_t)(mask_bit | 127u));
		for (int i = 7; i >= 0; i--)
		{
			frame.push_back((uint8_t)(((uint64_t)len >> (i * 8)) & 0xFF));
		}
	}
	if (mask_client)
	{
		uint8_t mask[4];
		if (explicit_mask4) memcpy(mask, explicit_mask4, 4);
		else oh2_random_bytes(mask, 4);
		frame.insert(frame.end(), mask, mask + 4);
		for (size_t i = 0; i < len; i++)
		{
			frame.push_back((uint8_t)(payload[i] ^ mask[i & 3]));
		}
	}
	else if (len > 0 && payload)
	{
		frame.insert(frame.end(), payload, payload + len);
	}
	return frame;
}

bool oh2_ws_decode_frame(
	uint8_t const *bytes,
	size_t len,
	uint8_t *out_opcode,
	bool *out_fin,
	std::vector<uint8_t> *out_payload,
	size_t *out_consumed)
{
	if (!bytes || len < 2) return false;
	bool fin = (bytes[0] & 0x80u) != 0;
	uint8_t opcode = bytes[0] & 0x0Fu;
	bool masked = (bytes[1] & 0x80u) != 0;
	uint64_t plen = bytes[1] & 0x7Fu;
	size_t pos = 2;
	if (plen == 126)
	{
		if (len < pos + 2) return false;
		plen = read_be16(bytes + pos);
		pos += 2;
	}
	else if (plen == 127)
	{
		if (len < pos + 8) return false;
		plen = ((uint64_t)read_be32(bytes + pos) << 32) | read_be32(bytes + pos + 4);
		pos += 8;
	}
	if (plen > 256u * 1024u) return false;
	uint8_t mask[4] = {};
	if (masked)
	{
		if (len < pos + 4) return false;
		memcpy(mask, bytes + pos, 4);
		pos += 4;
	}
	if (plen > (uint64_t)(len - pos)) return false;
	if (out_opcode) *out_opcode = opcode;
	if (out_fin) *out_fin = fin;
	if (out_payload)
	{
		out_payload->resize((size_t)plen);
		for (size_t i = 0; i < (size_t)plen; i++)
		{
			(*out_payload)[i] = masked ? (uint8_t)(bytes[pos + i] ^ mask[i & 3]) : bytes[pos + i];
		}
	}
	if (out_consumed) *out_consumed = pos + (size_t)plen;
	return true;
}

/* ---------- ICE / STUN / TURN signalling state machine & JSON envelope codec */

char const *oh2_ares_signal_state_name(oh2_ares_signal_state st)
{
	switch (st)
	{
	case k_ares_sig_idle:          return "IDLE";
	case k_ares_sig_registered:    return "REGISTERED";
	case k_ares_sig_offering:      return "OFFERING";
	case k_ares_sig_answered:      return "ANSWERED";
	case k_ares_sig_ice_gathering: return "ICE_GATHERING";
	case k_ares_sig_connected:     return "CONNECTED";
	case k_ares_sig_failed:        return "FAILED";
	default:                       return "UNKNOWN";
	}
}

bool oh2_ares_signal_parse_ice_candidate(std::string const &cand_line, oh2_ares_ice_candidate *out)
{
	if (!out) return false;
	*out = oh2_ares_ice_candidate{};
	if (cand_line.compare(0, 10, "candidate:") != 0) return false;

	std::vector<std::string> tok;
	size_t i = 0;
	while (i < cand_line.size())
	{
		while (i < cand_line.size() && (cand_line[i] == ' ' || cand_line[i] == '\t')) i++;
		if (i >= cand_line.size()) break;
		size_t j = i;
		while (j < cand_line.size() && cand_line[j] != ' ' && cand_line[j] != '\t') j++;
		tok.push_back(cand_line.substr(i, j - i));
		i = j;
	}
	/* candidate:<foundation> <component> <transport> <priority> <address> <port> typ <host|srflx|relay> */
	if (tok.size() < 8 || tok[6] != "typ") return false;
	int port_val = atoi(tok[5].c_str());
	if (port_val <= 0 || port_val > 65535) return false;
	std::string ctype = tok[7];
	if (ctype != "host" && ctype != "srflx" && ctype != "relay" && ctype != "prflx") return false;

	out->candidate = cand_line;
	out->transport = tok[2];
	out->address = tok[4];
	out->port = (uint16_t)port_val;
	out->cand_type = ctype;
	out->is_relay = (ctype == "relay");
	return true;
}

std::string oh2_ares_signal_encode_envelope(oh2_ares_signal_envelope const &env)
{
	std::string out = "{\"type\":\"" + json_escape(env.type) + "\"";
	if (!env.local_peer_id.empty())
		out += ",\"local_peer_id\":\"" + json_escape(env.local_peer_id) + "\"";
	if (!env.target_peer_id.empty())
		out += ",\"target_peer_id\":\"" + json_escape(env.target_peer_id) + "\",\"target_peer_type\":\"title\"";
	if (!env.sdp.empty())
		out += ",\"sdp\":\"" + json_escape(env.sdp) + "\"";
	if (!env.ice.candidate.empty())
	{
		out += ",\"candidate\":\"" + json_escape(env.ice.candidate) + "\"";
		out += ",\"mid\":\"" + json_escape(env.ice.mid.empty() ? "0" : env.ice.mid) + "\"";
	}
	out += "}";
	return out;
}

bool oh2_ares_signal_decode_envelope(std::string const &json, oh2_ares_signal_envelope *out_env)
{
	if (!out_env || json.empty()) return false;
	oh2_ares_signal_envelope env;
	if (!json_extract_string(json, "type", &env.type) || env.type.empty()) return false;
	json_extract_string(json, "local_peer_id", &env.local_peer_id);
	json_extract_string(json, "target_peer_id", &env.target_peer_id);
	json_extract_string(json, "sdp", &env.sdp);
	std::string cand_str;
	if (json_extract_string(json, "candidate", &cand_str) && !cand_str.empty())
	{
		if (!oh2_ares_signal_parse_ice_candidate(cand_str, &env.ice))
		{
			return false;
		}
		json_extract_string(json, "mid", &env.ice.mid);
	}
	*out_env = std::move(env);
	return true;
}

void oh2_ares_signal_init(
	oh2_ares_signal_session *s,
	char const *local_peer_id,
	char const *stun_url,
	char const *turn_url)
{
	if (!s) return;
	*s = oh2_ares_signal_session{};
	s->state = k_ares_sig_idle;
	if (local_peer_id) s->local_peer_id = local_peer_id;
	if (stun_url) s->stun_url = stun_url;
	if (turn_url) s->turn_url = turn_url;
}

bool oh2_ares_signal_on_envelope(
	oh2_ares_signal_session *s,
	oh2_ares_signal_envelope const &env,
	std::string *out_reply_json)
{
	if (!s || env.type.empty()) return false;
	if (env.local_peer_id.size() > k_ares_host_peer_id_len || env.target_peer_id.size() > k_ares_host_peer_id_len) return false;
	if (out_reply_json) out_reply_json->clear();

	if (env.type == "registered")
	{
		s->state = k_ares_sig_registered;
		return true;
	}
	if (env.type == "offer")
	{
		if (env.sdp.empty() || env.local_peer_id.empty()) return false;
		if (s->state != k_ares_sig_registered && s->state != k_ares_sig_idle && s->state != k_ares_sig_offering)
		{
			return false;
		}
		s->remote_peer_id = env.local_peer_id;
		s->remote_sdp = env.sdp;
		s->local_sdp = "v=0-openh2-answer";
		s->state = k_ares_sig_answered;
		s->answers_recv++;
		if (out_reply_json)
		{
			oh2_ares_signal_envelope reply;
			reply.type = "answer";
			reply.local_peer_id = s->local_peer_id;
			reply.target_peer_id = env.local_peer_id;
			reply.sdp = s->local_sdp;
			*out_reply_json = oh2_ares_signal_encode_envelope(reply);
		}
		return true;
	}
	if (env.type == "answer")
	{
		if (env.sdp.empty()) return false;
		if (s->state != k_ares_sig_offering && s->state != k_ares_sig_registered)
		{
			return false;
		}
		s->remote_sdp = env.sdp;
		if (!env.local_peer_id.empty()) s->remote_peer_id = env.local_peer_id;
		s->state = k_ares_sig_answered;
		s->answers_recv++;
		return true;
	}
	if (env.type == "ice_candidate")
	{
		if (env.ice.candidate.empty()) return false;
		if (s->state != k_ares_sig_answered && s->state != k_ares_sig_ice_gathering &&
			s->state != k_ares_sig_offering && s->state != k_ares_sig_connected)
		{
			return false;
		}
		if (s->remote_candidates.size() >= 64) return false;
		s->remote_candidates.push_back(env.ice);
		s->candidates_exchanged++;
		if (s->state != k_ares_sig_connected) s->state = k_ares_sig_ice_gathering;
		return true;
	}
	if (env.type == "ice_gathering_complete")
	{
		if (s->state != k_ares_sig_answered && s->state != k_ares_sig_ice_gathering && s->state != k_ares_sig_connected)
		{
			return false;
		}
		s->remote_gathering_done = true;
		s->state = k_ares_sig_connected;
		return true;
	}
	if (env.type == "error")
	{
		s->state = k_ares_sig_failed;
		return true;
	}
	return false;
}

/* ---------- minimal RFC 6455 WebSocket signalling client (/ws) */

struct oh2_ares_ws
{
	SOCKET sock = INVALID_SOCKET;
	HINTERNET hsession = NULL;
	HINTERNET hconn = NULL;
	HINTERNET hws = NULL;
	std::string peer_id;
	bool wsa_owned = false;

	/* WinHTTP WS background reader queue so timeout_ms == 0 never blocks main loop */
	std::mutex rx_mtx;
	std::condition_variable rx_cv;
	std::deque<std::string> rx_queue;
	bool rx_closed = false;
	std::thread rx_thread;
};

static bool ws_send_frame(SOCKET s, uint8_t opcode, uint8_t const *payload, size_t len)
{
	std::vector<uint8_t> frame = oh2_ws_encode_frame(opcode, payload, len, true, NULL);
	return send_all(s, frame.data(), frame.size());
}

static bool ws_verify_http101_headers(std::string const &hdrs, std::string const &expected_accept)
{
	size_t line_end = hdrs.find("\r\n");
	if (line_end == std::string::npos) return false;
	std::string status = hdrs.substr(0, line_end);
	if (status.size() < 13 || _strnicmp(status.c_str(), "HTTP/1.1 101 ", 13) != 0)
	{
		return false;
	}
	bool accept_ok = false;
	size_t pos = line_end + 2;
	while (pos < hdrs.size())
	{
		size_t next = hdrs.find("\r\n", pos);
		if (next == std::string::npos || next == pos) break;
		std::string line = hdrs.substr(pos, next - pos);
		pos = next + 2;
		size_t colon = line.find(':');
		if (colon == std::string::npos) continue;
		std::string name = line.substr(0, colon);
		if (_stricmp(name.c_str(), "Sec-WebSocket-Accept") == 0)
		{
			size_t v = colon + 1;
			while (v < line.size() && (line[v] == ' ' || line[v] == '\t')) v++;
			size_t ve = line.size();
			while (ve > v && (line[ve - 1] == ' ' || line[ve - 1] == '\t')) ve--;
			accept_ok = (line.substr(v, ve - v) == expected_accept);
			break;
		}
	}
	return accept_ok;
}

bool oh2_ares_ws_connect_redirect_safe(HINTERNET hreq)
{
	DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
	return WinHttpSetOption(hreq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir)) == TRUE;
}

oh2_ares_ws *oh2_ares_ws_connect_and_register(char const *base_url, char const *peer_id, std::string *out_err)
{
	std::string scoped = oh2_ares_scope_halo2_url(base_url);
	std::string host, base_path;
	uint16_t port = k_ares_default_port;
	bool is_tls = false;
	if (!parse_url_host_port(scoped.c_str(), &host, &port, &base_path, &is_tls))
	{
		set_err(out_err, "Invalid ares URL for WebSocket");
		return NULL;
	}
	if (!is_tls && !is_loopback_host(host) && !allow_insecure_http_env())
	{
		set_err(out_err, "Refusing insecure ws:// to non-loopback host");
		return NULL;
	}
	std::string ws_ticket = get_ticket_copy();
	std::string ws_path = base_path + "/ws";
	if (!ws_ticket.empty() && ws_ticket.size() <= 1024u && !has_ctrl_or_ws(ws_ticket))
	{
		ws_path += "?ticket=" + ws_ticket;
	}
	if (!peer_id)
	{
		set_err(out_err, "Ares peer_id must be 8..128 chars");
		return NULL;
	}
	size_t peer_len = strlen(peer_id);
	if (peer_len < 8 || peer_len > k_ares_host_peer_id_len || has_ctrl_or_ws(peer_id))
	{
		set_err(out_err, "Ares peer_id must be 8..128 printable chars");
		return NULL;
	}

	oh2_ares_ws *ws = new oh2_ares_ws();
	ws->peer_id = peer_id;

	if (is_tls)
	{
		std::wstring ua = utf8_to_wide_ares("OpenH2/" OPENH2_VERSION_STRING);
		ws->hsession = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!ws->hsession)
		{
			delete ws;
			set_err(out_err, "WinHttpOpen failed for wss://");
			return NULL;
		}
		WinHttpSetTimeouts(ws->hsession, 5000, 5000, 5000, 5000);
		std::wstring whost = utf8_to_wide_ares(host);
		ws->hconn = WinHttpConnect(ws->hsession, whost.c_str(), port, 0);
		std::wstring wpath = utf8_to_wide_ares(ws_path);
		HINTERNET hreq = ws->hconn ? WinHttpOpenRequest(ws->hconn, L"GET", wpath.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
		if (!hreq)
		{
			oh2_ares_ws_close(ws);
			set_err(out_err, "WinHttpOpenRequest failed for wss://");
			return NULL;
		}
		oh2_ares_ws_connect_redirect_safe(hreq);
		BOOL ok = WinHttpSetOption(hreq, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
		std::wstring whdrs = utf8_to_wide_ares(build_blam_headers(""));
		if (ok) ok = WinHttpSendRequest(hreq, whdrs.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
		if (ok) ok = WinHttpReceiveResponse(hreq, NULL);
		if (ok) ws->hws = WinHttpWebSocketCompleteUpgrade(hreq, 0);
		WinHttpCloseHandle(hreq);
		if (!ws->hws)
		{
			oh2_ares_ws_close(ws);
			set_err(out_err, "WinHttpWebSocketCompleteUpgrade failed");
			return NULL;
		}

		ws->rx_thread = std::thread([ws]() {
			std::vector<char> buf(64 * 1024);
			std::string acc;
			for (;;)
			{
				DWORD got = 0;
				WINHTTP_WEB_SOCKET_BUFFER_TYPE bt = WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE;
				DWORD err = WinHttpWebSocketReceive(ws->hws, buf.data(), (DWORD)buf.size(), &got, &bt);
				if (err != NO_ERROR || bt == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
				{
					break;
				}
				if (bt == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || bt == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
				{
					if (acc.size() + got > 256u * 1024u) break;
					acc.append(buf.data(), got);
					if (bt == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
					{
						{
							std::lock_guard<std::mutex> lk(ws->rx_mtx);
							if (ws->rx_queue.size() < 64)
							{
								ws->rx_queue.push_back(std::move(acc));
							}
						}
						acc.clear();
						ws->rx_cv.notify_one();
					}
				}
			}
			std::lock_guard<std::mutex> lk(ws->rx_mtx);
			ws->rx_closed = true;
			ws->rx_cv.notify_all();
		});
	}
	else
	{
		if (!is_loopback_host(host) && !allow_insecure_http_env())
		{
			delete ws;
			set_err(out_err, "Insecure ws:// blocked for non-loopback host (use wss:// or HALO_FABER_ALLOW_INSECURE_HTTP=1)");
			return NULL;
		}
		WSADATA wsa = {};
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		{
			delete ws;
			set_err(out_err, "WSAStartup failed");
			return NULL;
		}

		char port_str[16];
		_snprintf_s(port_str, sizeof(port_str), _TRUNCATE, "%u", (unsigned)port);
		struct addrinfo hints = {};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		struct addrinfo *res = NULL;
		if (getaddrinfo(host.c_str(), port_str, &hints, &res) != 0 || !res)
		{
			WSACleanup();
			delete ws;
			set_err(out_err, "Failed to resolve Ares WS host");
			return NULL;
		}

		SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
		if (s == INVALID_SOCKET || connect(s, res->ai_addr, (int)res->ai_addrlen) != 0)
		{
			if (s != INVALID_SOCKET) closesocket(s);
			freeaddrinfo(res);
			WSACleanup();
			delete ws;
			set_err(out_err, "TCP connect to Ares /ws failed");
			return NULL;
		}
		freeaddrinfo(res);

		uint8_t key_raw[16];
		oh2_random_bytes(key_raw, sizeof(key_raw));
		std::string ws_key = oh2_base64_encode(key_raw, sizeof(key_raw));
		std::string expected_accept = oh2_ws_compute_accept(ws_key.c_str());

		std::string req = "GET " + ws_path + " HTTP/1.1\r\n";
		req += "Host: " + host + ":" + port_str + "\r\n";
		req += "Upgrade: websocket\r\n";
		req += "Connection: Upgrade\r\n";
		req += "Sec-WebSocket-Key: " + ws_key + "\r\n";
		req += "Sec-WebSocket-Version: 13\r\n";
		req += build_blam_headers("");
		req += "\r\n";
		if (!send_all(s, (uint8_t const *)req.data(), req.size()))
		{
			closesocket(s);
			WSACleanup();
			delete ws;
			set_err(out_err, "Failed sending WS upgrade request");
			return NULL;
		}

		std::string hdrs;
		char ch = 0;
		DWORD start = GetTickCount();
		while (hdrs.size() < 4096 && hdrs.find("\r\n\r\n") == std::string::npos)
		{
			if ((int)(GetTickCount() - start) > 5000) break;
			if (!recv_exact_timeout(s, (uint8_t *)&ch, 1, 2000)) break;
			hdrs.push_back(ch);
		}
		if (!ws_verify_http101_headers(hdrs, expected_accept))
		{
			closesocket(s);
			WSACleanup();
			delete ws;
			set_err(out_err, "WS upgrade rejected or Sec-WebSocket-Accept mismatch");
			return NULL;
		}

		ws->sock = s;
		ws->wsa_owned = true;
	}

	std::string reg = std::string("{\"type\":\"register\",\"peer_id\":\"") + json_escape(peer_id) + "\"}";
	if (!oh2_ares_ws_send_json(ws, reg))
	{
		oh2_ares_ws_close(ws);
		set_err(out_err, "Failed sending WS register message");
		return NULL;
	}
	std::string reply;
	if (!oh2_ares_ws_recv_json(ws, &reply, 3000) || reply.find("\"registered\"") == std::string::npos)
	{
		oh2_ares_ws_close(ws);
		set_err(out_err, "WS register did not receive 'registered' ack");
		return NULL;
	}
	return ws;
}

bool oh2_ares_ws_send_json(oh2_ares_ws *ws, std::string const &json_text)
{
	if (!ws) return false;
	if (ws->hws)
	{
		DWORD err = WinHttpWebSocketSend(
			ws->hws,
			WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
			(PVOID)json_text.data(),
			(DWORD)json_text.size());
		return err == NO_ERROR;
	}
	if (ws->sock == INVALID_SOCKET) return false;
	return ws_send_frame(ws->sock, 0x1 /* text */, (uint8_t const *)json_text.data(), json_text.size());
}

bool oh2_ares_ws_recv_json(oh2_ares_ws *ws, std::string *out_json, int timeout_ms)
{
	if (!ws) return false;
	if (ws->hws)
	{
		std::unique_lock<std::mutex> lk(ws->rx_mtx);
		if (ws->rx_queue.empty() && !ws->rx_closed && timeout_ms > 0)
		{
			ws->rx_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [ws]() {
				return !ws->rx_queue.empty() || ws->rx_closed;
			});
		}
		if (ws->rx_queue.empty()) return false;
		if (out_json) *out_json = std::move(ws->rx_queue.front());
		ws->rx_queue.pop_front();
		return true;
	}
	if (ws->sock == INVALID_SOCKET) return false;
	DWORD start = GetTickCount();
	for (;;)
	{
		int remain = timeout_ms - (int)(GetTickCount() - start);
		if (remain < 0) remain = 0;

		fd_set fds;
		FD_ZERO(&fds);
		FD_SET(ws->sock, &fds);
		timeval tv;
		tv.tv_sec = remain / 1000;
		tv.tv_usec = (remain % 1000) * 1000;
		int sel = select(0, &fds, NULL, NULL, &tv);
		if (sel <= 0) return false;

		uint8_t hdr[2];
		if (!recv_exact_timeout(ws->sock, hdr, 2, 2000)) return false;
		uint8_t opcode = hdr[0] & 0x0Fu;
		bool masked = (hdr[1] & 0x80u) != 0;
		uint64_t plen = hdr[1] & 0x7Fu;
		if (plen == 126)
		{
			uint8_t ext[2];
			if (!recv_exact_timeout(ws->sock, ext, 2, 2000)) return false;
			plen = read_be16(ext);
		}
		else if (plen == 127)
		{
			uint8_t ext[8];
			if (!recv_exact_timeout(ws->sock, ext, 8, 2000)) return false;
			plen = ((uint64_t)read_be32(ext) << 32) | read_be32(ext + 4);
		}
		if (plen > 256u * 1024u) return false;
		uint8_t mask[4] = {};
		if (masked && !recv_exact_timeout(ws->sock, mask, 4, 2000)) return false;
		std::vector<uint8_t> payload((size_t)plen);
		if (plen > 0 && !recv_exact_timeout(ws->sock, payload.data(), (size_t)plen, 2000)) return false;
		if (masked)
		{
			for (size_t i = 0; i < payload.size(); i++) payload[i] ^= mask[i & 3];
		}

		if (opcode == 0x9 /* ping */)
		{
			ws_send_frame(ws->sock, 0xA /* pong */, payload.data(), payload.size());
			continue;
		}
		if (opcode == 0xA /* pong */)
		{
			continue;
		}
		if (opcode == 0x8 /* close */)
		{
			return false;
		}
		if (opcode == 0x1 /* text */)
		{
			if (out_json) out_json->assign((char const *)payload.data(), payload.size());
			return true;
		}
	}
}

void oh2_ares_ws_close(oh2_ares_ws *ws)
{
	if (!ws) return;
	if (ws->hws)
	{
		WinHttpWebSocketClose(ws->hws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
		if (ws->rx_thread.joinable()) ws->rx_thread.join();
		WinHttpCloseHandle(ws->hws);
		ws->hws = NULL;
	}
	if (ws->hconn) { WinHttpCloseHandle(ws->hconn); ws->hconn = NULL; }
	if (ws->hsession) { WinHttpCloseHandle(ws->hsession); ws->hsession = NULL; }
	if (ws->sock != INVALID_SOCKET)
	{
		ws_send_frame(ws->sock, 0x8 /* close */, NULL, 0);
		closesocket(ws->sock);
		ws->sock = INVALID_SOCKET;
	}
	if (ws->wsa_owned)
	{
		WSACleanup();
		ws->wsa_owned = false;
	}
	delete ws;
}

/* ---------- self-test covering all 13 BLF chunks + all 10 HTTP endpoints + 2-peer WS signalling */

bool oh2_ares_run_self_test(char const *ares_url)
{
	/* 1. Local BLF wrap/unwrap & tamper check */
	{
		oh2_blf_xscc sample = {};
		oh2_ares_encode_secure_address(&sample.secure_address, "127.0.0.1", 11775, "lockout", "slayer", "SelfTest");
		sample.flags = k_ares_flag_create_as_host | k_ares_flag_multiplayer;
		sample.max_public_slots = 16;
		std::vector<uint8_t> blf = oh2_ares_blf_wrap("xscc", &sample, sizeof(sample), "selftest");
		std::vector<uint8_t> unwrapped;
		std::string err;
		bool ok_roundtrip = (blf.size() == 48 + 80 + 479 + 17) &&
			oh2_ares_blf_unwrap(blf.data(), blf.size(), "xscc", &unwrapped, &err) &&
			unwrapped.size() == sizeof(sample) &&
			memcmp(unwrapped.data(), &sample, sizeof(sample)) == 0;
		blf[blf.size() - 3] ^= 0x55; /* corrupt _eof.file_size */
		bool ok_tamper = !oh2_ares_blf_unwrap(blf.data(), blf.size(), "xscc", &unwrapped, &err);
		if (!ok_roundtrip || !ok_tamper)
		{
			port_log("ares-test: FAIL local BLF check (roundtrip=%d tamper=%d)", (int)ok_roundtrip, (int)ok_tamper);
			return false;
		}
		std::string dec_ip, dec_map, dec_var, dec_name;
		uint16_t dec_port = 0;
		if (!oh2_ares_decode_secure_address(sample.secure_address, &dec_ip, &dec_port, &dec_map, &dec_var, &dec_name) ||
			dec_ip != "127.0.0.1" || dec_port != 11775 || dec_map != "lockout" || dec_var != "slayer")
		{
			port_log("ares-test: FAIL secure_address codec");
			return false;
		}
	}

	/* 1b. Offline RFC 6455 WebSocket accept & framing verification */
	{
		std::string acc = oh2_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==");
		if (acc != "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")
		{
			port_log("ares-test: FAIL RFC 6455 accept vector (got '%s')", acc.c_str());
			return false;
		}
		uint8_t const mask4[4] = { 0x37, 0xFA, 0x21, 0x3D };
		std::string long_msg(200, 'A');
		std::vector<uint8_t> f_short = oh2_ws_encode_frame(0x1, (uint8_t const *)"hello", 5, true, mask4);
		std::vector<uint8_t> f_long  = oh2_ws_encode_frame(0x1, (uint8_t const *)long_msg.data(), long_msg.size(), false, NULL);
		uint8_t op = 0;
		bool fin = false;
		std::vector<uint8_t> pay;
		size_t consumed = 0;
		bool ok_short = oh2_ws_decode_frame(f_short.data(), f_short.size(), &op, &fin, &pay, &consumed) &&
			op == 0x1 && fin && consumed == f_short.size() && pay.size() == 5 && memcmp(pay.data(), "hello", 5) == 0;
		bool ok_long = oh2_ws_decode_frame(f_long.data(), f_long.size(), &op, &fin, &pay, &consumed) &&
			op == 0x1 && fin && consumed == f_long.size() && pay.size() == 200 && memcmp(pay.data(), long_msg.data(), 200) == 0;
		bool ok_trunc = !oh2_ws_decode_frame(f_short.data(), f_short.size() - 1, &op, &fin, &pay, &consumed);
		if (!ok_short || !ok_long || !ok_trunc)
		{
			port_log("ares-test: FAIL WS frame codec (short=%d long=%d trunc=%d)", (int)ok_short, (int)ok_long, (int)ok_trunc);
			return false;
		}
	}

	/* 1c. Offline ICE candidate parser & signalling state machine verification */
	{
		oh2_ares_ice_candidate ch, cs, cr;
		bool ok_c =
			oh2_ares_signal_parse_ice_candidate("candidate:1 1 UDP 2122252543 192.168.1.10 11775 typ host", &ch) &&
				ch.cand_type == "host" && !ch.is_relay && ch.port == 11775 &&
			oh2_ares_signal_parse_ice_candidate("candidate:2 1 UDP 1686052607 203.0.113.5 54321 typ srflx", &cs) &&
				cs.cand_type == "srflx" && !cs.is_relay && cs.port == 54321 &&
			oh2_ares_signal_parse_ice_candidate("candidate:3 1 UDP 41885439 198.51.100.2 3478 typ relay", &cr) &&
				cr.cand_type == "relay" && cr.is_relay && cr.port == 3478;
		if (!ok_c)
		{
			port_log("ares-test: FAIL ICE candidate parser");
			return false;
		}

		oh2_ares_signal_session sess;
		oh2_ares_signal_init(&sess, "openh2-host-0001");
		oh2_ares_signal_envelope e_reg, e_off, e_ice, e_done, dec;
		e_reg.type = "registered";
		e_off.type = "offer";
		e_off.local_peer_id = "openh2-client-01";
		e_off.target_peer_id = "openh2-host-0001";
		e_off.sdp = "v=0";
		e_ice.type = "ice_candidate";
		e_ice.local_peer_id = "openh2-client-01";
		e_ice.target_peer_id = "openh2-host-0001";
		e_ice.ice = ch;
		e_ice.ice.mid = "0";
		e_done.type = "ice_gathering_complete";

		std::string reply_json;
		std::string enc_ice = oh2_ares_signal_encode_envelope(e_ice);
		bool ok_sm =
			oh2_ares_signal_decode_envelope(enc_ice, &dec) && dec.type == "ice_candidate" && dec.ice.port == 11775 &&
			oh2_ares_signal_on_envelope(&sess, e_reg) && sess.state == k_ares_sig_registered &&
			oh2_ares_signal_on_envelope(&sess, e_off, &reply_json) && sess.state == k_ares_sig_answered &&
				reply_json.find("\"answer\"") != std::string::npos &&
			oh2_ares_signal_on_envelope(&sess, dec) && sess.state == k_ares_sig_ice_gathering &&
				sess.remote_candidates.size() == 1 &&
			oh2_ares_signal_on_envelope(&sess, e_done) && sess.state == k_ares_sig_connected;
		if (!ok_sm)
		{
			port_log("ares-test: FAIL ICE signalling state machine");
			return false;
		}
	}

	if (!ares_url || !ares_url[0])
	{
		port_log("ares-test: PASS local_blf=PASS ws_rfc6455=PASS ice_signalling=PASS (no --ares-url specified)");
		return true;
	}

	std::string err;
	std::string ip;
	if (!oh2_ares_get_ip(ares_url, &ip, &err))
	{
		port_log("ares-test: FAIL GET /ip (%s)", err.c_str());
		return false;
	}

	/* 2. Two-peer RFC 6455 WebSocket signalling round-trip */
	oh2_ares_ws *ws_host = oh2_ares_ws_connect_and_register(ares_url, "openh2-host-0001", &err);
	if (!ws_host)
	{
		port_log("ares-test: FAIL WS host register (%s)", err.c_str());
		return false;
	}
	oh2_ares_ws *ws_cli = oh2_ares_ws_connect_and_register(ares_url, "openh2-client-01", &err);
	if (!ws_cli)
	{
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL WS client register (%s)", err.c_str());
		return false;
	}

	bool ws_ok = true;
	std::string msg;
	ws_ok = ws_ok && oh2_ares_ws_send_json(ws_cli,
		"{\"type\":\"offer\",\"target_peer_id\":\"openh2-host-0001\",\"target_peer_type\":\"title\",\"local_peer_id\":\"openh2-client-01\",\"sdp\":\"v=0\"}");
	ws_ok = ws_ok && oh2_ares_ws_recv_json(ws_host, &msg, 3000) && msg.find("\"offer\"") != std::string::npos && msg.find("v=0") != std::string::npos;
	ws_ok = ws_ok && oh2_ares_ws_send_json(ws_host,
		"{\"type\":\"answer\",\"target_peer_id\":\"openh2-client-01\",\"target_peer_type\":\"title\",\"sdp\":\"v=0-ans\"}");
	ws_ok = ws_ok && oh2_ares_ws_recv_json(ws_cli, &msg, 3000) && msg.find("\"answer\"") != std::string::npos && msg.find("v=0-ans") != std::string::npos;
	ws_ok = ws_ok && oh2_ares_ws_send_json(ws_host,
		"{\"type\":\"ice_candidate\",\"target_peer_id\":\"openh2-client-01\",\"target_peer_type\":\"title\",\"candidate\":\"candidate:1 1 UDP 1 127.0.0.1 11775 typ host\",\"mid\":\"0\"}");
	ws_ok = ws_ok && oh2_ares_ws_recv_json(ws_cli, &msg, 3000) && msg.find("\"ice_candidate\"") != std::string::npos;
	ws_ok = ws_ok && oh2_ares_ws_send_json(ws_host,
		"{\"type\":\"ice_gathering_complete\",\"target_peer_id\":\"openh2-client-01\",\"target_peer_type\":\"title\"}");
	ws_ok = ws_ok && oh2_ares_ws_recv_json(ws_cli, &msg, 3000) && msg.find("\"ice_gathering_complete\"") != std::string::npos;
	if (!ws_ok)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL WS signalling relay");
		return false;
	}

	/* 3. Session Create (xscc -> xscr) */
	uint64_t const test_xuid = 0x0009000012345678ULL;
	oh2_blf_xscc xscc = {};
	oh2_ares_encode_secure_address(&xscc.secure_address, ip.c_str(), 11775, "lockout", "slayer", "OpenH2 Test Session");
	xscc.flags = k_ares_flag_create_as_host | k_ares_flag_uses_presence | k_ares_flag_uses_stats | k_ares_flag_uses_matchmaking | k_ares_flag_multiplayer;
	xscc.max_public_slots = 16;
	xscc.max_private_slots = 0;
	xscc.user_xuid = test_xuid;
	xscc.host_ice_enabled = 1;
	_snprintf_s(xscc.host_peer_id, sizeof(xscc.host_peer_id), _TRUNCATE, "openh2-host-0001");

	oh2_blf_xscr xscr = {};
	if (!oh2_ares_session_create(ares_url, xscc, &xscr, &err) ||
		(xscr.description.id.data[0] & 0xF0) != 0x80 || xscr.nonce == 0)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/create (%s)", err.c_str());
		return false;
	}
	oh2_ares_session_id sid = xscr.description.id;

	/* 4. Session Modify (xscm) */
	oh2_blf_xscm xscm = {};
	xscm.identifier = sid;
	xscm.flags = xscc.flags;
	xscm.max_public_slots = 12;
	xscm.max_private_slots = 4;
	if (!oh2_ares_session_modify(ares_url, xscm, &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/modify (%s)", err.c_str());
		return false;
	}

	/* 5. Session Search (xssr) — heap allocated (ICE session created with host_ice_enabled=1) */
	std::unique_ptr<oh2_blf_xssr> xssr(new oh2_blf_xssr());
	if (!oh2_ares_session_search(ares_url, "ice", xssr.get(), &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/search (%s)", err.c_str());
		return false;
	}
	bool found = false;
	for (uint32_t i = 0; i < xssr->result_count && i < k_ares_max_search_results; i++)
	{
		if (memcmp(xssr->results[i].description.id.data, sid.data, 8) == 0)
		{
			found = true;
			break;
		}
	}
	if (!found)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/search did not return created session");
		return false;
	}

	/* 6. Session Get By ID (xsgi -> xsir) */
	oh2_blf_xsir xsir = {};
	if (!oh2_ares_session_get_by_id(ares_url, sid, &xsir, &err) ||
		memcmp(xsir.secure_address.data, xscc.secure_address.data, 320) != 0 ||
		memcmp(xsir.session_key.data, xscr.description.key.data, 16) != 0)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/get-by-id (%s)", err.c_str());
		return false;
	}

	/* 7. Session Migrate Host (xsmh -> xsmr) */
	oh2_blf_xsmh xsmh = {};
	xsmh.session_id = sid;
	oh2_ares_encode_secure_address(&xsmh.secure_address, ip.c_str(), 11776, "lockout", "slayer", "OpenH2 Migrated");
	xsmh.host_ice_enabled = 1;
	_snprintf_s(xsmh.host_peer_id, sizeof(xsmh.host_peer_id), _TRUNCATE, "openh2-host-0001");
	oh2_blf_xsmr xsmr = {};
	if (!oh2_ares_session_migrate_host(ares_url, xsmh, &xsmr, &err) ||
		memcmp(xsmr.description.host_address.data, xsmh.secure_address.data, 320) != 0 ||
		xsmr.nonce == 0)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/migrate-host (%s)", err.c_str());
		return false;
	}

	/* 8. Stats Write (xswq) — canonical global arbitrated (lb=1) property IDs */
	oh2_blf_xswq xswq = {};
	xswq.session_id = sid;
	xswq.xuid = test_xuid;
	xswq.write_count = 1;
	xswq.writes[0].leaderboard_id = 1;
	xswq.writes[0].property_count = 2;
	xswq.writes[0].properties[0].id = 16; /* experience_base (sum) */
	write_u64_data(&xswq.writes[0].properties[0].value, k_ares_data_integer, 15);
	xswq.writes[0].properties[1].id = 26; /* custom_games_completed (sum) */
	write_u64_data(&xswq.writes[0].properties[1].value, k_ares_data_integer, 1);
	if (!oh2_ares_stats_write(ares_url, xswq, &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL stats/write (%s)", err.c_str());
		return false;
	}

	/* 9. Session End (xsse) — triggers stat finalization */
	if (!oh2_ares_session_end(ares_url, sid, &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/end (%s)", err.c_str());
		return false;
	}

	/* 10. Stats Query (xsqq -> xsqr) — heap allocated */
	oh2_blf_xsqq xsqq = {};
	xsqq.xuid_count = 1;
	xsqq.xuids[0] = test_xuid;
	xsqq.spec_count = 1;
	xsqq.specs[0].view_id = 1;
	xsqq.specs[0].num_column_ids = 2;
	xsqq.specs[0].column_ids[0] = 4; /* experience_base */
	xsqq.specs[0].column_ids[1] = 2; /* custom_games_completed */
	std::unique_ptr<oh2_blf_xsqr> xsqr(new oh2_blf_xsqr());
	if (!oh2_ares_stats_query(ares_url, xsqq, xsqr.get(), &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL stats/query (%s)", err.c_str());
		return false;
	}
	uint64_t kills = 0;
	bool stats_ok = (xsqr->leaderboard_count >= 1 && xsqr->leaderboards[0].row_count >= 1 &&
		xsqr->leaderboards[0].rows[0].xuid == test_xuid &&
		xsqr->leaderboards[0].rows[0].stat_count >= 1 &&
		read_u64_data(xsqr->leaderboards[0].rows[0].stats[0].value, &kills) &&
		kills == 15);
	if (!stats_ok)
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL stats/query value check (lb=%u rows=%u kills=%llu)",
			xsqr->leaderboard_count, xsqr->leaderboards[0].row_count, (unsigned long long)kills);
		return false;
	}

	/* 11. Session Delete (xsdl) + confirm removed from search */
	if (!oh2_ares_session_delete(ares_url, sid, &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL session/delete (%s)", err.c_str());
		return false;
	}
	memset(xssr.get(), 0, sizeof(oh2_blf_xssr));
	if (!oh2_ares_session_search(ares_url, "ice", xssr.get(), &err))
	{
		oh2_ares_ws_close(ws_cli);
		oh2_ares_ws_close(ws_host);
		port_log("ares-test: FAIL post-delete session/search (%s)", err.c_str());
		return false;
	}
	for (uint32_t i = 0; i < xssr->result_count && i < k_ares_max_search_results; i++)
	{
		if (memcmp(xssr->results[i].description.id.data, sid.data, 8) == 0)
		{
			oh2_ares_ws_close(ws_cli);
			oh2_ares_ws_close(ws_host);
			port_log("ares-test: FAIL deleted session still present in search");
			return false;
		}
	}

	oh2_ares_ws_close(ws_cli);
	oh2_ares_ws_close(ws_host);

	port_log("ares-test: PASS ip='%s' sid='%s' kills=%llu http_endpoints=10 ws_signalling=PASS blf_tamper_rejected=PASS",
		ip.c_str(), oh2_ares_format_session_id(sid).c_str(), (unsigned long long)kills);
	return true;
}

/* ---------- dedicated host & client matchmaking lifecycle */

struct ares_host_state
{
	bool active;
	std::string base_url;
	std::string peer_id;
	oh2_ares_ws *ws;
	oh2_ares_session_id session_id;
	uint64_t xuid;
	int ws_signals_handled;
};

static ares_host_state g_ares_host;
static oh2_ares_ws *g_ares_client_ws = NULL;
static oh2_ares_signal_session g_ares_host_sig;
static oh2_ares_signal_session g_ares_client_sig;

void oh2_ares_get_runtime_summary(
	bool *out_ws_connected,
	char *out_peer_id, size_t peer_sz,
	char *out_session_id, size_t sid_sz,
	char *out_sig_state, size_t sig_sz,
	uint32_t *out_signals_handled)
{
	bool connected = (g_ares_host.ws != NULL) || (g_ares_client_ws != NULL);
	if (out_ws_connected) *out_ws_connected = connected;
	if (out_peer_id && peer_sz > 0)
	{
		char const *pid = g_ares_host.active ? g_ares_host.peer_id.c_str() :
			(g_ares_client_ws ? g_ares_client_ws->peer_id.c_str() : "-");
		_snprintf_s(out_peer_id, peer_sz, _TRUNCATE, "%s", pid);
	}
	if (out_session_id && sid_sz > 0)
	{
		if (g_ares_host.active)
		{
			_snprintf_s(out_session_id, sid_sz, _TRUNCATE, "%s", oh2_ares_format_session_id(g_ares_host.session_id).c_str());
		}
		else
		{
			_snprintf_s(out_session_id, sid_sz, _TRUNCATE, "-");
		}
	}
	if (out_sig_state && sig_sz > 0)
	{
		oh2_ares_signal_state st = g_ares_host.active ? g_ares_host_sig.state : g_ares_client_sig.state;
		_snprintf_s(out_sig_state, sig_sz, _TRUNCATE, "%s", oh2_ares_signal_state_name(st));
	}
	if (out_signals_handled)
	{
		*out_signals_handled = (uint32_t)g_ares_host.ws_signals_handled;
	}
}

bool oh2_ares_host_start(void)
{
	port_config const *cfg = port_get_config();
	if (!cfg || !cfg->ares_url[0]) return false;

	g_ares_host.base_url = cfg->ares_url;
	g_ares_host.xuid = cfg->ares_xuid ? cfg->ares_xuid : 0x0009000000000001ULL;
	g_ares_host.ws_signals_handled = 0;

	char peer_buf[128];
	if (cfg->ares_peer_id[0])
	{
		_snprintf_s(peer_buf, sizeof(peer_buf), _TRUNCATE, "%s", cfg->ares_peer_id);
	}
	else
	{
		_snprintf_s(peer_buf, sizeof(peer_buf), _TRUNCATE, "openh2-ded-%u", (unsigned)(cfg->listen_port ? cfg->listen_port : 11775));
	}
	g_ares_host.peer_id = peer_buf;

	std::string err;
	g_ares_host.ws = oh2_ares_ws_connect_and_register(cfg->ares_url, g_ares_host.peer_id.c_str(), &err);
	oh2_ares_signal_init(&g_ares_host_sig, g_ares_host.peer_id.c_str());
	if (g_ares_host.ws)
	{
		oh2_ares_signal_envelope reg_env;
		reg_env.type = "registered";
		oh2_ares_signal_on_envelope(&g_ares_host_sig, reg_env);
	}
	else
	{
		port_log("ares-host: WARNING WS register failed (%s), continuing direct-only", err.c_str());
	}

	std::string pub_ip;
	if (cfg->public_address[0])
	{
		pub_ip = cfg->public_address;
		size_t colon = pub_ip.rfind(':');
		if (colon != std::string::npos) pub_ip = pub_ip.substr(0, colon);
	}
	else if (!oh2_ares_get_ip(cfg->ares_url, &pub_ip, &err))
	{
		pub_ip = "127.0.0.1";
	}

	char const *effective_map = cfg->initial_map[0] ? cfg->initial_map : (cfg->current_map[0] ? cfg->current_map : "");
	uint16_t port = cfg->listen_port ? cfg->listen_port : 11775;
	oh2_blf_xscc xscc = {};
	oh2_ares_encode_secure_address(
		&xscc.secure_address,
		pub_ip.c_str(),
		port,
		effective_map,
		cfg->variant_name[0] ? cfg->variant_name : "slayer",
		cfg->server_name[0] ? cfg->server_name : "OpenH2 Dedicated Server");
#if !defined(OPENH2_UNIT_TEST)
	{
		extern bool oh2_native_session_get_info(uint8_t out_sid[8], uint8_t out_skey[16], uint16_t *out_game_port);
		uint8_t tu_sid[8] = {};
		uint8_t tu_key[16] = {};
		uint16_t tu_port = 0;
		if (oh2_native_session_get_info(tu_sid, tu_key, &tu_port) && tu_port != 0)
		{
			oh2_ares_encode_native_session_meta(&xscc.secure_address, tu_sid, tu_key, tu_port);
		}
	}
#endif
	xscc.flags = k_ares_flag_create_as_host | k_ares_flag_uses_presence | k_ares_flag_uses_stats | k_ares_flag_uses_matchmaking | k_ares_flag_multiplayer;
	xscc.max_public_slots = 16;
	xscc.max_private_slots = 0;
	xscc.user_xuid = g_ares_host.xuid;
	xscc.host_ice_enabled = g_ares_host.ws ? 1 : 0;
	_snprintf_s(xscc.host_peer_id, sizeof(xscc.host_peer_id), _TRUNCATE, "%s", g_ares_host.peer_id.c_str());

	oh2_blf_xscr xscr = {};
	if (!oh2_ares_session_create(cfg->ares_url, xscc, &xscr, &err))
	{
		port_log("ares-host: session/create FAILED (%s)", err.c_str());
		if (g_ares_host.ws) { oh2_ares_ws_close(g_ares_host.ws); g_ares_host.ws = NULL; }
		return false;
	}
	g_ares_host.session_id = xscr.description.id;
	g_ares_host.active = true;
	port_log("ares-host: session registered id=%s peer_id='%s' addr=%s:%u map='%s' variant='%s'",
		oh2_ares_format_session_id(g_ares_host.session_id).c_str(),
		g_ares_host.peer_id.c_str(),
		pub_ip.c_str(), (unsigned)port,
		effective_map,
		cfg->variant_name[0] ? cfg->variant_name : "slayer");
	return true;
}

void oh2_ares_host_tick(void)
{
	if (!g_ares_host.active || !g_ares_host.ws) return;
	for (int iter = 0; iter < 8; iter++)
	{
		std::string msg;
		if (!oh2_ares_ws_recv_json(g_ares_host.ws, &msg, 0)) break;
		oh2_ares_signal_envelope env;
		if (oh2_ares_signal_decode_envelope(msg, &env))
		{
			std::string reply;
			if (oh2_ares_signal_on_envelope(&g_ares_host_sig, env, &reply) && !reply.empty())
			{
				oh2_ares_ws_send_json(g_ares_host.ws, reply);
			}
			g_ares_host.ws_signals_handled++;
		}
	}
}

void oh2_ares_host_shutdown(void)
{
	if (!g_ares_host.active) return;
	std::string err;
	std::string sid_str = oh2_ares_format_session_id(g_ares_host.session_id);
	bool ended = oh2_ares_session_end(g_ares_host.base_url.c_str(), g_ares_host.session_id, &err);
	bool deleted = oh2_ares_session_delete(g_ares_host.base_url.c_str(), g_ares_host.session_id, &err);
	port_log("ares-host: shutdown sid=%s ended=%d deleted=%d ws_signals=%d",
		sid_str.c_str(), (int)ended, (int)deleted, g_ares_host.ws_signals_handled);
	if (g_ares_host.ws)
	{
		oh2_ares_ws_close(g_ares_host.ws);
		g_ares_host.ws = NULL;
	}
	g_ares_host.active = false;
}

bool oh2_ares_matchmake_join(port_config *cfg)
{
	if (!cfg || !cfg->ares_url[0]) return false;
	std::string err;
	char peer_buf[128];
	if (cfg->ares_peer_id[0])
	{
		_snprintf_s(peer_buf, sizeof(peer_buf), _TRUNCATE, "%s", cfg->ares_peer_id);
	}
	else
	{
		_snprintf_s(peer_buf, sizeof(peer_buf), _TRUNCATE, "openh2-cli-%u", (unsigned)(cfg->listen_port ? cfg->listen_port : 11790));
	}

	g_ares_client_ws = oh2_ares_ws_connect_and_register(cfg->ares_url, peer_buf, &err);
	if (g_ares_client_ws)
	{
		port_log("ares-client: WS registered peer_id='%s'", peer_buf);
	}
	else
	{
		port_log("ares-client: WARNING WS register failed (%s), continuing direct search", err.c_str());
	}

	std::unique_ptr<oh2_blf_xssr> xssr(new oh2_blf_xssr());
	if (!oh2_ares_session_search(cfg->ares_url, "direct", xssr.get(), &err))
	{
		port_log("ares-client: session/search FAILED (%s)", err.c_str());
		return false;
	}
	if (xssr->result_count == 0)
	{
		port_log("ares-client: no active matchmaking sessions found");
		return false;
	}

	int chosen = -1;
	for (uint32_t i = 0; i < xssr->result_count && i < k_ares_max_search_results; i++)
	{
		if (xssr->results[i].open_public_slots > 0)
		{
			chosen = (int)i;
			break;
		}
	}
	if (chosen < 0) chosen = 0;

	oh2_ares_session_id sid = xssr->results[chosen].description.id;
	oh2_blf_xsir xsir = {};
	if (!oh2_ares_session_get_by_id(cfg->ares_url, sid, &xsir, &err))
	{
		port_log("ares-client: session/get-by-id FAILED (%s)", err.c_str());
		return false;
	}

	/* Query player stats from Ares Live */
	uint64_t xuid = cfg->ares_xuid ? cfg->ares_xuid : 0x0009000000000002ULL;
	oh2_blf_xsqq xsqq = {};
	xsqq.xuid_count = 1;
	xsqq.xuids[0] = xuid;
	xsqq.spec_count = 1;
	xsqq.specs[0].view_id = 1;
	std::unique_ptr<oh2_blf_xsqr> xsqr(new oh2_blf_xsqr());
	bool stats_queried = oh2_ares_stats_query(cfg->ares_url, xsqq, xsqr.get(), &err);

	std::string host_ip, map_name, variant_name, server_name;
	uint16_t host_port = 0;
	if (!oh2_ares_decode_secure_address(xsir.secure_address, &host_ip, &host_port, &map_name, &variant_name, &server_name) || host_port == 0)
	{
		port_log("ares-client: failed to decode host address from xsir");
		return false;
	}

	_snprintf_s(cfg->connect_address, sizeof(cfg->connect_address), _TRUNCATE, "%s:%u", host_ip.c_str(), (unsigned)host_port);
#if !defined(OPENH2_UNIT_TEST)
	oh2_udp_hole_punch_burst(host_ip.c_str(), host_port, cfg->listen_port, 3);
#endif
	port_log("ares-client: matched session=%s host=%s map='%s' variant='%s' name='%s' stats_queried=%d",
		oh2_ares_format_session_id(sid).c_str(),
		cfg->connect_address,
		map_name.c_str(), variant_name.c_str(), server_name.c_str(),
		(int)stats_queried);
	return true;
}

bool oh2_ares_join_session_by_id(port_config *cfg, char const *session_id_hex, std::string *out_err)
{
	if (!cfg || !cfg->ares_url[0])
	{
		set_err(out_err, "BlamLive URL is not configured");
		return false;
	}
	if (!oh2_ares_is_valid_session_id_hex(session_id_hex))
	{
		set_err(out_err, "Invalid session_id (expected 16 hex chars)");
		return false;
	}
	oh2_ares_session_id sid = {};
	for (int i = 0; i < 8; i++)
	{
		unsigned int byte_val = 0;
		if (sscanf_s(session_id_hex + i * 2, "%2x", &byte_val) != 1)
		{
			set_err(out_err, "Invalid session_id hex byte");
			return false;
		}
		sid.data[i] = (uint8_t)byte_val;
	}
	oh2_blf_xsir xsir = {};
	if (!oh2_ares_session_get_by_id(cfg->ares_url, sid, &xsir, out_err))
	{
		return false;
	}
	std::string host_ip, map_name, variant_name, server_name;
	uint16_t host_port = 0;
	if (!oh2_ares_decode_secure_address(xsir.secure_address, &host_ip, &host_port, &map_name, &variant_name, &server_name) || host_port == 0)
	{
		set_err(out_err, "Failed to decode host address from xsir");
		return false;
	}
	_snprintf_s(cfg->connect_address, sizeof(cfg->connect_address), _TRUNCATE, "%s:%u", host_ip.c_str(), (unsigned)host_port);
#if !defined(OPENH2_UNIT_TEST)
	oh2_udp_hole_punch_burst(host_ip.c_str(), host_port, cfg->listen_port, 3);
#endif
	port_log("ares-client: joining session=%s host=%s map='%s' variant='%s' name='%s'",
		oh2_ares_format_session_id(sid).c_str(),
		cfg->connect_address,
		map_name.c_str(), variant_name.c_str(), server_name.c_str());
	return true;
}

void oh2_ares_client_shutdown(void)
{
	if (g_ares_client_ws)
	{
		oh2_ares_ws_close(g_ares_client_ws);
		g_ares_client_ws = NULL;
	}
}
