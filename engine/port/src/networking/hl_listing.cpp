#include "master_browser.h"
#include "ed25519.h"

#include <string.h>
#include <string>
#include <vector>

namespace {

static std::string sanitize_ascii_hl(char const *src, size_t max_len)
{
	std::string out;
	if (!src) return out;
	for (size_t i = 0; i < max_len && src[i]; i++)
	{
		unsigned char c = (unsigned char)src[i];
		out.push_back((c >= 32 && c < 127) ? (char)c : ' ');
	}
	return out;
}

static void put_be16_hl(std::vector<uint8_t> &v, uint16_t x)
{
	v.push_back((uint8_t)((x >> 8) & 0xFF));
	v.push_back((uint8_t)(x & 0xFF));
}

static void put_be32_hl(std::vector<uint8_t> &v, uint32_t x)
{
	v.push_back((uint8_t)((x >> 24) & 0xFF));
	v.push_back((uint8_t)((x >> 16) & 0xFF));
	v.push_back((uint8_t)((x >> 8) & 0xFF));
	v.push_back((uint8_t)(x & 0xFF));
}

static uint16_t get_be16_hl(uint8_t const *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32_hl(uint8_t const *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

} // namespace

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
	uint8_t kind)
{
	std::vector<uint8_t> out;
	out.reserve(256);
	out.push_back('H');
	out.push_back('L');
	out.push_back(1);
	put_be16_hl(out, network_version);
	out.push_back(flags);
	put_be32_hl(out, sequence);
	put_be32_hl(out, unix_time);

	uint8_t pub[32];
	oh2_ed25519_public_key(host_seed32, pub);
	out.insert(out.end(), pub, pub + 32);

	if (flags & k_listing_flag_password)
	{
		out.insert(out.end(), 56, 0);
	}
	else
	{
		if (token16) out.insert(out.end(), token16, token16 + 16);
		else out.insert(out.end(), 16, 0);
	}

	out.push_back(players);
	out.push_back(max_players);
	out.push_back(engine);

	std::string s_name = sanitize_ascii_hl(name, 32);
	std::string s_map = sanitize_ascii_hl(map, 32);
	std::string s_gt = sanitize_ascii_hl(gametype, 24);
	out.push_back((uint8_t)s_name.size());
	out.insert(out.end(), s_name.begin(), s_name.end());
	out.push_back((uint8_t)s_map.size());
	out.insert(out.end(), s_map.begin(), s_map.end());
	out.push_back((uint8_t)s_gt.size());
	out.insert(out.end(), s_gt.begin(), s_gt.end());

	uint8_t stamp[8] = {};
	stamp[0] = kind;
	out.insert(out.end(), stamp, stamp + 8);

	static char const k_label[] = "hceu-lobby-1";
	std::vector<uint8_t> msg;
	msg.reserve(sizeof(k_label) - 1 + out.size());
	msg.insert(msg.end(), k_label, k_label + sizeof(k_label) - 1);
	msg.insert(msg.end(), out.begin(), out.end());
	uint8_t sig[64];
	oh2_ed25519_sign(host_seed32, msg.data(), msg.size(), sig);
	out.insert(out.end(), sig, sig + 64);
	return out;
}

bool oh2_listing_parse_and_verify(uint8_t const *bytes, size_t len, oh2_listing_info *out)
{
	if (!bytes || len < 138 || bytes[0] != 'H' || bytes[1] != 'L' || bytes[2] != 1) return false;
	oh2_listing_info info = {};
	size_t off = 3;
	info.network_version = get_be16_hl(bytes + off); off += 2;
	info.flags = bytes[off++];
	info.sequence = get_be32_hl(bytes + off); off += 4;
	info.unix_time = get_be32_hl(bytes + off); off += 4;
	memcpy(info.host_pub, bytes + off, 32); off += 32;
	if (oh2_ed25519_is_small_order(info.host_pub)) return false;

	if (info.flags & k_listing_flag_password)
	{
		if (off + 56 + 3 > len) return false;
		off += 56;
	}
	else
	{
		if (off + 16 + 3 > len) return false;
		memcpy(info.token, bytes + off, 16); off += 16;
	}

	info.players = bytes[off++];
	info.max_players = bytes[off++];
	info.engine = bytes[off++];

	auto read_lstr = [&](size_t max_l, std::string &dst) -> bool
	{
		if (off >= len) return false;
		size_t sl = bytes[off++];
		if (sl > max_l || sl > len - off) return false;
		if (memchr(bytes + off, '\0', sl) != NULL) return false;
		dst = sanitize_ascii_hl((char const *)(bytes + off), sl);
		off += sl;
		return true;
	};
	if (!read_lstr(32, info.name)) return false;
	if (!read_lstr(32, info.map)) return false;
	if (!read_lstr(24, info.gametype)) return false;

	if (off + 8 + 64 != len) return false;
	info.kind = bytes[off];
	off += 8;
	size_t signed_len = off;
	uint8_t const *sig = bytes + off;

	static char const k_label[] = "hceu-lobby-1";
	std::vector<uint8_t> msg;
	msg.reserve(sizeof(k_label) - 1 + signed_len);
	msg.insert(msg.end(), k_label, k_label + sizeof(k_label) - 1);
	msg.insert(msg.end(), bytes, bytes + signed_len);
	if (!oh2_ed25519_verify(info.host_pub, msg.data(), msg.size(), sig)) return false;

	info.is_dedicated = (info.flags & k_listing_flag_dedicated) != 0;
	if (out) *out = std::move(info);
	return true;
}
