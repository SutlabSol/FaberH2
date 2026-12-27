#include "ed25519.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" BOOLEAN WINAPI SystemFunction036(PVOID RandomBuffer, ULONG RandomBufferLength);

/* ---------- Randomness & Encodings */

bool oh2_random_bytes(uint8_t *out, size_t len)
{
	if (!out || len == 0) return true;
	if (SystemFunction036(out, (ULONG)len)) return true;
	uint32_t s = (uint32_t)GetTickCount() ^ (uint32_t)GetCurrentProcessId() ^ 0xA5A55A5Au;
	for (size_t i = 0; i < len; i++)
	{
		s = s * 1664525u + 1013904223u;
		out[i] = (uint8_t)(s >> 24);
	}
	return false;
}

std::string oh2_hex_encode(uint8_t const *data, size_t len)
{
	static char const k_hex[] = "0123456789abcdef";
	std::string out;
	out.resize(len * 2);
	for (size_t i = 0; i < len; i++)
	{
		out[i * 2 + 0] = k_hex[(data[i] >> 4) & 0x0F];
		out[i * 2 + 1] = k_hex[data[i] & 0x0F];
	}
	return out;
}

static int hex_nibble(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

bool oh2_hex_decode(std::string const &hex, uint8_t *out, size_t expected_len)
{
	if (hex.size() != expected_len * 2 || !out) return false;
	for (size_t i = 0; i < expected_len; i++)
	{
		int hi = hex_nibble(hex[i * 2 + 0]);
		int lo = hex_nibble(hex[i * 2 + 1]);
		if (hi < 0 || lo < 0) return false;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return true;
}

std::string oh2_base64_encode(uint8_t const *data, size_t len)
{
	static char const k_tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve(((len + 2) / 3) * 4);
	size_t i = 0;
	while (i + 3 <= len)
	{
		uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | (uint32_t)data[i + 2];
		out.push_back(k_tbl[(v >> 18) & 63]);
		out.push_back(k_tbl[(v >> 12) & 63]);
		out.push_back(k_tbl[(v >> 6) & 63]);
		out.push_back(k_tbl[v & 63]);
		i += 3;
	}
	if (i + 1 == len)
	{
		uint32_t v = (uint32_t)data[i] << 16;
		out.push_back(k_tbl[(v >> 18) & 63]);
		out.push_back(k_tbl[(v >> 12) & 63]);
		out.push_back('=');
		out.push_back('=');
	}
	else if (i + 2 == len)
	{
		uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8);
		out.push_back(k_tbl[(v >> 18) & 63]);
		out.push_back(k_tbl[(v >> 12) & 63]);
		out.push_back(k_tbl[(v >> 6) & 63]);
		out.push_back('=');
	}
	return out;
}

static int b64_val(unsigned char c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
	if (c >= '0' && c <= '9') return 52 + (c - '0');
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

bool oh2_base64_decode(std::string const &b64, std::vector<uint8_t> &out)
{
	out.clear();
	uint32_t buf = 0;
	int bits = 0;
	bool saw_pad = false;
	for (size_t i = 0; i < b64.size(); i++)
	{
		unsigned char c = (unsigned char)b64[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=')
		{
			saw_pad = true;
			continue;
		}
		if (saw_pad) return false;
		int v = b64_val(c);
		if (v < 0) return false;
		buf = (buf << 6) | (uint32_t)v;
		bits += 6;
		if (bits >= 8)
		{
			bits -= 8;
			out.push_back((uint8_t)((buf >> bits) & 0xFF));
		}
	}
	return true;
}

/* ---------- SHA-256 (FIPS 180-4) */

static inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static uint32_t const k_sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void sha256_compress(uint32_t state[8], uint8_t const block[64])
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++)
	{
		w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
			   ((uint32_t)block[i * 4 + 1] << 16) |
			   ((uint32_t)block[i * 4 + 2] << 8) |
			   ((uint32_t)block[i * 4 + 3]);
	}
	for (int i = 16; i < 64; i++)
	{
		uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
	for (int i = 0; i < 64; i++)
	{
		uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = h + S1 + ch + k_sha256_k[i] + w[i];
		uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	state[0] += a; state[1] += b; state[2] += c; state[3] += d;
	state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void oh2_sha256(void const *data, size_t len, uint8_t out32[32])
{
	uint32_t state[8] = {
		0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
		0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
	};
	uint8_t const *p = (uint8_t const *)data;
	size_t rem = len;
	while (rem >= 64)
	{
		sha256_compress(state, p);
		p += 64;
		rem -= 64;
	}
	uint8_t tail[128] = {};
	if (rem > 0) memcpy(tail, p, rem);
	tail[rem] = 0x80;
	size_t pad_len = (rem < 56) ? 64 : 128;
	uint64_t bit_len = (uint64_t)len * 8u;
	for (int i = 0; i < 8; i++) tail[pad_len - 1 - i] = (uint8_t)(bit_len >> (i * 8));
	sha256_compress(state, tail);
	if (pad_len == 128) sha256_compress(state, tail + 64);
	for (int i = 0; i < 8; i++)
	{
		out32[i * 4 + 0] = (uint8_t)(state[i] >> 24);
		out32[i * 4 + 1] = (uint8_t)(state[i] >> 16);
		out32[i * 4 + 2] = (uint8_t)(state[i] >> 8);
		out32[i * 4 + 3] = (uint8_t)(state[i]);
	}
}

/* ---------- SHA-512 (FIPS 180-4) */

static inline uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static uint64_t const k_sha512_k[80] = {
	0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
	0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
	0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
	0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
	0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
	0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
	0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
	0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
	0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
	0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
	0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
	0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
	0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
	0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
	0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
	0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
	0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
	0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
	0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
	0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sha512_compress(uint64_t state[8], uint8_t const block[128])
{
	uint64_t w[80];
	for (int i = 0; i < 16; i++)
	{
		uint64_t v = 0;
		for (int b = 0; b < 8; b++) v = (v << 8) | block[i * 8 + b];
		w[i] = v;
	}
	for (int i = 16; i < 80; i++)
	{
		uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
		uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
	uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
	for (int i = 0; i < 80; i++)
	{
		uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
		uint64_t ch = (e & f) ^ ((~e) & g);
		uint64_t t1 = h + S1 + ch + k_sha512_k[i] + w[i];
		uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
		uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint64_t t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	state[0] += a; state[1] += b; state[2] += c; state[3] += d;
	state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void oh2_sha512(void const *data, size_t len, uint8_t out64[64])
{
	uint64_t state[8] = {
		0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
		0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
	};
	uint8_t const *p = (uint8_t const *)data;
	size_t rem = len;
	while (rem >= 128)
	{
		sha512_compress(state, p);
		p += 128;
		rem -= 128;
	}
	uint8_t tail[256] = {};
	if (rem > 0) memcpy(tail, p, rem);
	tail[rem] = 0x80;
	size_t pad_len = (rem < 112) ? 128 : 256;
	uint64_t bit_len = (uint64_t)len * 8u;
	for (int i = 0; i < 8; i++) tail[pad_len - 1 - i] = (uint8_t)(bit_len >> (i * 8));
	sha512_compress(state, tail);
	if (pad_len == 256) sha512_compress(state, tail + 128);
	for (int i = 0; i < 8; i++)
	{
		for (int b = 0; b < 8; b++)
		{
			out64[i * 8 + b] = (uint8_t)(state[i] >> ((7 - b) * 8));
		}
	}
}

/* ---------- Ed25519 (RFC 8032, compact 16-limb GF(2^255-19) arithmetic) */

typedef int64_t gf[16];

static gf const k_gf0 = { 0 };
static gf const k_gf1 = { 1 };
static gf const k_D = {
	0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
	0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203
};
static gf const k_D2 = {
	0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
	0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406
};
static gf const k_X = {
	0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
	0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169
};
static gf const k_Y = {
	0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
	0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666
};
static gf const k_I = {
	0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
	0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83
};

static uint64_t const k_L[32] = {
	0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
	0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
};

static void gf_set(gf r, gf const a)
{
	for (int i = 0; i < 16; i++) r[i] = a[i];
}

static void gf_car(gf o)
{
	for (int i = 0; i < 16; i++)
	{
		o[i] += (1LL << 16);
		int64_t c = o[i] >> 16;
		o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
		o[i] -= c << 16;
	}
}

static void gf_sel(gf p, gf q, int b)
{
	int64_t c = ~(int64_t)(b - 1);
	for (int i = 0; i < 16; i++)
	{
		int64_t t = c & (p[i] ^ q[i]);
		p[i] ^= t;
		q[i] ^= t;
	}
}

static void gf_pack(uint8_t o[32], gf const n)
{
	gf m, t;
	gf_set(t, n);
	gf_car(t);
	gf_car(t);
	gf_car(t);
	for (int j = 0; j < 2; j++)
	{
		m[0] = t[0] - 0xffed;
		for (int i = 1; i < 15; i++)
		{
			m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
			m[i - 1] &= 0xffff;
		}
		m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
		int b = (int)((m[15] >> 16) & 1);
		m[14] &= 0xffff;
		gf_sel(t, m, 1 - b);
	}
	for (int i = 0; i < 16; i++)
	{
		o[2 * i] = (uint8_t)(t[i] & 0xff);
		o[2 * i + 1] = (uint8_t)(t[i] >> 8);
	}
}

static void gf_unpack(gf o, uint8_t const n[32])
{
	for (int i = 0; i < 16; i++) o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
	o[15] &= 0x7fff;
}

static int gf_neq(gf const a, gf const b)
{
	uint8_t c[32], d[32];
	gf_pack(c, a);
	gf_pack(d, b);
	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) diff |= (uint8_t)(c[i] ^ d[i]);
	return diff != 0;
}

static int gf_par(gf const a)
{
	uint8_t d[32];
	gf_pack(d, a);
	return d[0] & 1;
}

static void gf_add(gf o, gf const a, gf const b)
{
	for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void gf_sub(gf o, gf const a, gf const b)
{
	for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void gf_mul(gf o, gf const a, gf const b)
{
	int64_t t[31] = {};
	for (int i = 0; i < 16; i++)
		for (int j = 0; j < 16; j++)
			t[i + j] += a[i] * b[j];
	for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
	for (int i = 0; i < 16; i++) o[i] = t[i];
	gf_car(o);
	gf_car(o);
}

static void gf_sqr(gf o, gf const a)
{
	gf_mul(o, a, a);
}

static void gf_inv(gf o, gf const a)
{
	gf c;
	gf_set(c, a);
	for (int i = 253; i >= 0; i--)
	{
		gf_sqr(c, c);
		if (i != 2 && i != 4) gf_mul(c, c, a);
	}
	gf_set(o, c);
}

static void gf_pow2523(gf o, gf const i_in)
{
	gf c;
	gf_set(c, i_in);
	for (int i = 250; i >= 0; i--)
	{
		gf_sqr(c, c);
		if (i != 1) gf_mul(c, c, i_in);
	}
	gf_set(o, c);
}

static void ed_add(gf p[4], gf q[4])
{
	gf a, b, c, d, t, e, f, g, h;
	gf_sub(a, p[1], p[0]);
	gf_sub(t, q[1], q[0]);
	gf_mul(a, a, t);
	gf_add(b, p[0], p[1]);
	gf_add(t, q[0], q[1]);
	gf_mul(b, b, t);
	gf_mul(c, p[3], q[3]);
	gf_mul(c, c, k_D2);
	gf_mul(d, p[2], q[2]);
	gf_add(d, d, d);
	gf_sub(e, b, a);
	gf_sub(f, d, c);
	gf_add(g, d, c);
	gf_add(h, b, a);
	gf_mul(p[0], e, f);
	gf_mul(p[1], h, g);
	gf_mul(p[2], g, f);
	gf_mul(p[3], e, h);
}

static void ed_cswap(gf p[4], gf q[4], uint8_t b)
{
	for (int i = 0; i < 4; i++) gf_sel(p[i], q[i], b);
}

static void ed_pack(uint8_t r[32], gf p[4])
{
	gf tx, ty, zi;
	gf_inv(zi, p[2]);
	gf_mul(tx, p[0], zi);
	gf_mul(ty, p[1], zi);
	gf_pack(r, ty);
	r[31] ^= (uint8_t)(gf_par(tx) << 7);
}

static void ed_scalarmult(gf p[4], gf q[4], uint8_t const s[32])
{
	gf_set(p[0], k_gf0);
	gf_set(p[1], k_gf1);
	gf_set(p[2], k_gf1);
	gf_set(p[3], k_gf0);
	for (int i = 255; i >= 0; i--)
	{
		uint8_t b = (s[i / 8] >> (i & 7)) & 1;
		ed_cswap(p, q, b);
		ed_add(q, p);
		ed_add(p, p);
		ed_cswap(p, q, b);
	}
}

static void ed_scalarbase(gf p[4], uint8_t const s[32])
{
	gf q[4];
	gf_set(q[0], k_X);
	gf_set(q[1], k_Y);
	gf_set(q[2], k_gf1);
	gf_mul(q[3], k_X, k_Y);
	ed_scalarmult(p, q, s);
}

static int ed_unpackneg(gf r[4], uint8_t const p[32])
{
	gf t, chk, num, den, den2, den4, den6;
	gf_set(r[2], k_gf1);
	gf_unpack(r[1], p);
	gf_sqr(num, r[1]);
	gf_mul(den, num, k_D);
	gf_sub(num, num, r[2]);
	gf_add(den, r[2], den);
	gf_sqr(den2, den);
	gf_sqr(den4, den2);
	gf_mul(den6, den4, den2);
	gf_mul(t, den6, num);
	gf_mul(t, t, den);
	gf_pow2523(t, t);
	gf_mul(t, t, num);
	gf_mul(t, t, den);
	gf_mul(t, t, den);
	gf_mul(r[0], t, den);
	gf_sqr(chk, r[0]);
	gf_mul(chk, chk, den);
	if (gf_neq(chk, num)) gf_mul(r[0], r[0], k_I);
	gf_sqr(chk, r[0]);
	gf_mul(chk, chk, den);
	if (gf_neq(chk, num)) return -1;
	if (gf_par(r[0]) == (p[31] >> 7)) gf_sub(r[0], k_gf0, r[0]);
	gf_mul(r[3], r[0], r[1]);
	return 0;
}

static void modL(uint8_t r[32], int64_t x[64])
{
	for (int i = 63; i >= 32; i--)
	{
		int64_t carry = 0;
		int j = i - 32;
		int k = i - 12;
		for (; j < k; j++)
		{
			x[j] += carry - 16 * x[i] * (int64_t)k_L[j - (i - 32)];
			carry = (x[j] + 128) >> 8;
			x[j] -= carry * 256;
		}
		x[j] += carry;
		x[i] = 0;
	}
	int64_t carry = 0;
	for (int j = 0; j < 32; j++)
	{
		x[j] += carry - (x[31] >> 4) * (int64_t)k_L[j];
		carry = x[j] >> 8;
		x[j] &= 255;
	}
	for (int j = 0; j < 32; j++) x[j] -= carry * (int64_t)k_L[j];
	for (int i = 0; i < 32; i++)
	{
		x[i + 1] += x[i] >> 8;
		r[i] = (uint8_t)(x[i] & 255);
	}
}

static void reduce64(uint8_t r[64])
{
	int64_t x[64];
	for (int i = 0; i < 64; i++) x[i] = (int64_t)r[i];
	for (int i = 0; i < 64; i++) r[i] = 0;
	modL(r, x);
}

static bool scalar_lt_L(uint8_t const s[32])
{
	for (int i = 31; i >= 0; i--)
	{
		if (s[i] < (uint8_t)k_L[i]) return true;
		if (s[i] > (uint8_t)k_L[i]) return false;
	}
	return false;
}

void oh2_ed25519_public_key(uint8_t const seed32[32], uint8_t out_pub32[32])
{
	uint8_t d[64];
	oh2_sha512(seed32, 32, d);
	d[0] &= 248;
	d[31] &= 127;
	d[31] |= 64;
	gf p[4];
	ed_scalarbase(p, d);
	ed_pack(out_pub32, p);
}

void oh2_ed25519_sign(uint8_t const seed32[32], void const *msg, size_t msg_len, uint8_t out_sig64[64])
{
	uint8_t d[64], pub[32], r[64], hram[64];
	oh2_sha512(seed32, 32, d);
	d[0] &= 248;
	d[31] &= 127;
	d[31] |= 64;

	gf p[4];
	ed_scalarbase(p, d);
	ed_pack(pub, p);

	/* r = H(prefix || msg) mod L */
	std::vector<uint8_t> buf(32 + msg_len);
	memcpy(buf.data(), d + 32, 32);
	if (msg_len > 0) memcpy(buf.data() + 32, msg, msg_len);
	oh2_sha512(buf.data(), buf.size(), r);
	reduce64(r);

	/* R = rB */
	ed_scalarbase(p, r);
	ed_pack(out_sig64, p);

	/* k = H(R || A || msg) mod L */
	std::vector<uint8_t> buf2(64 + msg_len);
	memcpy(buf2.data(), out_sig64, 32);
	memcpy(buf2.data() + 32, pub, 32);
	if (msg_len > 0) memcpy(buf2.data() + 64, msg, msg_len);
	oh2_sha512(buf2.data(), buf2.size(), hram);
	reduce64(hram);

	/* S = (r + k*a) mod L */
	int64_t x[64] = {};
	for (int i = 0; i < 32; i++) x[i] = (int64_t)r[i];
	for (int i = 0; i < 32; i++)
		for (int j = 0; j < 32; j++)
			x[i + j] += (int64_t)hram[i] * (int64_t)d[j];
	modL(out_sig64 + 32, x);
}

bool oh2_ed25519_verify(uint8_t const pub32[32], void const *msg, size_t msg_len, uint8_t const sig64[64])
{
	if (!pub32 || !sig64) return false;
	if (!scalar_lt_L(sig64 + 32)) return false;

	gf q[4], p[4];
	if (ed_unpackneg(q, pub32) != 0) return false;

	std::vector<uint8_t> buf(64 + msg_len);
	memcpy(buf.data(), sig64, 32);
	memcpy(buf.data() + 32, pub32, 32);
	if (msg_len > 0) memcpy(buf.data() + 64, msg, msg_len);
	uint8_t h[64];
	oh2_sha512(buf.data(), buf.size(), h);
	reduce64(h);

	ed_scalarmult(p, q, h);
	ed_scalarbase(q, sig64 + 32);
	ed_add(p, q);

	uint8_t t[32];
	ed_pack(t, p);
	uint8_t diff = 0;
	for (int i = 0; i < 32; i++) diff |= (uint8_t)(sig64[i] ^ t[i]);
	return diff == 0;
}

bool oh2_ed25519_is_small_order(uint8_t const pub32[32])
{
	static uint8_t const k_small[8][32] = {
		{ 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
		{ 0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
		{ 0x26,0xe8,0x95,0x8f,0xc2,0xb2,0x27,0xb0,0x45,0xc3,0xf4,0x89,0xf2,0xef,0x98,0xf0,0xd5,0xdf,0xac,0x05,0xd3,0xc6,0x33,0x39,0xb1,0x38,0x02,0x88,0x6d,0x53,0xfc,0x05 },
		{ 0xc7,0x17,0x6a,0x70,0x3d,0x4d,0xd8,0x4f,0xba,0x3c,0x0b,0x76,0x0d,0x10,0x67,0x0f,0x2a,0x20,0x53,0xfa,0x2c,0x39,0xcc,0xc6,0x4e,0xc7,0xfd,0x77,0x92,0xac,0x03,0x7a },
		{ 0xec,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
		{ 0xed,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
		{ 0xee,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
		{ 0xc7,0x17,0x6a,0x70,0x3d,0x4d,0xd8,0x4f,0xba,0x3c,0x0b,0x76,0x0d,0x10,0x67,0x0f,0x2a,0x20,0x53,0xfa,0x2c,0x39,0xcc,0xc6,0x4e,0xc7,0xfd,0x77,0x92,0xac,0x03,0xfa }
	};
	for (int i = 0; i < 8; i++)
	{
		if (memcmp(pub32, k_small[i], 32) == 0) return true;
	}
	return false;
}

void oh2_ed25519_key_id_bytes(uint8_t const pub32[32], uint8_t out8[8])
{
	uint8_t digest[32];
	oh2_sha256(pub32, 32, digest);
	memcpy(out8, digest, 8);
}

void oh2_ed25519_key_id(uint8_t const pub32[32], char out_hex17[17])
{
	uint8_t id8[8];
	oh2_ed25519_key_id_bytes(pub32, id8);
	std::string h = oh2_hex_encode(id8, 8);
	memcpy(out_hex17, h.c_str(), 17);
}

void oh2_ed25519_server_id(char const *key_id_hex, char const *instance, char out_hex17[17])
{
	std::string combined = std::string(key_id_hex ? key_id_hex : "") + std::string(instance ? instance : "");
	uint8_t digest[32];
	oh2_sha256(combined.data(), combined.size(), digest);
	std::string h = oh2_hex_encode(digest, 8);
	memcpy(out_hex17, h.c_str(), 17);
}

bool oh2_ed25519_selftest(void)
{
	/* 1. SHA-256("abc") */
	uint8_t s256[32];
	oh2_sha256("abc", 3, s256);
	if (oh2_hex_encode(s256, 32) != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
		return false;

	/* 2. SHA-512("abc") */
	uint8_t s512[64];
	oh2_sha512("abc", 3, s512);
	if (oh2_hex_encode(s512, 64) !=
		"ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
		"2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f")
		return false;

	/* 3. RFC 8032 Section 7.1 TEST 1 (empty message) */
	uint8_t seed1[32], pub1[32], sig1[64];
	oh2_hex_decode("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed1, 32);
	oh2_ed25519_public_key(seed1, pub1);
	if (oh2_hex_encode(pub1, 32) != "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")
		return false;
	oh2_ed25519_sign(seed1, "", 0, sig1);
	if (oh2_hex_encode(sig1, 64) !=
		"e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
		"5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b")
		return false;
	if (!oh2_ed25519_verify(pub1, "", 0, sig1)) return false;

	/* Tampered signature rejection */
	sig1[0] ^= 0x01;
	if (oh2_ed25519_verify(pub1, "", 0, sig1)) return false;
	sig1[0] ^= 0x01;

	/* 4. RFC 8032 Section 7.1 TEST 2 (message = 0x72) */
	uint8_t seed2[32], pub2[32], sig2[64];
	uint8_t const msg2[1] = { 0x72 };
	oh2_hex_decode("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", seed2, 32);
	oh2_ed25519_public_key(seed2, pub2);
	if (oh2_hex_encode(pub2, 32) != "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c")
		return false;
	oh2_ed25519_sign(seed2, msg2, 1, sig2);
	if (oh2_hex_encode(sig2, 64) !=
		"92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
		"085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00")
		return false;
	if (!oh2_ed25519_verify(pub2, msg2, 1, sig2)) return false;

	/* 5. Small-order key rejection */
	uint8_t zero_key[32] = {};
	if (!oh2_ed25519_is_small_order(zero_key)) return false;
	if (oh2_ed25519_is_small_order(pub1)) return false;

	/* 6. Base64 round-trip */
	std::string b64 = oh2_base64_encode(sig2, 64);
	std::vector<uint8_t> dec;
	if (!oh2_base64_decode(b64, dec) || dec.size() != 64 || memcmp(dec.data(), sig2, 64) != 0)
		return false;

	return true;
}
