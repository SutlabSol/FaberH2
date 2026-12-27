#ifndef __OPENH2_ED25519_H__
#define __OPENH2_ED25519_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

void oh2_sha256(void const *data, size_t len, uint8_t out32[32]);
void oh2_sha512(void const *data, size_t len, uint8_t out64[64]);
bool oh2_random_bytes(uint8_t *out, size_t len);

std::string oh2_hex_encode(uint8_t const *data, size_t len);
bool oh2_hex_decode(std::string const &hex, uint8_t *out, size_t expected_len);

std::string oh2_base64_encode(uint8_t const *data, size_t len);
bool oh2_base64_decode(std::string const &b64, std::vector<uint8_t> &out);

void oh2_ed25519_public_key(uint8_t const seed32[32], uint8_t out_pub32[32]);
void oh2_ed25519_sign(uint8_t const seed32[32], void const *msg, size_t msg_len, uint8_t out_sig64[64]);
bool oh2_ed25519_verify(uint8_t const pub32[32], void const *msg, size_t msg_len, uint8_t const sig64[64]);
bool oh2_ed25519_is_small_order(uint8_t const pub32[32]);

/* First 8 bytes of SHA-256(pub32) as 16 lowercase hex chars (out must be >= 17 bytes). */
void oh2_ed25519_key_id(uint8_t const pub32[32], char out_hex17[17]);
void oh2_ed25519_key_id_bytes(uint8_t const pub32[32], uint8_t out8[8]);

/* First 8 bytes of SHA-256(key_id_hex + instance) as 16 lowercase hex chars. */
void oh2_ed25519_server_id(char const *key_id_hex, char const *instance, char out_hex17[17]);

/* Runs FIPS 180-4 SHA-256/512 and RFC 8032 Ed25519 known-answer self-tests. */
bool oh2_ed25519_selftest(void);

#endif // __OPENH2_ED25519_H__
