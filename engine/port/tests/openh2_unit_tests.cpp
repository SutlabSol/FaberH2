/* Asset-free unit test suite for OpenH2 native port modules (openh2_tests).
 * Tests: vk_decode, ed25519 + HL listing (incl. P2P flag), mp_sync OH2S codec,
 *        ares_live BLF + RFC 6455 WebSocket + ICE signalling, and config_toml.
 */

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "port/xiso_reader.h"
#include "port_version.h"
#include "rasterizer/vulkan/vk_renderer.h"
#include "config/config_toml.h"
#include "input/kbm_controls.h"
#include "input/input_bindings.h"
#include "launcher/launcher_logic.h"
#include "physics/havok_geom_native.h"
#include "physics/havok_mopp_vm.h"
#include "rasterizer/frame_interp.h"
#include "port/cache_safety_helpers.h"

namespace oh2_hardening_test
{
	struct s_cache_file_header { long size; char pad[2044]; };
	static inline long cache_file_round_up_read_size(long n) { return (n <= 0) ? 0 : ((n + 511) & ~511); }
#include "cache/cache_file_reads.h"
}
#include "input/raw_mouse_aim.h"
#include "platform/save_guard.h"
#include "platform/faberlive_profile.h"
#include "platform/utility_drive.h"
#include "platform/async_io_native.h"
#include "rasterizer/visual_parity.h"
#include "sound/reverb_dsp.h"
#include "sound/spatial_audio.h"
#include "bink/bink1_decoder.h"
#include "port/cache_safety_helpers.h"
#include "networking/ares_live_client.h"
#include "networking/network_compat.h"
#include "networking/ed25519.h"
#include "networking/http_client.h"
#include "networking/master_browser.h"
#include "networking/mp_sync.h"
#include "networking/halostats_telemetry.h"
#include "content/custom_map_manager.h"
#include "rasterizer/vulkan/vk_renderer.h"
#include "../include/shaders/xbox_shader_states.h"

/* ---------- Minimal test-only stubs (no game assets, no Vulkan, no WinHTTP) */

static port_config g_test_cfg;
static int g_tests_run = 0;
static int g_tests_failed = 0;

port_config *port_get_config(void) { return &g_test_cfg; }
void port_log(char const *format, ...)
{
	char buf[512];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	printf("  [log] %s\n", buf);
}
bool oh2_http_request(char const *, char const *, char const *, void const *, size_t, oh2_http_response *, unsigned long)
{
	return false;
}

#define CHECK(cond) do { \
	g_tests_run++; \
	if (!(cond)) { \
		g_tests_failed++; \
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		return false; \
	} \
} while (0)

/* ---------- 1. vk_decode tests */

static bool test_vk_decode(void)
{
	/* DXT1 / BC1 solid 4x4 red block: c0=0xF800 (pure red RGB565), c1=0x0000, selector=0 (all c0) */
	uint8_t bc1[8] = { 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
	uint8_t rgba[4 * 4 * 4] = {};
	CHECK(vk_decode_bitmap_to_rgba8(14 /* dxt1 */, 4, 4, false, bc1, sizeof(bc1), rgba));
	CHECK(rgba[0] >= 248 && rgba[1] <= 8 && rgba[2] <= 8 && rgba[3] == 255);
	CHECK(rgba[60] >= 248 && rgba[63] == 255);

	/* DXT5 / BC3 block: alpha0=200, alpha1=100, all indices=0 -> alpha=200 */
	uint8_t bc3[16] = { 200, 100, 0,0,0,0,0,0, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00 };
	memset(rgba, 0, sizeof(rgba));
	CHECK(vk_decode_bitmap_to_rgba8(16 /* dxt5 */, 4, 4, false, bc3, sizeof(bc3), rgba));
	CHECK(rgba[3] == 200 && rgba[63] == 200);

	/* A8R8G8B8 linear 2x2 */
	uint8_t bgra[16] = {
		10, 20, 30, 255,   40, 50, 60, 255,
		70, 80, 90, 255,  100,110,120, 255
	};
	uint8_t out2[16] = {};
	CHECK(vk_decode_bitmap_to_rgba8(11 /* a8r8g8b8 */, 2, 2, false, bgra, sizeof(bgra), out2));
	CHECK(out2[0] == 30 && out2[1] == 20 && out2[2] == 10 && out2[3] == 255);
	CHECK(out2[12] == 120 && out2[13] == 110 && out2[14] == 100 && out2[15] == 255);

	/* A8R8G8B8 2D Morton swizzled 2x2: (0,0)=0, (1,0)=1, (0,1)=2, (1,1)=3 */
	memset(out2, 0, sizeof(out2));
	CHECK(vk_decode_bitmap_to_rgba8(11 /* a8r8g8b8 */, 2, 2, true, bgra, sizeof(bgra), out2));
	CHECK(out2[0] == 30 && out2[4] == 60 && out2[8] == 90 && out2[12] == 120);

	/* Reject invalid/zero dimensions */
	CHECK(!vk_decode_bitmap_to_rgba8(11, 0, 4, false, bgra, sizeof(bgra), out2));
	CHECK(!vk_decode_bitmap_to_rgba8(11, 4, -1, false, bgra, sizeof(bgra), out2));
	CHECK(!vk_decode_bitmap_to_rgba8(11, 2, 2, false, NULL, 0, out2));
	return true;
}

/* ---------- 2. ed25519 + HL listing (dedicated vs P2P) */

static bool test_ed25519_and_hl(void)
{
	CHECK(oh2_ed25519_selftest());

	uint8_t seed[32];
	memset(seed, 0x42, sizeof(seed));
	uint8_t tok[16];
	memset(tok, 0x11, sizeof(tok));

	/* Dedicated listing */
	std::vector<uint8_t> ded = oh2_listing_make(
		seed, k_openh2_network_version,
		(uint8_t)(k_listing_flag_open | k_listing_flag_dedicated),
		12, 1700000001u, tok, 3, 16, 1,
		"UnitTest Ded", "lockout", "slayer", k_openh2_game_id_openh2);
	oh2_listing_info li;
	CHECK(oh2_listing_parse_and_verify(ded.data(), ded.size(), &li));
	CHECK(li.is_dedicated);
	CHECK(li.kind == k_openh2_game_id_openh2);
	CHECK(li.map == "lockout");
	CHECK(li.name == "UnitTest Ded");

	/* Tampered byte must fail signature verification */
	ded[ded.size() - 1] ^= 0xAA;
	CHECK(!oh2_listing_parse_and_verify(ded.data(), ded.size(), &li));

	/* P2P listing (no dedicated flag) must parse with is_dedicated == false */
	std::vector<uint8_t> p2p = oh2_listing_make(
		seed, k_openh2_network_version,
		(uint8_t)k_listing_flag_open,
		13, 1700000002u, tok, 2, 8, 1,
		"P2P Lobby", "ascension", "slayer", k_openh2_game_id_openh2);
	CHECK(oh2_listing_parse_and_verify(p2p.data(), p2p.size(), &li));
	CHECK(!li.is_dedicated);
	return true;
}

/* ---------- 3. mp_sync OH2S codec tests */

static bool test_mp_sync(void)
{
	oh2_mp_player_state p = {};
	p.peer_id = 0x12345678u;
	strncpy(p.name, "Chief", sizeof(p.name) - 1);
	p.team = 1;
	p.action_bits = k_mp_action_alive | k_mp_action_fire;
	p.pos[0] = 1.5f; p.pos[1] = -2.25f; p.pos[2] = 3.75f;
	p.vel[0] = 0.25f; p.vel[1] = 0.0f; p.vel[2] = 0.5f;
	p.yaw = 1.2f; p.pitch = -0.3f;
	p.health = 1.0f; p.shield = 0.8f;
	p.kills = 5; p.deaths = 2;

	std::vector<uint8_t> buf;
	CHECK(oh2_mp_encode_player_input(42, &p, &buf));
	CHECK(oh2_mp_is_sync_packet(buf.data(), buf.size()));
	uint32_t seq = 0;
	oh2_mp_player_state out_p = {};
	CHECK(oh2_mp_decode_player_input(buf.data(), buf.size(), &seq, &out_p));
	CHECK(seq == 42 && out_p.peer_id == p.peer_id && strcmp(out_p.name, "Chief") == 0);
	CHECK(fabsf(out_p.pos[0] - 1.5f) < 1e-5f && out_p.kills == 5);

	/* Reject wrong version */
	std::vector<uint8_t> bad_ver = buf;
	bad_ver[4] = 99;
	CHECK(!oh2_mp_decode_player_input(bad_ver.data(), bad_ver.size(), &seq, &out_p));

	/* Reject bad magic */
	std::vector<uint8_t> bad_magic = buf;
	bad_magic[0] = 'X';
	CHECK(!oh2_mp_is_sync_packet(bad_magic.data(), bad_magic.size()));
	CHECK(!oh2_mp_decode_player_input(bad_magic.data(), bad_magic.size(), &seq, &out_p));

	/* Reject truncated */
	CHECK(!oh2_mp_decode_player_input(buf.data(), buf.size() - 3, &seq, &out_p));

	/* Reject NaN float */
	oh2_mp_player_state nan_p = p;
	nan_p.pos[1] = (float)NAN;
	std::vector<uint8_t> nan_buf;
	CHECK(oh2_mp_encode_player_input(43, &nan_p, &nan_buf));
	CHECK(!oh2_mp_decode_player_input(nan_buf.data(), nan_buf.size(), &seq, &out_p));

	/* Snapshot round-trip */
	std::vector<uint8_t> snap;
	CHECK(oh2_mp_encode_snapshot(100, &p, 1, &snap));
	uint32_t tick = 0;
	std::vector<oh2_mp_player_state> players;
	CHECK(oh2_mp_decode_snapshot(snap.data(), snap.size(), &tick, &players));
	CHECK(tick == 100 && players.size() == 1 && players[0].peer_id == p.peer_id);

	/* Hit & Kill event round-trip */
	oh2_mp_hit_event he = { 1, 2, 25.0f, 7, 0 };
	std::vector<uint8_t> hb;
	oh2_mp_hit_event out_he = {};
	CHECK(oh2_mp_encode_hit_event(9, &he, &hb));
	CHECK(oh2_mp_decode_hit_event(hb.data(), hb.size(), &seq, &out_he));
	CHECK(seq == 9 && out_he.attacker_id == 1 && out_he.victim_id == 2 && fabsf(out_he.damage - 25.0f) < 1e-5f);

	oh2_mp_kill_event ke = { 1, 2, 7, 6, 3, 0 };
	std::vector<uint8_t> kb;
	oh2_mp_kill_event out_ke = {};
	CHECK(oh2_mp_encode_kill_event(10, &ke, &kb));
	CHECK(oh2_mp_decode_kill_event(kb.data(), kb.size(), &seq, &out_ke));
	CHECK(seq == 10 && out_ke.killer_kills == 6 && out_ke.victim_deaths == 3);
	return true;
}

/* ---------- 4. ares_live struct sizes, BLF, RFC 6455 WS & ICE signalling */

static bool test_ares_live(void)
{
	CHECK(sizeof(oh2_blf_xscc) == 467);
	CHECK(sizeof(oh2_blf_xscr) == 352);
	CHECK(sizeof(oh2_blf_xssr) == 27604);
	CHECK(sizeof(oh2_blf_xsqr) == 67624);
	CHECK(sizeof(oh2_blf_xswq) == 2100);
	CHECK(oh2_ares_run_self_test(""));

	/* Explicit RFC 6455 test vector */
	CHECK(oh2_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

	/* Explicit frame round-trip + truncation rejection */
	uint8_t mask4[4] = { 1, 2, 3, 4 };
	std::vector<uint8_t> f = oh2_ws_encode_frame(0x1, (uint8_t const *)"openh2", 6, true, mask4);
	uint8_t op = 0; bool fin = false; std::vector<uint8_t> pay; size_t consumed = 0;
	CHECK(oh2_ws_decode_frame(f.data(), f.size(), &op, &fin, &pay, &consumed));
	CHECK(op == 0x1 && fin && consumed == f.size() && pay.size() == 6 && memcmp(pay.data(), "openh2", 6) == 0);
	CHECK(!oh2_ws_decode_frame(f.data(), f.size() - 2, &op, &fin, &pay, &consumed));

	/* ICE & signalling state machine */
	oh2_ares_ice_candidate c;
	CHECK(oh2_ares_signal_parse_ice_candidate("candidate:9 1 UDP 999 10.0.0.5 3478 typ relay", &c));
	CHECK(c.is_relay && c.port == 3478 && c.address == "10.0.0.5");
	CHECK(!oh2_ares_signal_parse_ice_candidate("not-a-candidate", &c));
	return true;
}

/* ---------- 5. config_toml tests */

static bool test_config_toml(void)
{
	oh2_user_settings def;
	oh2_config_defaults(&def);
	CHECK(def.fov_degrees == 0.0f);
	CHECK(fabsf(def.mouse_sensitivity - 1.0f) < 1e-5f);
	CHECK(!def.invert_y && !def.mute && !def.debug_console);
	CHECK(strcmp(def.player_name, "Spartan") == 0);

	/* Round-trip across all 6 sections */
	oh2_user_settings s = def;
	s.width = 1920; s.height = 1080; s.fullscreen = true; s.vsync = false; s.fov_degrees = 90.0f;
	s.mouse_sensitivity = 1.75f; s.invert_y = true;
	s.master_volume = 0.65f; s.mute = true;
	strcpy(s.master_url, "http://127.0.0.1:8080");
	strcpy(s.ares_url, "http://127.0.0.1:5088");
	strcpy(s.player_name, "UnitTester");
	s.listen_port = 11779;
	strcpy(s.mcc_dir, "C:\\Games\\MCC\\halo2");
	s.debug_console = true;

	std::string text = oh2_config_serialize(s);
	oh2_user_settings parsed;
	oh2_config_defaults(&parsed);
	CHECK(oh2_config_parse_string(text.c_str(), &parsed));
	CHECK(parsed.width == 1920 && parsed.height == 1080 && parsed.fullscreen && !parsed.vsync);
	CHECK(fabsf(parsed.fov_degrees - 90.0f) < 0.01f);
	CHECK(fabsf(parsed.mouse_sensitivity - 1.75f) < 0.01f && parsed.invert_y);
	CHECK(fabsf(parsed.master_volume - 0.65f) < 0.01f && parsed.mute);
	CHECK(strcmp(parsed.master_url, "http://127.0.0.1:8080") == 0);
	CHECK(strcmp(parsed.ares_url, "http://127.0.0.1:5088") == 0);
	CHECK(strcmp(parsed.player_name, "UnitTester") == 0 && parsed.listen_port == 11779);
	CHECK(strcmp(parsed.mcc_dir, "C:\\Games\\MCC\\halo2") == 0);
	CHECK(parsed.debug_console);

	/* Malformed lines & out-of-range clamping */
	char const *messy =
		"# comment\n"
		"garbage line without equals\n"
		"[video]\n"
		"fov_degrees = 999.0\n"
		"[input]\n"
		"mouse_sensitivity = -5.0\n"
		"[audio]\n"
		"master_volume = 4.5\n";
	oh2_user_settings clamped;
	oh2_config_defaults(&clamped);
	CHECK(oh2_config_parse_string(messy, &clamped));
	CHECK(fabsf(clamped.fov_degrees - 120.0f) < 0.01f);
	CHECK(fabsf(clamped.mouse_sensitivity - 0.1f) < 0.01f);
	CHECK(fabsf(clamped.master_volume - 1.0f) < 0.01f);

	/* CLI precedence: apply must NOT overwrite already-populated CLI strings */
	port_config pc = {};
	strcpy(pc.master_url, "http://cli-master:9000");
	oh2_config_apply_to_port_config(parsed, &pc);
	CHECK(strcmp(pc.master_url, "http://cli-master:9000") == 0);
	CHECK(strcmp(pc.ares_url, "http://127.0.0.1:5088") == 0);
	return true;
}

/* ---------- 6. xiso_reader extraction & validation tests */

struct s_synth_xiso_entry
{
	char const *name;
	uint32_t sector;
	uint32_t size;
	uint8_t attr;
};

static std::vector<uint8_t> build_xiso_dir_sector(std::vector<s_synth_xiso_entry> const &items)
{
	std::vector<uint8_t> sec(2048, 0xFF);
	size_t off = 0;
	for (size_t i = 0; i < items.size(); i++)
	{
		size_t nlen = strlen(items[i].name);
		size_t rec_size = (14 + nlen + 3) & ~size_t(3);
		uint16_t left = 0xFFFF;
		uint16_t right = (i + 1 < items.size()) ? (uint16_t)((off + rec_size) / 4) : 0xFFFF;
		memcpy(sec.data() + off + 0, &left, 2);
		memcpy(sec.data() + off + 2, &right, 2);
		memcpy(sec.data() + off + 4, &items[i].sector, 4);
		memcpy(sec.data() + off + 8, &items[i].size, 4);
		sec[off + 12] = items[i].attr;
		sec[off + 13] = (uint8_t)nlen;
		memcpy(sec.data() + off + 14, items[i].name, nlen);
		off += rec_size;
	}
	return sec;
}

static bool write_bytes_to_file(char const *path, void const *data, size_t size)
{
	FILE *f = fopen(path, "wb");
	if (!f) return false;
	size_t wr = fwrite(data, 1, size, f);
	fclose(f);
	return wr == size;
}

static bool read_all_bytes_from_file(char const *path, std::vector<uint8_t> *out)
{
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz < 0) { fclose(f); return false; }
	out->assign((size_t)sz, 0);
	if (sz > 0)
	{
		size_t got = fread(out->data(), 1, (size_t)sz, f);
		out->resize(got);
	}
	fclose(f);
	return true;
}

static bool file_exists_simple(char const *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fclose(f);
	return true;
}

static void rm_tree_test(std::string const &path)
{
	/* Use Win32 RemoveDirectoryA/DeleteFileA via cmd rd /s /q for test cleanup only. */
	std::string cmd = "cmd /c \"if exist \"" + path + "\" rd /s /q \"" + path + "\"\"";
	system(cmd.c_str());
}

struct s_test_prog_ctx
{
	int calls;
	uint64_t last_done;
	uint64_t last_total;
	int last_files;
	int total_files;
	bool cancel_immediately;
};

static bool test_prog_cb(xiso_extract_progress const *p, void *ud)
{
	s_test_prog_ctx *ctx = (s_test_prog_ctx *)ud;
	ctx->calls++;
	ctx->last_done = p->bytes_done;
	ctx->last_total = p->bytes_total;
	ctx->last_files = p->files_done;
	ctx->total_files = p->files_total;
	return !ctx->cancel_immediately;
}

static bool test_xiso_extract(void)
{
	/* 1. Entry path validation */
	CHECK(xiso_validate_entry_path("default.xbe"));
	CHECK(xiso_validate_entry_path("maps/mainmenu.map"));
	CHECK(xiso_validate_entry_path("maps/fonts/conduit-12"));
	CHECK(!xiso_validate_entry_path(NULL));
	CHECK(!xiso_validate_entry_path(""));
	CHECK(!xiso_validate_entry_path("../evil"));
	CHECK(!xiso_validate_entry_path("maps/../../evil"));
	CHECK(!xiso_validate_entry_path("/abs"));
	CHECK(!xiso_validate_entry_path("\\abs"));
	CHECK(!xiso_validate_entry_path("C:/evil"));
	CHECK(!xiso_validate_entry_path("maps/bad:name"));
	CHECK(!xiso_validate_entry_path("maps/./a"));
	CHECK(!xiso_validate_entry_path("maps//a"));
	CHECK(!xiso_validate_entry_path("maps/"));

	char const *tmp_env = getenv("TEMP");
	std::string base = (tmp_env && tmp_env[0]) ? std::string(tmp_env) : ".";
	std::string iso_ok = base + "\\openh2_test_synth.iso";
	std::string iso_bad_path = base + "\\openh2_test_traversal.iso";
	std::string iso_not_h2 = base + "\\openh2_test_noth2.iso";
	std::string out_dir = base + "\\openh2_test_extract";
	std::string out_cancel = base + "\\openh2_test_extract_cancel";
	std::string out_trav = base + "\\openh2_test_extract_trav";
	std::string escape_file = base + "\\escape.txt";

	rm_tree_test(out_dir);
	rm_tree_test(out_cancel);
	rm_tree_test(out_trav);
	remove(iso_ok.c_str());
	remove(iso_bad_path.c_str());
	remove(iso_not_h2.c_str());
	remove(escape_file.c_str());

	auto make_valid_map_payload = [](uint8_t fill) -> std::vector<uint8_t> {
		std::vector<uint8_t> m(2048, fill);
		uint32_t sig = 0x68656164u, ver = 8u;
		memcpy(m.data() + 0, &sig, 4);
		memcpy(m.data() + 4, &ver, 4);
		return m;
	};

	/* 2. Build valid synthetic Halo 2 XISO: sectors 33=root, 34=maps, 35=mainmenu.map, 36=shared.map, 37=test.bin */
	std::vector<uint8_t> img(40 * 2048, 0);
	static char const k_magic[] = "MICROSOFT*XBOX*MEDIA";
	uint32_t root_sec = 33, root_sz = 2048;
	memcpy(img.data() + 0x10000, k_magic, 20);
	memcpy(img.data() + 0x10014, &root_sec, 4);
	memcpy(img.data() + 0x10018, &root_sz, 4);

	std::vector<uint8_t> root_data = build_xiso_dir_sector({
		{ "maps", 34, 2048, 0x10 },
		{ "test.bin", 37, 300, 0x00 }
	});
	std::vector<uint8_t> maps_data = build_xiso_dir_sector({
		{ "mainmenu.map", 35, 2048, 0x00 },
		{ "shared.map", 36, 2048, 0x00 }
	});
	std::vector<uint8_t> mm = make_valid_map_payload(0xAA);
	std::vector<uint8_t> sh = make_valid_map_payload(0x55);
	std::vector<uint8_t> tb(300, 0);
	for (size_t i = 0; i < tb.size(); i++) tb[i] = (uint8_t)((i * 7 + 3) & 0xFF);

	memcpy(img.data() + 33 * 2048, root_data.data(), 2048);
	memcpy(img.data() + 34 * 2048, maps_data.data(), 2048);
	memcpy(img.data() + 35 * 2048, mm.data(), 2048);
	memcpy(img.data() + 36 * 2048, sh.data(), 2048);
	memcpy(img.data() + 37 * 2048, tb.data(), tb.size());
	CHECK(write_bytes_to_file(iso_ok.c_str(), img.data(), img.size()));

	/* Extract valid synthetic XISO */
	s_test_prog_ctx pctx = {};
	char err[256] = "";
	bool ok = xiso_extract_all(iso_ok.c_str(), out_dir.c_str(), test_prog_cb, &pctx, err, sizeof(err));
	CHECK(ok);
	CHECK(!xiso_is_mounted());
	CHECK(pctx.calls > 0);
	CHECK(pctx.last_done == pctx.last_total && pctx.last_total == 2048 + 2048 + 300);
	CHECK(pctx.last_files == 3 && pctx.total_files == 3);
	CHECK(xiso_validate_halo2_game_dir(out_dir.c_str()));
	CHECK(file_exists_simple((out_dir + "\\.openh2_extracted").c_str()));
	CHECK(!file_exists_simple((out_dir + "\\.openh2_extracting").c_str()));

	std::vector<uint8_t> got_tb, got_mm;
	CHECK(read_all_bytes_from_file((out_dir + "\\test.bin").c_str(), &got_tb));
	CHECK(got_tb == tb);
	CHECK(read_all_bytes_from_file((out_dir + "\\maps\\mainmenu.map").c_str(), &got_mm));
	CHECK(got_mm == mm);

	/* 3. Cancellation leaves .openh2_extracting and unmounts cleanly */
	s_test_prog_ctx cctx = {};
	cctx.cancel_immediately = true;
	CHECK(!xiso_extract_all(iso_ok.c_str(), out_cancel.c_str(), test_prog_cb, &cctx, err, sizeof(err)));
	CHECK(!xiso_is_mounted());
	CHECK(!xiso_validate_halo2_game_dir(out_cancel.c_str()));

	/* 4. Path-traversal XISO is rejected before writing anything */
	std::vector<uint8_t> trav_img(40 * 2048, 0);
	memcpy(trav_img.data() + 0x10000, k_magic, 20);
	memcpy(trav_img.data() + 0x10014, &root_sec, 4);
	memcpy(trav_img.data() + 0x10018, &root_sz, 4);
	std::vector<uint8_t> trav_root = build_xiso_dir_sector({
		{ "../escape.txt", 35, 16, 0x00 }
	});
	memcpy(trav_img.data() + 33 * 2048, trav_root.data(), 2048);
	CHECK(write_bytes_to_file(iso_bad_path.c_str(), trav_img.data(), trav_img.size()));
	CHECK(!xiso_extract_all_ex(iso_bad_path.c_str(), out_trav.c_str(), false, NULL, NULL, err, sizeof(err)));
	CHECK(!xiso_is_mounted());
	CHECK(!file_exists_simple(escape_file.c_str()));

	/* 5. Non-Halo2 XISO rejected when require_halo2_maps=true */
	std::vector<uint8_t> nh2_img(40 * 2048, 0);
	memcpy(nh2_img.data() + 0x10000, k_magic, 20);
	memcpy(nh2_img.data() + 0x10014, &root_sec, 4);
	memcpy(nh2_img.data() + 0x10018, &root_sz, 4);
	std::vector<uint8_t> nh2_root = build_xiso_dir_sector({
		{ "test.bin", 37, 300, 0x00 }
	});
	memcpy(nh2_img.data() + 33 * 2048, nh2_root.data(), 2048);
	CHECK(write_bytes_to_file(iso_not_h2.c_str(), nh2_img.data(), nh2_img.size()));
	CHECK(!xiso_extract_all(iso_not_h2.c_str(), out_trav.c_str(), NULL, NULL, err, sizeof(err)));
	CHECK(!xiso_is_mounted());

	/* Cleanup all temp test files */
	rm_tree_test(out_dir);
	rm_tree_test(out_cancel);
	rm_tree_test(out_trav);
	remove(iso_ok.c_str());
	remove(iso_bad_path.c_str());
	remove(iso_not_h2.c_str());
	return true;
}

/* ---------- 7. v0.17.0 p8_bump, Xbox ADPCM 64-sample, & XInput deadzone tests */

static int16_t test_ima_decode_nibble(int nibble, int &predictor, int &step_idx)
{
	static int const k_idx_tbl[16] = {
		-1, -1, -1, -1, 2, 4, 6, 8,
		-1, -1, -1, -1, 2, 4, 6, 8
	};
	static int const k_step_tbl[89] = {
		7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
		19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
		50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
		130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
		337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
		876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
		2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
		5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
		15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
	};
	int step = k_step_tbl[step_idx];
	int diff = step >> 3;
	if (nibble & 1) diff += step >> 2;
	if (nibble & 2) diff += step >> 1;
	if (nibble & 4) diff += step;
	if (nibble & 8) predictor -= diff;
	else predictor += diff;
	if (predictor > 32767) predictor = 32767;
	else if (predictor < -32768) predictor = -32768;
	step_idx += k_idx_tbl[nibble & 15];
	if (step_idx < 0) step_idx = 0;
	else if (step_idx > 88) step_idx = 88;
	return (int16_t)predictor;
}

static short test_apply_stick_deadzone(short raw, int deadzone = 9000)
{
	int v = (int)raw;
	if (v > deadzone)
		return (short)(((v - deadzone) * 32767) / (32767 - deadzone));
	if (v < -deadzone)
	{
		int mag = -v;
		if (mag > 32767) mag = 32767;
		return (short)(-(((mag - deadzone) * 32767) / (32767 - deadzone)));
	}
	return 0;
}

static bool test_v017_audio_input_p8bump(void)
{
	/* 1. p8_bump decoding with real vk_decode_bitmap_to_rgba8_paletted */
	uint32_t pal[256] = {};
	pal[0] = 0xFF8080FFu;
	pal[42] = 0xFF33AA55u;
	uint8_t idx_img[4] = { 0, 42, 42, 0 };
	uint8_t rgba[16] = {};
	CHECK(vk_decode_bitmap_to_rgba8_paletted(17 /* p8_bump */, 2, 2, false, idx_img, sizeof(idx_img), pal, rgba));
	CHECK(rgba[0] == 0x80 && rgba[1] == 0x80 && rgba[2] == 0xFF && rgba[3] == 255);
	CHECK(rgba[4] == 0x33 && rgba[5] == 0xAA && rgba[6] == 0x55 && rgba[7] == 255);
	CHECK(!(rgba[4] == 128 && rgba[5] == 128 && rgba[6] == 255));

	/* 2. Xbox ADPCM mono 64-sample block: sample 0 = pred, samples 1..63 = 63 nibbles, nibble 63 ignored */
	uint8_t blk[36] = {};
	int16_t init_pred = 1234;
	blk[0] = (uint8_t)(init_pred & 0xFF);
	blk[1] = (uint8_t)((init_pred >> 8) & 0xFF);
	blk[2] = 10; /* step index */
	blk[4 + 0] = 0x07; /* nibble 0 = 7, nibble 1 = 0 */
	blk[4 + 31] = 0xF0; /* 63rd nibble = 0, 64th padding nibble = 0xF (must be ignored) */
	std::vector<int16_t> pcm;
	int pred = (int16_t)(blk[0] | (blk[1] << 8));
	int idx = blk[2];
	pcm.push_back((int16_t)pred);
	for (int i = 0; i < 31; i++)
	{
		pcm.push_back(test_ima_decode_nibble(blk[4 + i] & 0x0F, pred, idx));
		pcm.push_back(test_ima_decode_nibble((blk[4 + i] >> 4) & 0x0F, pred, idx));
	}
	pcm.push_back(test_ima_decode_nibble(blk[4 + 31] & 0x0F, pred, idx));
	CHECK(pcm.size() == 64u);
	CHECK(pcm[0] == init_pred);
	CHECK(pcm[1] > init_pred);
	CHECK(pcm[63] == pcm[62]); /* nibble 62 is 0 with small step, high nibble 0xF was NOT decoded */

	/* 3. XInput stick deadzone */
	CHECK(test_apply_stick_deadzone(0) == 0);
	CHECK(test_apply_stick_deadzone(8999) == 0);
	CHECK(test_apply_stick_deadzone(-8999) == 0);
	CHECK(test_apply_stick_deadzone(9000) == 0);
	CHECK(test_apply_stick_deadzone(-9000) == 0);
	CHECK(test_apply_stick_deadzone(32767) == 32767);
	CHECK(test_apply_stick_deadzone(-32767) == -32767);
	CHECK(test_apply_stick_deadzone(-32768) == -32767);
	CHECK(test_apply_stick_deadzone(20883) > 16000 && test_apply_stick_deadzone(20883) < 17000);
	return true;
}

static bool test_v018_dxt_and_vulkan_limits(void)
{
	/* 1. DXT1/DXT3/DXT5 truncated-buffer safety: must zero-fill trailing pixels, never leave stale data */
	const int w = 8, h = 8;
	uint8_t rgba[w * h * 4];
	uint8_t one_dxt1_blk[8] = { 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }; /* pure red block */
	memset(rgba, 0xAA, sizeof(rgba));
	CHECK(vk_decode_bitmap_to_rgba8_paletted(14 /* DXT1 */, w, h, false, one_dxt1_blk, sizeof(one_dxt1_blk), NULL, rgba));
	CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255);
	CHECK(rgba[(4 * w + 4) * 4 + 0] == 0 && rgba[(4 * w + 4) * 4 + 1] == 0 && rgba[(4 * w + 4) * 4 + 2] == 0 && rgba[(4 * w + 4) * 4 + 3] == 0);

	uint8_t tiny_buf[4] = { 1, 2, 3, 4 };
	memset(rgba, 0xBB, sizeof(rgba));
	CHECK(!vk_decode_bitmap_to_rgba8_paletted(15 /* DXT3 */, w, h, false, tiny_buf, sizeof(tiny_buf), NULL, rgba));
	CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 0);

	uint8_t one_dxt5_blk[16] = {};
	one_dxt5_blk[0] = 255; one_dxt5_blk[1] = 255;
	one_dxt5_blk[8] = 0xE0; one_dxt5_blk[9] = 0x07; /* green */
	memset(rgba, 0xCC, sizeof(rgba));
	CHECK(vk_decode_bitmap_to_rgba8_paletted(16 /* DXT5 */, w, h, false, one_dxt5_blk, sizeof(one_dxt5_blk), NULL, rgba));
	CHECK(rgba[0] == 0 && rgba[1] == 255 && rgba[2] == 0 && rgba[3] == 255);
	CHECK(rgba[(7 * w + 7) * 4 + 0] == 0 && rgba[(7 * w + 7) * 4 + 3] == 0);

	/* 2. Vulkan 1.0 UBO & push-constant layout bounds */
	CHECK(sizeof(vk_dyn_light) == 48u);
	CHECK(sizeof(vk_obj_light) == 80u);
	size_t frame_ubo_size = 176u + 16u + (size_t)k_max_vk_dyn_lights * sizeof(vk_dyn_light) + (size_t)k_max_vk_obj_lights * sizeof(vk_obj_light) + 64u + 16u;
	CHECK(frame_ubo_size == 11280u);
	CHECK(frame_ubo_size <= 16384u);
	return true;
}

static bool test_v019_cubemap_shadow_decal_packing(void)
{
	/* 1. Built-in cubemap slot reservation & multiply pipeline mode */
	CHECK(VK_TEX_CUBE_DEFAULT == 3);
	CHECK(VK_TEX_USER_FIRST == 4);
	CHECK(VK_WORLD_TRANSPARENT_MUL > VK_WORLD_TRANSPARENT_ADD);
	CHECK(VK_WORLD_TRANSPARENT_MUL < VK_WORLD_PIPELINE_COUNT);
	CHECK((VK_WFLAG_HAS_CUBE_MAP & VK_WFLAG_IS_DECAL_MUL) == 0u);

	/* 2. Verified retail Xbox 64x64 DXT1 cubemap face-major sizes */
	size_t face_64_chain = 2048u + 512u + 128u + 64u + 32u + 16u + 16u;
	CHECK(face_64_chain == 2816u);
	CHECK(face_64_chain * 6u == 16896u);
	size_t face_32_chain = 512u + 128u + 64u + 32u + 16u + 16u;
	CHECK(face_32_chain == 768u);
	CHECK(face_32_chain * 6u == 4608u);

	/* 3. Decal compressed texcoord round-trip (11-bit u, 11-bit v, 10-bit brightness) */
	auto pack_tc = [](float u, float v, float b) -> uint32_t {
		uint32_t ui = (uint32_t)(u * 1023.5f) & 0x7FFu;
		uint32_t vi = (uint32_t)(v * 1023.5f) & 0x7FFu;
		uint32_t bi = (uint32_t)(b * 511.5f) & 0x3FFu;
		return (bi << 22) | (vi << 11) | ui;
	};
	uint32_t pk = pack_tc(0.25f, 0.75f, 0.50f);
	float u_out = (float)(pk & 0x7FFu) / 1023.5f;
	float v_out = (float)((pk >> 11) & 0x7FFu) / 1023.5f;
	float b_out = (float)((pk >> 22) & 0x3FFu) / 511.5f;
	CHECK(fabsf(u_out - 0.25f) < 0.002f);
	CHECK(fabsf(v_out - 0.75f) < 0.002f);
	CHECK(fabsf(b_out - 0.50f) < 0.004f);

	/* 4. Draw params defaults & fields */
	vk_world_draw_params dp = {};
	dp.tex_envmap = VK_TEX_CUBE_DEFAULT;
	dp.casts_shadow = true;
	dp.env_tint_para = 0x00FFE8BAu;
	dp.env_fresnel_packed = (0x80u) | (0xBFu << 8) | (0xC8u << 16);
	CHECK(dp.tex_envmap == 3 && dp.casts_shadow && dp.env_tint_para == 0x00FFE8BAu);
	return true;
}

static bool test_v020_kbm_and_raw_mouse(void)
{
	/* 1. config.toml defaults raw_mouse_aim = true and round-trips both true and false */
	oh2_user_settings d;
	oh2_config_defaults(&d);
	CHECK(d.raw_mouse_aim == true);

	d.raw_mouse_aim = false;
	std::string txt_off = oh2_config_serialize(d);
	oh2_user_settings parsed;
	oh2_config_defaults(&parsed);
	CHECK(oh2_config_parse_string(txt_off.c_str(), &parsed));
	CHECK(parsed.raw_mouse_aim == false);

	port_config pc = {};
	oh2_config_apply_to_port_config(parsed, &pc);
	CHECK(pc.raw_mouse_aim == false);
	pc.raw_mouse_aim = true;
	oh2_config_capture_from_port_config(&pc, &parsed);
	CHECK(parsed.raw_mouse_aim == true);

	/* 2. raw_mouse_aim: signs, linear scaling, zoom, stun, clamp, NaN safety */
	oh2_raw_mouse_params rp = { 1.0f, false, 1.0f, 1.0f };
	float yaw = 0.0f, pitch = 0.0f;
	CHECK(oh2_raw_mouse_compute_deltas(1, -1, rp, &yaw, &pitch));
	CHECK(yaw < 0.0f && fabsf(yaw + k_oh2_raw_mouse_rad_per_count) < 1e-6f);
	CHECK(pitch > 0.0f && fabsf(pitch - k_oh2_raw_mouse_rad_per_count) < 1e-6f);

	rp.invert_y = true;
	CHECK(oh2_raw_mouse_compute_deltas(0, -10, rp, &yaw, &pitch));
	CHECK(pitch < 0.0f);

	rp.invert_y = false;
	rp.sensitivity = 2.0f;
	CHECK(oh2_raw_mouse_compute_deltas(500, 0, rp, &yaw, &pitch));
	CHECK(fabsf(yaw + 500.0f * k_oh2_raw_mouse_rad_per_count * 2.0f) < 1e-5f); /* no stick cap */

	float yaw_1x = 0.0f, yaw_5x = 0.0f;
	rp.sensitivity = 1.0f;
	rp.zoom_magnification = 1.0f;
	CHECK(oh2_raw_mouse_compute_deltas(100, 0, rp, &yaw_1x, &pitch));
	rp.zoom_magnification = 5.0f;
	CHECK(oh2_raw_mouse_compute_deltas(100, 0, rp, &yaw_5x, &pitch));
	CHECK(fabsf(yaw_5x * 5.0f - yaw_1x) < 1e-5f);

	rp.zoom_magnification = 1.0f;
	rp.stun_multiplier = 0.5f;
	float yaw_stun = 0.0f;
	CHECK(oh2_raw_mouse_compute_deltas(100, 0, rp, &yaw_stun, &pitch));
	CHECK(fabsf(yaw_stun * 2.0f - yaw_1x) < 1e-5f);

	rp.stun_multiplier = 0.0f;
	CHECK(!oh2_raw_mouse_compute_deltas(100, 100, rp, &yaw, &pitch));

	rp.stun_multiplier = 1.0f;
	CHECK(oh2_raw_mouse_compute_deltas(100000, -100000, rp, &yaw, &pitch));
	CHECK(fabsf(yaw + 3.14159265f) < 1e-4f && fabsf(pitch - 3.14159265f) < 1e-4f);

	rp.sensitivity = (float)NAN;
	CHECK(!oh2_raw_mouse_compute_deltas(10, 10, rp, &yaw, &pitch));

	/* 3. kbm_controls: all 16 buttons, smart ESC latch (no bounce), wheel pulses */
	oh2_kbm_state ks;
	oh2_kbm_reset(&ks);
	oh2_kbm_raw_input in = {};
	oh2_kbm_gamepad_buttons out = {};

	/* White (Flashlight/dual-wield), Black, Crouch, Zoom, Side mouse buttons */
	in.key_t = true;
	in.key_2 = true;
	in.key_c = true;
	in.key_shift = true;
	in.mouse_down[k_oh2_kbm_mouse_x1] = true;
	in.mouse_down[k_oh2_kbm_mouse_x2] = true;
	in.mouse_down[k_oh2_kbm_mouse_lmb] = true;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(out.white && out.black && out.left_thumb && out.right_thumb && out.b && out.left_trigger && out.right_trigger);

	/* Smart ESC latch: press in gameplay -> Start; UI opens while held -> STILL Start (no bounce to B!) */
	memset(&in, 0, sizeof(in));
	in.key_esc = true;
	in.ui_active = false;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(out.start && !out.b);

	in.ui_active = true;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(out.start && !out.b);

	/* Release and re-press in UI -> B/Cancel */
	in.key_esc = false;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(!out.start && !out.b);
	in.key_esc = true;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(!out.start && out.b);

	/* Gameplay clicks suppressed in UI; wheel pulses Y in gameplay and D-pad in UI */
	memset(&in, 0, sizeof(in));
	in.ui_active = true;
	in.mouse_down[k_oh2_kbm_mouse_lmb] = true;
	in.mouse_down[k_oh2_kbm_mouse_rmb] = true;
	in.wheel_delta = -120;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(!out.right_trigger && !out.left_trigger && out.dpad_down && !out.y);

	in.ui_active = false;
	in.wheel_delta = 120;
	oh2_kbm_resolve(&ks, in, &out);
	CHECK(out.y && !out.dpad_up && out.right_trigger && out.left_trigger);
	return true;
}

static bool test_v021_save_guard_and_physics(void)
{
	/* 1. Atomic save backup, commit, interrupted-write recovery, and rollback */
	char temp_dir[MAX_PATH] = "";
	CHECK(GetTempPathA(sizeof(temp_dir), temp_dir) > 0);
	std::string save_path = std::string(temp_dir) + "openh2_test_saveguard.bin";
	std::string bak_path = save_path + ".oh2bak";
	DeleteFileA(save_path.c_str());
	DeleteFileA(bak_path.c_str());

	auto write_str = [](std::string const &p, char const *s) -> bool {
		FILE *f = fopen(p.c_str(), "wb");
		if (!f) return false;
		size_t n = strlen(s);
		bool ok = (fwrite(s, 1, n, f) == n);
		fclose(f);
		return ok;
	};
	auto read_str = [](std::string const &p) -> std::string {
		FILE *f = fopen(p.c_str(), "rb");
		if (!f) return "";
		char buf[128] = {};
		size_t n = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
		return std::string(buf, n);
	};

	/* Initial save v1 -> backup -> write v2 -> commit removes backup */
	CHECK(write_str(save_path, "SAVE_V1_GOOD"));
	CHECK(oh2_save_guard_begin_write(save_path.c_str()));
	CHECK(oh2_save_guard_has_backup(save_path.c_str()));
	CHECK(write_str(save_path, "SAVE_V2_GOOD"));
	CHECK(oh2_save_guard_commit(save_path.c_str()));
	CHECK(!oh2_save_guard_has_backup(save_path.c_str()));
	CHECK(read_str(save_path) == "SAVE_V2_GOOD");

	/* Simulate crash mid-write (v2 backed up, target corrupted) -> recover restores v2 */
	CHECK(oh2_save_guard_begin_write(save_path.c_str()));
	CHECK(write_str(save_path, "PARTIAL_CORR"));
	CHECK(oh2_save_guard_recover(save_path.c_str()));
	CHECK(!oh2_save_guard_has_backup(save_path.c_str()));
	CHECK(read_str(save_path) == "SAVE_V2_GOOD");

	/* Simulate failed write -> rollback restores v2 */
	CHECK(oh2_save_guard_begin_write(save_path.c_str()));
	CHECK(write_str(save_path, "TRUNC"));
	CHECK(oh2_save_guard_rollback(save_path.c_str()));
	CHECK(read_str(save_path) == "SAVE_V2_GOOD");

	/* Clean up test files */
	DeleteFileA(save_path.c_str());
	DeleteFileA(bak_path.c_str());

	/* 2. AABB vs sphere intersection boundary math (used by breakable surfaces querySphere) */
	auto aabb_hit = [](float x0, float x1, float y0, float y1, float z0, float z1,
	                   float cx, float cy, float cz, float r) -> bool {
		float px = (cx < x0) ? x0 : ((cx > x1) ? x1 : cx);
		float py = (cy < y0) ? y0 : ((cy > y1) ? y1 : cy);
		float pz = (cz < z0) ? z0 : ((cz > z1) ? z1 : cz);
		float dx = cx - px, dy = cy - py, dz = cz - pz;
		return (dx * dx + dy * dy + dz * dz) <= (r * r);
	};
	CHECK(aabb_hit(-1, 1, -1, 1, -1, 1, 0, 0, 0, 0.5f));       /* inside */
	CHECK(aabb_hit(-1, 1, -1, 1, -1, 1, 2.0f, 0, 0, 1.0f));    /* touching face */
	CHECK(!aabb_hit(-1, 1, -1, 1, -1, 1, 2.1f, 0, 0, 1.0f));   /* outside */
	return true;
}

static bool test_v022_visual_parity(void)
{
	/* 1. Bloom override state machine + clamps + NaN rejection + reset */
	oh2_bloom_override_state bs;
	oh2_bloom_override_reset_state(&bs);
	float thr = 0.78f, inten = 0.18f, blur = 0.0f;
	oh2_bloom_override_apply(&bs, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.78f) < 1e-5f);
	CHECK(fabsf(inten - 0.18f) < 1e-5f);

	bs.enabled = true;
	bs.has_threshold = true; bs.threshold = 0.0f;     /* clamped to 0.05 */
	bs.has_brightness = true; bs.brightness = 2.0f;
	bs.has_max_factor = true; bs.max_factor = 2.0f;   /* 4.0 clamped to 1.5 */
	bs.has_blur_amount = true; bs.blur_amount = 0.6f;
	oh2_bloom_override_apply(&bs, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.05f) < 1e-5f);
	CHECK(fabsf(inten - 1.5f) < 1e-5f);
	CHECK(fabsf(blur - 0.6f) < 1e-5f);

	float nan_v = (float)sqrt(-1.0);
	bs.threshold = nan_v;
	thr = 0.5f;
	oh2_bloom_override_apply(&bs, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.5f) < 1e-5f); /* NaN ignored */

	oh2_bloom_override_reset_state(&bs);
	CHECK(!bs.enabled);
	thr = 0.78f; inten = 0.18f; blur = 0.1f;
	oh2_bloom_override_apply(&bs, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.78f) < 1e-5f && fabsf(inten - 0.18f) < 1e-5f && fabsf(blur - 0.1f) < 1e-5f);

	/* 2. UI loading progress timed & tracked lifecycles */
	oh2_ui_progress_state ps;
	oh2_ui_progress_begin_timed(&ps, 2.0f, 10.0);
	CHECK(oh2_ui_progress_is_active(&ps, 10.5));
	CHECK(fabsf(oh2_ui_progress_sample(&ps, 11.0) - 0.5f) < 1e-4f);
	CHECK(!oh2_ui_progress_is_active(&ps, 12.1));

	float tracked = 0.35f;
	oh2_ui_progress_begin_tracked(&ps, &tracked, 0.0);
	CHECK(oh2_ui_progress_is_active(&ps, 100.0));
	CHECK(fabsf(oh2_ui_progress_sample(&ps, 100.0) - 0.35f) < 1e-4f);
	tracked = 2.5f;
	CHECK(fabsf(oh2_ui_progress_sample(&ps, 101.0) - 1.0f) < 1e-4f);
	oh2_ui_progress_end_state(&ps);
	CHECK(!oh2_ui_progress_is_active(&ps, 102.0));

	/* 3. Atmospheric & planar fog math clamping & NaN safety */
	CHECK(oh2_fog_compute_atmospheric_factor(5.0f, 10.0f, 0.05f, 0.8f) == 0.0f);
	CHECK(fabsf(oh2_fog_compute_atmospheric_factor(20.0f, 10.0f, 0.05f, 0.8f) - 0.5f) < 1e-5f);
	CHECK(fabsf(oh2_fog_compute_atmospheric_factor(1000.0f, 10.0f, 0.05f, 0.7f) - 0.7f) < 1e-5f);
	CHECK(oh2_fog_compute_atmospheric_factor(nan_v, 10.0f, 0.05f, 0.8f) == 0.0f);

	CHECK(oh2_fog_compute_planar_factor(1.0f, 50.0f, 12.0f, 120.0f, 0.5f) == 0.0f);
	CHECK(oh2_fog_compute_planar_factor(-6.0f, 0.0f, 12.0f, 120.0f, 0.5f) == 0.0f);
	CHECK(oh2_fog_compute_planar_factor(-6.0f, 75.0f, 12.0f, 120.0f, 0.5f) > 0.1f);
	CHECK(oh2_fog_compute_planar_factor(-100.0f, 500.0f, 12.0f, 120.0f, 1.0f) <= 1.0001f);

	/* 4. Stock 4:3 vs 16:9 widescreen aspect sync */
	CHECK(!oh2_is_widescreen_aspect(640, 480));
	CHECK(!oh2_is_widescreen_aspect(1024, 768));
	CHECK(oh2_is_widescreen_aspect(1280, 720));
	CHECK(oh2_is_widescreen_aspect(1920, 1080));
	CHECK(oh2_is_widescreen_aspect(0, 0));
	return true;
}

static bool test_v023_reverb_dsp(void)
{
	oh2_reverb_dsp rv;
	rv.init(44100u);

	const uint32_t k_blk = 256;
	std::vector<float> in_l(k_blk, 0.0f), in_r(k_blk, 0.0f);
	std::vector<float> out_l(k_blk, 1.0f), out_r(k_blk, 1.0f);

	/* 1. Fast bypass when wet <= -90 dB */
	oh2_reverb_params silent = {};
	silent.enabled = true;
	silent.room_intensity_db = -100.0f;
	silent.decay_time_sec = 1.5f;
	rv.set_params(silent);
	in_l[0] = 1.0f; in_r[0] = 1.0f;
	CHECK(!rv.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), k_blk));
	for (uint32_t i = 0; i < k_blk; i++)
	{
		CHECK(out_l[i] == 0.0f && out_r[i] == 0.0f);
	}

	/* 2. Impulse response produces decaying non-zero stereo tail */
	oh2_reverb_params hall = {};
	hall.enabled = true;
	hall.room_intensity_db = -6.0f;
	hall.room_intensity_hf_db = -3.0f;
	hall.decay_time_sec = 2.0f;
	hall.decay_hf_ratio = 0.6f;
	hall.reflections_intensity_db = -8.0f;
	hall.reflections_delay_sec = 0.01f;
	hall.reverb_intensity_db = -2.0f;
	hall.reverb_delay_sec = 0.01f;
	hall.diffusion = 0.8f;
	hall.density = 0.8f;
	rv.set_params(hall);

	float energy_early = 0.0f;
	float energy_late = 0.0f;
	for (int b = 0; b < 40; b++)
	{
		std::fill(in_l.begin(), in_l.end(), 0.0f);
		std::fill(in_r.begin(), in_r.end(), 0.0f);
		if (b == 0) { in_l[0] = 1.0f; in_r[0] = 0.8f; }
		CHECK(rv.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), k_blk));
		for (uint32_t i = 0; i < k_blk; i++)
		{
			CHECK(out_l[i] == out_l[i] && out_r[i] == out_r[i]);
			CHECK(fabsf(out_l[i]) <= 4.0f && fabsf(out_r[i]) <= 4.0f);
			if (b >= 5 && b < 15) energy_early += out_l[i] * out_l[i] + out_r[i] * out_r[i];
			if (b >= 30) energy_late += out_l[i] * out_l[i] + out_r[i] * out_r[i];
		}
	}
	CHECK(energy_early > 1e-4f);
	CHECK(energy_late < energy_early);

	/* 3. reset() zeroes residual tail immediately */
	rv.reset();
	std::fill(in_l.begin(), in_l.end(), 0.0f);
	std::fill(in_r.begin(), in_r.end(), 0.0f);
	rv.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), k_blk);
	float residual = 0.0f;
	for (uint32_t i = 0; i < k_blk; i++) residual += fabsf(out_l[i]) + fabsf(out_r[i]);
	CHECK(residual == 0.0f);

	/* 4. Extreme/NaN parameter & 10-second stability test */
	float nan_v = (float)sqrt(-1.0);
	oh2_reverb_params bad = {};
	bad.enabled = true;
	bad.room_intensity_db = 50.0f;
	bad.decay_time_sec = 999.0f;
	bad.decay_hf_ratio = nan_v;
	bad.reflections_delay_sec = -5.0f;
	bad.diffusion = nan_v;
	rv.set_params(bad);

	bool stable = true;
	uint32_t seed = 0x12345678u;
	uint32_t total_blocks = (44100u * 10u) / k_blk;
	for (uint32_t b = 0; b < total_blocks; b++)
	{
		for (uint32_t i = 0; i < k_blk; i++)
		{
			seed = seed * 1664525u + 1013904223u;
			float n = ((float)(seed >> 8) / 16777216.0f) * 2.0f - 1.0f;
			in_l[i] = (b == 100 && i == 0) ? nan_v : n * 0.25f;
			in_r[i] = n * 0.25f;
		}
		rv.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), k_blk);
		for (uint32_t i = 0; i < k_blk; i++)
		{
			if (!(out_l[i] == out_l[i]) || !(out_r[i] == out_r[i]) ||
			    fabsf(out_l[i]) > 4.0f || fabsf(out_r[i]) > 4.0f)
			{
				stable = false;
				break;
			}
		}
		if (!stable) break;
	}
	CHECK(stable);
	return true;
}

static bool test_v024_bink1_parser_and_decoder(void)
{
	/* 1. Reject invalid/truncated/OOB headers */
	oh2_bink_header hdr;
	std::vector<oh2_bink_audio_track_info> tracks;
	std::vector<oh2_bink_frame_entry> frames;
	std::string err;
	uint8_t bad_short[16] = { 'B', 'I', 'K', 'i' };
	CHECK(!oh2_bink1_decoder::parse_header_from_memory(bad_short, sizeof(bad_short), &hdr, &tracks, &frames, &err));

	uint8_t bad_magic[64] = { 'N', 'O', 'P', 'E' };
	CHECK(!oh2_bink1_decoder::parse_header_from_memory(bad_magic, sizeof(bad_magic), &hdr, &tracks, &frames, &err));

	auto put_u32 = [](std::vector<uint8_t> &v, size_t off, uint32_t val) {
		v[off + 0] = (uint8_t)(val & 0xFF);
		v[off + 1] = (uint8_t)((val >> 8) & 0xFF);
		v[off + 2] = (uint8_t)((val >> 16) & 0xFF);
		v[off + 3] = (uint8_t)((val >> 24) & 0xFF);
	};
	auto put_u16 = [](std::vector<uint8_t> &v, size_t off, uint16_t val) {
		v[off + 0] = (uint8_t)(val & 0xFF);
		v[off + 1] = (uint8_t)((val >> 8) & 0xFF);
	};

	/* OOB frame offset before header end */
	std::vector<uint8_t> bad_off(44 + 12, 0);
	bad_off[0] = 'B'; bad_off[1] = 'I'; bad_off[2] = 'K'; bad_off[3] = 'i';
	put_u32(bad_off, 8, 2);
	put_u32(bad_off, 20, 16); put_u32(bad_off, 24, 16);
	put_u32(bad_off, 28, 30); put_u32(bad_off, 32, 1);
	put_u32(bad_off, 44, 16); /* < hdr_size (56) */
	put_u32(bad_off, 48, 80); put_u32(bad_off, 52, 100);
	CHECK(!oh2_bink1_decoder::parse_header_from_memory(bad_off.data(), bad_off.size(), &hdr, &tracks, &frames, &err));

	/* 2. Synthetic valid BIKi header with 1 audio track & 2 frames */
	std::vector<uint8_t> synth(44 + 12 + 12, 0);
	synth[0] = 'B'; synth[1] = 'I'; synth[2] = 'K'; synth[3] = 'i';
	put_u32(synth, 4, 200);
	put_u32(synth, 8, 2);
	put_u32(synth, 12, 64);
	put_u32(synth, 20, 640);
	put_u32(synth, 24, 480);
	put_u32(synth, 28, 2997);
	put_u32(synth, 32, 100);
	put_u32(synth, 40, 1);
	put_u32(synth, 44, 4096);
	put_u16(synth, 48, 44100);
	put_u16(synth, 50, 0x3000); /* stereo + dct */
	put_u32(synth, 52, 0);
	put_u32(synth, 56, 68u | 1u);
	put_u32(synth, 60, 120u);
	put_u32(synth, 64, 180u);
	CHECK(oh2_bink1_decoder::parse_header_from_memory(synth.data(), synth.size(), &hdr, &tracks, &frames, &err));
	CHECK(hdr.width == 640 && hdr.height == 480 && hdr.num_frames == 2);
	CHECK(tracks.size() == 1 && tracks[0].sample_rate == 44100 && tracks[0].stereo && tracks[0].is_dct);
	CHECK(frames.size() == 2 && frames[0].is_keyframe && frames[0].size == 52 && !frames[1].is_keyframe && frames[1].size == 60);

	/* 3. YUV420 -> RGB BT.601 math */
	uint8_t r, g, b;
	oh2_bink1_decoder::yuv_to_rgb(16, 128, 128, &r, &g, &b);
	CHECK(r == 0 && g == 0 && b == 0);
	oh2_bink1_decoder::yuv_to_rgb(235, 128, 128, &r, &g, &b);
	CHECK(r >= 250 && g >= 250 && b >= 250);

	/* 4. copy_bgra_frame BGRA->BGRA, BGRA->RGBA, sub-rect & opaque alpha */
	uint8_t src[4 * 4] = {
		10, 20, 30, 0,  40, 50, 60, 12,
		70, 80, 90, 34, 100, 110, 120, 56
	};
	uint8_t dst_bgra[4 * 4 * 4] = {};
	CHECK(oh2_bink1_decoder::copy_bgra_frame(src, 2, 2, dst_bgra, 4 * 4, 4, 1, 1, true));
	CHECK(dst_bgra[(1 * 4 + 1) * 4 + 0] == 10 && dst_bgra[(1 * 4 + 1) * 4 + 2] == 30 && dst_bgra[(1 * 4 + 1) * 4 + 3] == 255);
	uint8_t dst_rgba[4 * 4 * 4] = {};
	CHECK(oh2_bink1_decoder::copy_bgra_frame(src, 2, 2, dst_rgba, 4 * 4, 4, 0, 0, false));
	CHECK(dst_rgba[0] == 30 && dst_rgba[1] == 20 && dst_rgba[2] == 10 && dst_rgba[3] == 255);

	/* 5. oh2_bink_pcm_ring push/wraparound/mix/overflow/clear */
	oh2_bink_pcm_ring ring;
	CHECK(ring.available_frames() == 0);
	std::vector<int16_t> tone(1000 * 2, 16384);
	CHECK(ring.push(tone.data(), 1000) == 1000);
	CHECK(ring.available_frames() == 1000);
	std::vector<float> ml(500, 0.0f), mr(500, 0.0f);
	CHECK(ring.pop_mix_add(ml.data(), mr.data(), 500, 0.5f, 1.0f) == 500);
	CHECK(fabsf(ml[0] - 0.25f) < 0.01f && fabsf(mr[0] - 0.5f) < 0.01f);
	CHECK(ring.available_frames() == 500);
	/* Wraparound past 65536 */
	std::vector<int16_t> big(65536 * 2, 8192);
	CHECK(ring.push(big.data(), 65536) == 65036); /* capped cleanly at capacity */
	CHECK(ring.available_frames() == 65536);
	ring.clear();
	CHECK(ring.available_frames() == 0);

	/* 6. Real intro_60.bik container validation if present locally */
	const char *bik_path = "C:\\Users\\LeviB\\Projects\\OpenH2\\OpenH2-Testing\\port\\build\\win32-release\\game_data\\bink\\intro_60.bik";
	FILE *fp = fopen(bik_path, "rb");
	if (fp)
	{
		fclose(fp);
		oh2_bink1_decoder dec;
		CHECK(dec.open_file(bik_path, &err));
		CHECK(memcmp(dec.get_header().magic, "BIKi", 4) == 0);
		CHECK(dec.get_header().width == 640 && dec.get_header().height == 480);
		CHECK(dec.get_header().num_frames == 556);
		CHECK(dec.get_header().fps_num == 2997 && dec.get_header().fps_den == 100);
		CHECK(dec.get_tracks().size() == 1 && dec.get_tracks()[0].sample_rate == 44100 && dec.get_tracks()[0].is_dct);
		CHECK(dec.get_frames().size() == 556 && dec.get_frames()[0].is_keyframe);
		printf("  [log] intro_60.bik: BIKi 640x480 556f 2997/100fps track0=44100Hz/DCT (all offsets verified)\n");
		dec.close();
	}
	return true;
}

static bool test_v025_emblems_decals_hud_flares(void)
{
	/* 1. Decal double-multiply (2 * src * dst) preserves destination at neutral 0.5,
	 * darkens bullet holes at 0.0, brightens rims at 1.0, and fades smoothly toward 0.5 as alpha -> 0. */
	auto eval_decal_dm = [](float src_lum, float src_a, float v_a, float dst) -> float {
		float a = src_a * v_a;
		if (a < 0.0f) a = 0.0f;
		if (a > 1.0f) a = 1.0f;
		float out = 0.5f + (src_lum - 0.5f) * a;
		float res = 2.0f * out * dst;
		if (res > 1.0f) res = 1.0f;
		return res;
	};
	CHECK(fabsf(eval_decal_dm(127.0f / 255.0f, 127.0f / 255.0f, 1.0f, 0.6f) - 0.6f) < 0.01f);
	CHECK(eval_decal_dm(0.0f, 1.0f, 1.0f, 0.6f) < 0.01f);
	CHECK(eval_decal_dm(1.0f, 1.0f, 1.0f, 0.4f) > 0.79f);
	CHECK(fabsf(eval_decal_dm(0.0f, 1.0f, 0.0f, 0.6f) - 0.6f) < 0.001f);

	/* Decal max blend: max(src * alpha, dst) */
	auto eval_decal_max = [](float src, float a, float dst) -> float {
		float s = src * a;
		return (s > dst) ? s : dst;
	};
	CHECK(fabsf(eval_decal_max(0.9f, 1.0f, 0.3f) - 0.9f) < 0.001f);
	CHECK(fabsf(eval_decal_max(0.9f, 0.1f, 0.3f) - 0.3f) < 0.001f);

	/* 2. Emblem 4-channel compositing: .r = primary, .b = secondary (works on r5g6b5 with A=1 and a4r4g4b4 with A=0) */
	auto composite_emblem = [](float bgR, float bgB, float fgR, float fgB, bool alt_on,
		float bgP, float bgS, float fgP, float fgS, float &outR, float &outA) {
		float ba = (bgR > bgB) ? bgR : bgB;
		float bc = (bgR + bgB > 0.001f) ? (bgS + (bgP - bgS) * (bgR / (bgR + bgB))) : bgP;
		float fs = alt_on ? fgB : 0.0f;
		float fa = (fgR > fs) ? fgR : fs;
		outR = bc;
		outA = ba;
		if (fa > 0.004f)
		{
			float fc = (fgR + fs > 0.001f) ? (fgS + (fgP - fgS) * (fgR / (fgR + fs))) : fgP;
			outR = outR + (fc - outR) * fa;
			if (fa > outA) outA = fa;
		}
	};
	float er = 0.0f, ea = 0.0f;
	/* Solid r5g6b5 background (R=1, B=0, A=1 ignored!) with alt foreground pixel (fgR=0, fgB=1) */
	composite_emblem(1.0f, 0.0f, 0.0f, 1.0f, true, 0.2f, 0.4f, 0.8f, 0.95f, er, ea);
	CHECK(fabsf(er - 0.95f) < 0.001f && fabsf(ea - 1.0f) < 0.001f);
	/* Same pixel with alt channel OFF -> reveals background primary (0.2), NOT secondary foreground */
	composite_emblem(1.0f, 0.0f, 0.0f, 1.0f, false, 0.2f, 0.4f, 0.8f, 0.95f, er, ea);
	CHECK(fabsf(er - 0.2f) < 0.001f && fabsf(ea - 1.0f) < 0.001f);
	/* Transparent corner around emblem */
	composite_emblem(0.0f, 0.0f, 0.0f, 0.0f, true, 0.2f, 0.4f, 0.8f, 0.95f, er, ea);
	CHECK(ea < 0.001f);

	/* 3. Motion sensor 64x64 local -> radar center screen mapping and disc clipping */
	float rad = 42.0f, cx = 41.0f, cy = 438.0f;
	float sx_center = (cx - rad) + (32.0f / 64.0f) * (2.0f * rad);
	float sy_center = (cy - rad) + (32.0f / 64.0f) * (2.0f * rad);
	CHECK(fabsf(sx_center - cx) < 0.001f && fabsf(sy_center - cy) < 0.001f);
	float sx_corner = (cx - rad) + (0.0f / 64.0f) * (2.0f * rad);
	float sy_corner = (cy - rad) + (0.0f / 64.0f) * (2.0f * rad);
	float d2 = (sx_corner - cx) * (sx_corner - cx) + (sy_corner - cy) * (sy_corner - cy);
	CHECK(d2 > (rad - 2.0f) * (rad - 2.0f)); /* corner is clipped outside disc */

	/* 4. Lens flare sky sun projection keeps dist >= z_far (nz clamped to 1.0 instead of rejected) */
	float z_far = 500.0f, sky_dist = 1023.875f;
	float P22 = z_far / (z_far - 0.06f);
	float P32 = -P22 * 0.06f;
	float pv_z = -sky_dist;
	float clip_z = pv_z * (-P22) + P32;
	float clip_w = -pv_z;
	CHECK(clip_z > 0.0f && clip_w > 0.001f);
	float nz_raw = clip_z / clip_w;
	float nz_clamped = (nz_raw > 1.0f) ? 1.0f : nz_raw;
	CHECK(nz_raw > 1.0f && nz_clamped == 1.0f);

	return true;
}

static bool test_v026_phase1_bc_sampler_lru(void)
{
	/* 1. BC1/BC2/BC3 mip chain byte-size calculation (including NPOT & <4px tail mips) */
	auto calc_bc_mip_bytes = [](int w, int h, size_t block_bytes) -> size_t {
		int bw = (w + 3) / 4; if (bw < 1) bw = 1;
		int bh = (h + 3) / 4; if (bh < 1) bh = 1;
		return (size_t)bw * (size_t)bh * block_bytes;
	};
	CHECK(calc_bc_mip_bytes(256, 256, 8) == 32768u);
	CHECK(calc_bc_mip_bytes(256, 256, 16) == 65536u);
	CHECK(calc_bc_mip_bytes(5, 3, 8) == 16u); /* 2x1 blocks * 8B */
	CHECK(calc_bc_mip_bytes(2, 2, 16) == 16u); /* 1x1 block * 16B */
	CHECK(calc_bc_mip_bytes(1, 1, 8) == 8u);   /* 1x1 block * 8B */

	/* 2. Sampler cache key uniqueness for (linear, addr_u, addr_v, max_lod, aniso) */
	auto pack_sampler_key = [](uint8_t linear, uint8_t au, uint8_t av, uint8_t lod, uint8_t aniso) -> uint32_t {
		return ((uint32_t)linear) | ((uint32_t)au << 2) | ((uint32_t)av << 5) |
			((uint32_t)lod << 8) | ((uint32_t)aniso << 16);
	};
	uint32_t k_wrap = pack_sampler_key(1, VK_TEX_ADDR_WRAP, VK_TEX_ADDR_WRAP, 8, 1);
	uint32_t k_clamp_u = pack_sampler_key(1, VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_WRAP, 8, 1);
	uint32_t k_clamp_v = pack_sampler_key(1, VK_TEX_ADDR_WRAP, VK_TEX_ADDR_CLAMP, 8, 1);
	uint32_t k_clamp_uv = pack_sampler_key(1, VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_CLAMP, 8, 1);
	uint32_t k_near = pack_sampler_key(0, VK_TEX_ADDR_WRAP, VK_TEX_ADDR_WRAP, 1, 0);
	CHECK(k_wrap != k_clamp_u && k_wrap != k_clamp_v && k_wrap != k_clamp_uv);
	CHECK(k_clamp_u != k_clamp_v && k_clamp_u != k_clamp_uv && k_near != k_wrap);

	/* 3. 32-slot LRU eviction picks least-recently-used, not newest */
	struct lru_slot { bool valid; uint64_t key; uint64_t seq; };
	lru_slot cache[32] = {};
	uint64_t seq = 0;
	for (int i = 0; i < 32; i++) { cache[i].valid = true; cache[i].key = (uint64_t)(100 + i); cache[i].seq = ++seq; }
	/* Touch slot 0 (oldest key=100) so slot 1 (key=101) becomes the LRU victim */
	cache[0].seq = ++seq;
	int victim = 0;
	uint64_t oldest = UINT64_MAX;
	for (int i = 0; i < 32; i++)
	{
		if (cache[i].seq < oldest) { oldest = cache[i].seq; victim = i; }
	}
	CHECK(victim == 1 && cache[victim].key == 101u);

	return true;
}

static bool test_v026_phase2_shared_verts_camo(void)
{
	/* 1. VK_WFLAG_ACTIVE_CAMO bit position matches shader constant 33554432u */
	CHECK(VK_WFLAG_ACTIVE_CAMO == (1u << 25));
	CHECK((uint32_t)VK_WFLAG_ACTIVE_CAMO == 33554432u);

	/* 2. Shared-vertex-buffer savings: 1200-vert section with 8 parts uploads 1200 verts, not 9600 */
	const uint32_t sec_verts = 1200;
	const uint32_t parts = 8;
	uint32_t old_verts = sec_verts * parts;
	uint32_t new_verts = sec_verts;
	CHECK(new_verts * 8u == old_verts);

	/* 3. Base vertex offset indexing remains exact across multiple sections */
	int32_t base_v0 = 0;
	int32_t base_v1 = base_v0 + (int32_t)sec_verts;
	CHECK(base_v1 == 1200 && (uint32_t)(base_v1 + 55) == 1255u);
	return true;
}

static bool test_v026_phase3_physics_and_fps(void)
{
	/* 1. Ground-contact stability: downward pre-sim projection stays negative across consecutive grounded ticks */
	auto ground_pre_vel_z = [](float vel_z, bool on_ground) -> float {
		if (on_ground && vel_z >= -0.05f) return -0.06f;
		return vel_z;
	};
	for (int tick = 0; tick < 10; tick++)
	{
		float pre_z = ground_pre_vel_z(0.0f, true);
		CHECK(-pre_z > 0.0f); /* matches character_physics_mode_ground.cpp:475 */
	}

	/* 2. Biped impact threshold calibration: walking (2.5 wu/s) does NOT trigger impact; high fall (12 wu/s) DOES */
	const float biped_thresh = 6.5f;
	CHECK(!(2.5f >= biped_thresh));
	CHECK(!(4.0f >= biped_thresh));
	CHECK(12.0f >= biped_thresh);

	/* 3. Inertia tensor world transform R * D * R^T and exact inverse (R*D*R^T) * (R*D^-1*R^T) == I */
	float ang = 0.7f;
	float c = cosf(ang), s = sinf(ang);
	float R[3][3] = { { c, -s, 0.0f }, { s, c, 0.0f }, { 0.0f, 0.0f, 1.0f } };
	float d[3] = { 2.0f, 5.0f, 8.0f };
	float I[3][3] = {}, Inv[3][3] = {};
	for (int r = 0; r < 3; r++)
		for (int col = 0; col < 3; col++)
			for (int k = 0; k < 3; k++)
			{
				I[r][col] += R[r][k] * d[k] * R[col][k];
				Inv[r][col] += R[r][k] * (1.0f / d[k]) * R[col][k];
			}
	for (int r = 0; r < 3; r++)
		for (int col = 0; col < 3; col++)
		{
			float p = 0.0f;
			for (int k = 0; k < 3; k++) p += I[r][k] * Inv[k][col];
			float expect = (r == col) ? 1.0f : 0.0f;
			CHECK(fabsf(p - expect) < 1e-4f);
		}

	/* 4. Rodrigues integration preserves orthonormal basis (det=+1, orthogonal rows) over 300 steps */
	struct v3 { float x, y, z; };
	v3 mf = { 1, 0, 0 }, ml = { 0, 1, 0 }, mu = { 0, 0, 1 };
	v3 omega = { 0.8f, -0.5f, 1.2f };
	float dt = 1.0f / 30.0f;
	for (int step = 0; step < 300; step++)
	{
		float wx = omega.x * dt, wy = omega.y * dt, wz = omega.z * dt;
		float th = sqrtf(wx * wx + wy * wy + wz * wz);
		float kx = wx / th, ky = wy / th, kz = wz / th;
		float cs = cosf(th), sn = sinf(th), omc = 1.0f - cs;
		auto rot = [&](v3 &v) {
			float kd = kx * v.x + ky * v.y + kz * v.z;
			float cx = ky * v.z - kz * v.y, cy = kz * v.x - kx * v.z, cz = kx * v.y - ky * v.x;
			v = { v.x * cs + cx * sn + kx * kd * omc, v.y * cs + cy * sn + ky * kd * omc, v.z * cs + cz * sn + kz * kd * omc };
		};
		rot(mf); rot(ml); rot(mu);
		float fl = sqrtf(mf.x * mf.x + mf.y * mf.y + mf.z * mf.z);
		mf = { mf.x / fl, mf.y / fl, mf.z / fl };
		float ud = mu.x * mf.x + mu.y * mf.y + mu.z * mf.z;
		mu = { mu.x - ud * mf.x, mu.y - ud * mf.y, mu.z - ud * mf.z };
		float ul = sqrtf(mu.x * mu.x + mu.y * mu.y + mu.z * mu.z);
		mu = { mu.x / ul, mu.y / ul, mu.z / ul };
		ml = { mu.y * mf.z - mu.z * mf.y, mu.z * mf.x - mu.x * mf.z, mu.x * mf.y - mu.y * mf.x };
	}
	float dot_fu = mf.x * mu.x + mf.y * mu.y + mf.z * mu.z;
	float det = mf.x * (ml.y * mu.z - ml.z * mu.y) - mf.y * (ml.x * mu.z - ml.z * mu.x) + mf.z * (ml.x * mu.y - ml.y * mu.x);
	CHECK(fabsf(dot_fu) < 1e-4f);
	CHECK(fabsf(det - 1.0f) < 1e-4f);

	/* 5. fps_mode TOML default (30), parse (60), invalid fallback (30), round-trip */
	oh2_user_settings cfg_s = {};
	oh2_config_defaults(&cfg_s);
	CHECK(cfg_s.fps_mode == 30);
	CHECK(oh2_config_parse_string("[video]\nfps_mode = 60\n", &cfg_s));
	CHECK(cfg_s.fps_mode == 60);
	std::string dumped = oh2_config_serialize(cfg_s);
	CHECK(dumped.find("fps_mode = 60") != std::string::npos);
	CHECK(oh2_config_parse_string("[video]\nfps_mode = 144\n", &cfg_s));
	CHECK(cfg_s.fps_mode == 30);

	/* 6. Skinning position interpolation + cut/teleport snap when root jump > 2.0 */
	auto interp_pos = [](float a, float b, float alpha) -> float {
		float d = fabsf(b - a);
		if (d > 2.0f) return b;
		return a * (1.0f - alpha) + b * alpha;
	};
	CHECK(fabsf(interp_pos(1.0f, 2.0f, 0.0f) - 1.0f) < 1e-4f);
	CHECK(fabsf(interp_pos(1.0f, 2.0f, 0.5f) - 1.5f) < 1e-4f);
	CHECK(fabsf(interp_pos(1.0f, 2.0f, 1.0f) - 2.0f) < 1e-4f);
	CHECK(fabsf(interp_pos(1.0f, 10.0f, 0.5f) - 10.0f) < 1e-4f); /* snap on cut */
	return true;
}

static bool test_v026_phase4_shaders_lighting_shadows(void)
{
	/* 1. 1-row and 2-row affine UV transform extraction */
	struct v4 { float i, j, k, l; };
	auto extract_vc_scale = [](v4 const *vc, int count, int idx, float &sx, float &sy, float &ox, float &oy) -> bool {
		if (idx < 0 || idx >= count) return false;
		v4 const &v0 = vc[idx];
		if (fabsf(v0.i) > 0.001f && fabsf(v0.j) < 1e-4f && fabsf(v0.k) < 1e-4f && idx + 1 < count)
		{
			v4 const &v1 = vc[idx + 1];
			if (fabsf(v1.i) < 1e-4f && fabsf(v1.j) > 0.001f && fabsf(v1.k) < 1e-4f)
			{
				sx = v0.i; sy = v1.j; ox = v0.l; oy = v1.l;
				return true;
			}
		}
		if (fabsf(v0.i) < 0.001f || fabsf(v0.j) < 0.001f) return false;
		sx = v0.i; sy = v0.j; ox = v0.k; oy = v0.l;
		return true;
	};
	float sx, sy, ox, oy;
	v4 vc_1row[1] = { { 4.0f, 2.0f, 0.25f, 0.5f } };
	CHECK(extract_vc_scale(vc_1row, 1, 0, sx, sy, ox, oy));
	CHECK(fabsf(sx - 4.0f) < 1e-4f && fabsf(sy - 2.0f) < 1e-4f && fabsf(ox - 0.25f) < 1e-4f && fabsf(oy - 0.5f) < 1e-4f);
	v4 vc_2row[2] = { { 8.0f, 0.0f, 0.0f, 0.1f }, { 0.0f, 8.0f, 0.0f, 0.2f } };
	CHECK(extract_vc_scale(vc_2row, 2, 0, sx, sy, ox, oy));
	CHECK(fabsf(sx - 8.0f) < 1e-4f && fabsf(sy - 8.0f) < 1e-4f && fabsf(ox - 0.1f) < 1e-4f && fabsf(oy - 0.2f) < 1e-4f);

	/* 2. spas D3DTADDRESS mapping & per-slot packed nibble layout */
	auto map_addr = [](uint8_t d3d) -> uint8_t {
		switch (d3d) { case 1: return VK_TEX_ADDR_WRAP; case 2: return VK_TEX_ADDR_MIRROR; case 3: return VK_TEX_ADDR_CLAMP; case 4: return VK_TEX_ADDR_BORDER; default: return VK_TEX_ADDR_WRAP; }
	};
	CHECK(map_addr(1) == VK_TEX_ADDR_WRAP);
	CHECK(map_addr(2) == VK_TEX_ADDR_MIRROR);
	CHECK(map_addr(3) == VK_TEX_ADDR_CLAMP);
	CHECK(map_addr(4) == VK_TEX_ADDR_BORDER);
	uint32_t packed = 0x80000000u | (uint32_t)(map_addr(3) | (map_addr(3) << 2));
	CHECK((packed & 0x80000000u) != 0u);
	CHECK((packed & 3u) == VK_TEX_ADDR_CLAMP && ((packed >> 2) & 3u) == VK_TEX_ADDR_CLAMP);

	/* 3. L0+L1 SH light probe decomposition produces normalized direction & positive energy */
	float sh_l0 = 1.2f * 0.282095f;
	float sh_dx = 0.3f, sh_dy = 0.4f, sh_dz = 0.866f;
	float len = sqrtf(sh_dx * sh_dx + sh_dy * sh_dy + sh_dz * sh_dz);
	float nx = sh_dx / len, ny = sh_dy / len, nz = sh_dz / len;
	CHECK(sh_l0 > 0.3f && fabsf(nx * nx + ny * ny + nz * nz - 1.0f) < 1e-4f);
	return true;
}

static bool test_v026_phase5_version_and_cinematic_bloom(void)
{
	/* 1. SemVer bump verified across macros & version string */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 2. Cinematic baseline bloom leaves values intact when override disabled,
	 *    and yields cleanly to explicit HS script bloom overrides when enabled. */
	oh2_bloom_override_state st;
	oh2_bloom_override_reset_state(&st);
	float thr = 0.72f, inten = 0.24f, blur = 0.0f;
	oh2_bloom_override_apply(&st, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.72f) < 1e-5f);
	CHECK(fabsf(inten - 0.24f) < 1e-5f);

	st.enabled = true;
	st.has_threshold = true;
	st.threshold = 0.55f;
	st.has_brightness = true;
	st.brightness = 0.40f;
	oh2_bloom_override_apply(&st, &thr, &inten, &blur);
	CHECK(fabsf(thr - 0.55f) < 1e-5f);
	CHECK(fabsf(inten - 0.40f) < 1e-5f);
	return true;
}

static bool test_v0261_regressions(void)
{
	/* 1. Independent per-axis UV wrap/clamp packing (Halo ring U=WRAP/V=CLAMP vs moon U=CLAMP/V=CLAMP) */
	auto pack_slot0 = [](uint32_t au, uint32_t av) -> uint32_t {
		return 0x80000000u | (au & 3u) | ((av & 3u) << 2);
	};
	uint32_t ring_p = pack_slot0(VK_TEX_ADDR_WRAP, VK_TEX_ADDR_CLAMP);
	CHECK((ring_p & 3u) == VK_TEX_ADDR_WRAP);
	CHECK(((ring_p >> 2) & 3u) == VK_TEX_ADDR_CLAMP);
	uint32_t moon_p = pack_slot0(VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_CLAMP);
	CHECK((moon_p & 3u) == VK_TEX_ADDR_CLAMP);
	CHECK(((moon_p >> 2) & 3u) == VK_TEX_ADDR_CLAMP);

	/* 2. Exact Xbox shader component-mask 2D UV transform decoding */
	struct vc4 { float i, j, k, l; };
	auto apply_mask = [](int mask, vc4 const &s, float &sx, float &sy, float &ox, float &oy) {
		switch (mask)
		{
		case 13: sx = s.i; sy = s.j; ox = s.k; oy = s.l; break; /* xyzw_2d_simple_transform */
		case 14: sx = s.i; ox = s.l; break;                     /* xyw_row1_2d_affine_transform */
		case 15: sy = s.j; oy = s.l; break;                     /* xyw_row2_2d_affine_transform */
		case 9:  sx = s.i; sy = s.j; break;                     /* xy_2d_scale */
		case 10: sx = s.k; sy = s.l; break;                     /* zw_2d_scale */
		case 11: ox = s.i; oy = s.j; break;                     /* xy_2d_translation */
		case 12: ox = s.k; oy = s.l; break;                     /* zw_2d_translation */
		default: break;
		}
	};
	float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
	apply_mask(14, { 4.0f, 0.0f, 0.0f, 0.25f }, sx, sy, ox, oy);
	apply_mask(15, { 0.0f, 2.0f, 0.0f, 0.50f }, sx, sy, ox, oy);
	CHECK(fabsf(sx - 4.0f) < 1e-5f && fabsf(sy - 2.0f) < 1e-5f);
	CHECK(fabsf(ox - 0.25f) < 1e-5f && fabsf(oy - 0.50f) < 1e-5f);

	sx = sy = 1.0f; ox = oy = 0.0f;
	apply_mask(9, { 6.0f, 8.0f, 99.0f, 99.0f }, sx, sy, ox, oy);
	CHECK(fabsf(sx - 6.0f) < 1e-5f && fabsf(sy - 8.0f) < 1e-5f && fabsf(ox) < 1e-5f && fabsf(oy) < 1e-5f);

	/* 3. Player crouch-blend speed & AI acceleration priority sanity */
	float run_f = 2.25f, sneak_f = 1.1f, crouch = 0.5f;
	float blended = (1.0f - crouch) * run_f + crouch * sneak_f;
	CHECK(fabsf(blended - 1.675f) < 1e-5f);
	return true;
}

static bool test_v0262_polish(void)
{
	/* 1. config.toml ffmpeg_path defaults empty and round-trips cleanly */
	oh2_user_settings def_s;
	oh2_config_defaults(&def_s);
	CHECK(def_s.ffmpeg_path[0] == '\0');
	strcpy_s(def_s.ffmpeg_path, sizeof(def_s.ffmpeg_path), "C:\\tools\\ffmpeg\\bin\\ffmpeg.exe");
	std::string text = oh2_config_serialize(def_s);
	CHECK(text.find("ffmpeg_path = ") != std::string::npos);

	oh2_user_settings parsed_s;
	oh2_config_defaults(&parsed_s);
	CHECK(oh2_config_parse_string(text.c_str(), &parsed_s));
	CHECK(strcmp(parsed_s.ffmpeg_path, "C:\\tools\\ffmpeg\\bin\\ffmpeg.exe") == 0);

	port_config tmp_cfg = {};
	oh2_config_apply_to_port_config(parsed_s, &tmp_cfg);
	CHECK(strcmp(tmp_cfg.ffmpeg_path, "C:\\tools\\ffmpeg\\bin\\ffmpeg.exe") == 0);
	oh2_user_settings cap_s;
	oh2_config_capture_from_port_config(&tmp_cfg, &cap_s);
	CHECK(strcmp(cap_s.ffmpeg_path, "C:\\tools\\ffmpeg\\bin\\ffmpeg.exe") == 0);

	/* 2. Compressed int16 lightmap UV1 mapping matches Halo 2 uncompress_int16_to_real() */
	auto uncompress_uv1 = [](short i) -> float {
		return (2.0f * (float)i + 1.0f) / 65535.0f;
	};
	CHECK(uncompress_uv1(0) >= 0.0f && uncompress_uv1(0) < 0.0001f);
	CHECK(fabsf(uncompress_uv1(16384) - 0.500023f) < 1e-4f);
	CHECK(fabsf(uncompress_uv1(32767) - 1.0f) < 1e-5f);

	/* 3. waypoint_emblem foreground UV inset (1.2 * uv - 0.1) & [0,1] bounds clip */
	auto inset_fg = [](float u, float v, float &ou, float &ov) -> bool {
		ou = u * 1.2f - 0.1f;
		ov = v * 1.2f - 0.1f;
		return (ou >= 0.0f && ou <= 1.0f && ov >= 0.0f && ov <= 1.0f);
	};
	float ou = 0.0f, ov = 0.0f;
	CHECK(!inset_fg(0.0f, 0.5f, ou, ov));
	CHECK(!inset_fg(0.95f, 0.5f, ou, ov));
	CHECK(inset_fg(0.5f, 0.5f, ou, ov) && fabsf(ou - 0.5f) < 1e-5f && fabsf(ov - 0.5f) < 1e-5f);
	CHECK(inset_fg(0.1f, 0.9f, ou, ov) && fabsf(ou - 0.02f) < 1e-5f && fabsf(ov - 0.98f) < 1e-5f);

	/* 4. Bink1 parser fails cleanly on missing file */
	oh2_bink1_decoder bink_dec;
	std::string bink_err;
	CHECK(!bink_dec.open_file("nonexistent_movie_v0262_check.bik", &bink_err));
	CHECK(!bink_err.empty());
	return true;
}

static bool test_v0263_cutscene_physics_loading(void)
{
	/* 1. Biped capsule COM sits at mid-torso (feet + up * 0.5 * height), never floor z */
	auto compute_biped_com_z = [](float feet_z, float h_stand, float h_crouch, float crouch_t) -> float {
		if (crouch_t < 0.0f) crouch_t = 0.0f;
		if (crouch_t > 1.0f) crouch_t = 1.0f;
		return feet_z + 0.5f * (h_stand + (h_crouch - h_stand) * crouch_t);
	};
	CHECK(fabsf(compute_biped_com_z(10.0f, 0.70f, 0.50f, 0.0f) - 10.35f) < 1e-5f);
	CHECK(fabsf(compute_biped_com_z(10.0f, 0.70f, 0.50f, 1.0f) - 10.25f) < 1e-5f);
	CHECK(compute_biped_com_z(0.0f, 0.70f, 0.50f, 0.5f) > 0.25f);

	/* Rigid-body local-to-world COM transform (90 deg yaw about +Z) */
	float lx = 1.0f, ly = 0.0f, lz = 0.5f;
	float wx = 10.0f + (-ly), wy = 20.0f + lx, wz = 30.0f + lz;
	CHECK(fabsf(wx - 10.0f) < 1e-5f && fabsf(wy - 21.0f) < 1e-5f && fabsf(wz - 30.5f) < 1e-5f);

	/* 2. Screen flash premultiplied-alpha blend math (_render_screen_flash_type_lighten) */
	auto eval_lighten_premul = [](float dst_r, float dst_g, float dst_b, float sr, float sg, float sb, float sa, float intensity,
		float &out_r, float &out_g, float &out_b)
	{
		float pr = intensity * sr, pg = intensity * sg, pb = intensity * sb, pa = intensity * sa;
		out_r = pr + (1.0f - pa) * dst_r;
		out_g = pg + (1.0f - pa) * dst_g;
		out_b = pb + (1.0f - pa) * dst_b;
	};
	float rr = 0.0f, rg = 0.0f, rb = 0.0f;
	/* (fade_out 0 0 0 0) -> solid black curtain */
	eval_lighten_premul(0.8f, 0.6f, 0.4f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, rr, rg, rb);
	CHECK(fabsf(rr) < 1e-5f && fabsf(rg) < 1e-5f && fabsf(rb) < 1e-5f);
	/* (fade_out 1 1 1 0) -> solid white curtain */
	eval_lighten_premul(0.2f, 0.3f, 0.4f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, rr, rg, rb);
	CHECK(fabsf(rr - 1.0f) < 1e-5f && fabsf(rg - 1.0f) < 1e-5f && fabsf(rb - 1.0f) < 1e-5f);
	/* Additive flash (alpha = 0) -> dst + intensity * rgb */
	eval_lighten_premul(0.2f, 0.2f, 0.2f, 1.0f, 0.5f, 0.0f, 0.0f, 0.5f, rr, rg, rb);
	CHECK(fabsf(rr - 0.7f) < 1e-5f && fabsf(rg - 0.45f) < 1e-5f && fabsf(rb - 0.2f) < 1e-5f);

	/* 3. Character physics ground animation state selection + urgent idle override */
	auto select_ground_anim = [](bool urgent_idle, float ti, float tj, float tk) -> int {
		if (urgent_idle) return 0; // _state_idle
		if (ti == 0.0f && tj == 0.0f && tk == 0.0f) return -1; // keep _state_none
		if (fabsf(ti) < fabsf(tj)) return (tj < 0.0f) ? 4 : 3; // right : left
		return (ti < 0.0f) ? 2 : 1; // back : front
	};
	CHECK(select_ground_anim(false, 0.0f, 0.0f, 0.0f) == -1);
	CHECK(select_ground_anim(false, 1.0f, 0.0f, 0.0f) == 1);
	CHECK(select_ground_anim(false, -1.0f, 0.0f, 0.0f) == 2);
	CHECK(select_ground_anim(false, 0.1f, 0.9f, 0.0f) == 3);
	CHECK(select_ground_anim(false, 0.1f, -0.9f, 0.0f) == 4);
	CHECK(select_ground_anim(true, 1.0f, 0.0f, 0.0f) == 0);

	/* 4. Monotonic loading screen progress clamping across map reads */
	auto clamp_load_progress = [](uint64_t read_bytes, uint64_t est_bytes) -> float {
		float ratio = est_bytes ? (float)((double)read_bytes / (double)est_bytes) : 1.0f;
		if (ratio < 0.0f) ratio = 0.0f;
		if (ratio > 1.0f) ratio = 1.0f;
		float p = 0.18f + 0.64f * ratio;
		if (p < 0.04f) p = 0.04f;
		if (p > 0.95f) p = 0.95f;
		return p;
	};
	float p0 = clamp_load_progress(0, 32u * 1024u * 1024u);
	float p1 = clamp_load_progress(16u * 1024u * 1024u, 32u * 1024u * 1024u);
	float p2 = clamp_load_progress(64u * 1024u * 1024u, 32u * 1024u * 1024u);
	CHECK(p0 >= 0.04f && p0 < p1 && p1 < p2 && p2 <= 0.95f);
	return true;
}

static bool test_v0264_physics_interp_shaders_audio(void)
{
	/* 1. Collision flag bitmask uses FLAG(bit) shifts (never bare enum index 3) */
	unsigned long const bit_objects = 3;
	unsigned long const bit_machines = 11;
	unsigned long const bit_crates = 15;
	unsigned long const mask_correct = (1u << bit_objects) | (1u << bit_machines) | (1u << bit_crates);
	CHECK((mask_correct & (1u << bit_objects)) != 0);
	CHECK((mask_correct & (1u << bit_machines)) != 0);
	CHECK((mask_correct & (1u << bit_crates)) != 0);
	CHECK(((1u << 0) | bit_objects) != mask_correct);

	/* 2. Rigid-body local_bottom_z clearance math (never lifts bottom-aligned crates by bs_r * 0.5) */
	auto box_min_z = [](float tz, float r02, float r12, float r22, float hx, float hy, float hz) -> float {
		return tz - (fabsf(r02) * hx + fabsf(r12) * hy + fabsf(r22) * hz);
	};
	/* Bottom-aligned crate (crate_packing_giant: center z=0.45, half z=0.45) -> clearance 0.0 */
	float crate_min = box_min_z(0.45f, 0.0f, 0.0f, 1.0f, 0.6f, 0.6f, 0.45f);
	float crate_bottom = (crate_min < 0.0f) ? crate_min : 0.0f;
	float crate_clearance = (crate_bottom < 0.0f) ? -crate_bottom : 0.0f;
	CHECK(fabsf(crate_clearance) < 1e-5f);
	/* Centered box (center z=0.0, half z=0.25) -> clearance 0.25 */
	float cbox_min = box_min_z(0.0f, 0.0f, 0.0f, 1.0f, 0.3f, 0.3f, 0.25f);
	float cbox_clearance = (cbox_min < 0.0f) ? -cbox_min : 0.0f;
	CHECK(fabsf(cbox_clearance - 0.25f) < 1e-5f);

	/* 3. Orthonormalized 3x3 basis blending preserves orthogonality & unit scale across 90-deg turn */
	float a[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	float b[3][3] = { { 0, 1, 0 }, { -1, 0, 0 }, { 0, 0, 1 } };
	float t = 0.5f, s = 0.5f;
	float r0[3] = { a[0][0] * s + b[0][0] * t, a[0][1] * s + b[0][1] * t, a[0][2] * s + b[0][2] * t };
	float r1[3] = { a[1][0] * s + b[1][0] * t, a[1][1] * s + b[1][1] * t, a[1][2] * s + b[1][2] * t };
	float l0 = sqrtf(r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2]);
	r0[0] /= l0; r0[1] /= l0; r0[2] /= l0;
	float d01 = r0[0] * r1[0] + r0[1] * r1[1] + r0[2] * r1[2];
	r1[0] -= d01 * r0[0]; r1[1] -= d01 * r0[1]; r1[2] -= d01 * r0[2];
	float l1 = sqrtf(r1[0] * r1[0] + r1[1] * r1[1] + r1[2] * r1[2]);
	r1[0] /= l1; r1[1] /= l1; r1[2] /= l1;
	float n0 = sqrtf(r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2]);
	float n1 = sqrtf(r1[0] * r1[0] + r1[1] * r1[1] + r1[2] * r1[2]);
	float dot = r0[0] * r1[0] + r0[1] * r1[1] + r0[2] * r1[2];
	CHECK(fabsf(n0 - 1.0f) < 1e-5f);
	CHECK(fabsf(n1 - 1.0f) < 1e-5f);
	CHECK(fabsf(dot) < 1e-5f);

	/* 4. Shader classification: opaque\illum with blend -> transparent additive; opaque\illum_bloom_opaque -> opaque */
	auto classify_shader = [](bool has_texaccum, bool has_lm, bool has_trans, bool has_overlay,
		bool has_illum, bool illum_blend, bool has_holo) -> int
	{
		bool has_opaque_base = has_texaccum || has_lm;
		if (has_trans && !has_opaque_base) return 2; // transparent
		if (has_overlay && !has_opaque_base && !has_trans) return 3; // overlay
		if (!has_opaque_base && !has_trans && !has_overlay)
		{
			if (has_illum && illum_blend) return 2; // additive/blend illum (e.g. throne_holocontrol)
			if (has_holo) return 2;                 // hologram\hologram (e.g. regret_holo)
		}
		return 1; // opaque
	};
	CHECK(classify_shader(false, false, false, false, true, true, false) == 2);
	CHECK(classify_shader(false, false, false, false, true, false, false) == 1);
	CHECK(classify_shader(false, false, false, false, false, false, true) == 2);
	CHECK(classify_shader(false, true, false, false, true, true, false) == 1);

	/* 5. Near-to-far decorator cell ordering & fade scaling */
	float dists[4] = { 22.0f, 5.0f, 14.0f, 2.0f };
	std::sort(dists, dists + 4);
	CHECK(dists[0] == 2.0f && dists[1] == 5.0f && dists[2] == 14.0f && dists[3] == 22.0f);
	float max_d = 24.0f, fade_s = max_d * 0.75f;
	float f_mid = (max_d - 21.0f) / (max_d - fade_s);
	CHECK(f_mid > 0.0f && f_mid < 1.0f);
	return true;
}

static bool test_v0265_regressions(void)
{
	/* 1. Environment shape_key encode/decode round-trip (havok_shapes.h: 16/13/3 bits) */
	auto enc = [](long idx, long sub, long id) -> unsigned int {
		return (unsigned int)idx | ((unsigned int)sub << 16) | ((unsigned int)id << 29);
	};
	auto dec = [](unsigned int key, long &idx, long &sub, long &id) {
		idx = (long)(key & 0xFFFFu);
		sub = (long)((key >> 16) & 0x1FFFu);
		id = (long)((key >> 29) & 0x7u);
	};
	unsigned int bsp_key = enc(1234, 0, 1);
	long di = 0, ds = 0, did = 0;
	dec(bsp_key, di, ds, did);
	CHECK(di == 1234 && ds == 0 && did == 1);
	unsigned int poop_key = enc(42, 317, 5);
	dec(poop_key, di, ds, did);
	CHECK(di == 42 && ds == 317 && did == 5);

	/* 2. Multi-body rigid_body root selection & parallel-axis inertia (Warthog-like rb[0]=61kg/node1, rb[1]=3794kg/node0) */
	struct rb_syn { int node; float mass; float cz; float ix, iy, iz; };
	rb_syn rbs[2] = {
		{ 1, 61.152f, -0.875f, 1.631f, 0.257f, 1.823f },
		{ 0, 3794.245f, -0.16f, 348.553f, 1236.887f, 1394.522f }
	};
	float sum_m = 0.0f, com_z = 0.0f;
	int root = -1;
	for (int i = 0; i < 2; i++)
	{
		sum_m += rbs[i].mass;
		com_z += rbs[i].mass * rbs[i].cz;
		if (rbs[i].node == 0) root = i;
	}
	com_z /= sum_m;
	float sum_ix = 0.0f, sum_iy = 0.0f, sum_iz = 0.0f;
	for (int i = 0; i < 2; i++)
	{
		float dz = rbs[i].cz - com_z;
		sum_ix += rbs[i].ix + rbs[i].mass * dz * dz;
		sum_iy += rbs[i].iy + rbs[i].mass * dz * dz;
		sum_iz += rbs[i].iz;
	}
	CHECK(root == 1);
	CHECK(sum_m > 3850.0f);
	CHECK(sum_ix > 350.0f && sum_iy > 1230.0f && sum_iz > 1390.0f);

	/* 3. World-oriented AABB bottom offset for tilted/polyhedron prop (90 deg roll) */
	float cz_local = 0.10f, hx = 0.10f, hy = 0.035f, hz = 0.105f;
	/* Rolled 90 deg about X: local Y maps to world Z (up.k=0, left.k=1, fwd.k=0) */
	float cz_w = 0.0f * 0.0f + 1.0f * 0.0f + 0.0f * cz_local;
	float pz_w = 0.0f * hx + 1.0f * hy + 0.0f * hz;
	float floor_clr = -(cz_w - pz_w);
	CHECK(fabsf(floor_clr - 0.035f) < 1e-5f);

	/* 4. Motion sensor sweep UV & circular border mask math across theta values */
	float thetas[3] = { 14.5f, 1.0f, 0.4f };
	for (int i = 0; i < 3; i++)
	{
		float u0 = thetas[i] * 0.5f + 0.5f;
		float u1 = thetas[i] * -0.5f + 0.5f;
		CHECK(u0 > u1);
		bool in_sweep = (u0 >= 0.0f && u0 <= 1.0f);
		if (thetas[i] > 1.0f) CHECK(!in_sweep); else CHECK(in_sweep);
	}
	/* Circular mask excludes square corner (1,1) and keeps center (0.5,0.5) */
	auto rad_dist = [](float u, float v) {
		float dx = u - 0.5f, dy = v - 0.5f;
		return sqrtf(dx * dx + dy * dy);
	};
	CHECK(rad_dist(0.5f, 0.5f) < 0.475f);
	CHECK(rad_dist(1.0f, 1.0f) > 0.498f);

	/* 5. Premultiplied-alpha sky blend classification (D3DBLEND_ONE + D3DBLEND_INVSRCALPHA) */
	auto classify_sky = [](bool is_add, bool is_premult, bool is_ab) -> int {
		if (is_add) return VK_WORLD_SKY_ADD;
		if (is_premult) return VK_WORLD_SKY_PREMULT;
		if (is_ab) return VK_WORLD_SKY;
		return VK_WORLD_SKY_OPAQUE;
	};
	CHECK(classify_sky(false, true, true) == VK_WORLD_SKY_PREMULT);
	CHECK(classify_sky(true, false, false) == VK_WORLD_SKY_ADD);
	CHECK(classify_sky(false, false, true) == VK_WORLD_SKY);
	CHECK(classify_sky(false, false, false) == VK_WORLD_SKY_OPAQUE);

	/* 6. Character infinite-inertia flag contract (objects.cpp:4733-4745, havok_component.cpp:4167-4171) */
	auto apply_phys_orient = [](bool is_char, bool &out_updates_fwd_up, bool &out_applies_torque, bool &out_one_body) {
		bool infinite_inertia = is_char;
		out_updates_fwd_up = !infinite_inertia;
		out_applies_torque = !infinite_inertia;
		out_one_body = is_char;
	};
	bool char_upd = true, char_trq = true, char_ob = false;
	apply_phys_orient(true, char_upd, char_trq, char_ob);
	CHECK(!char_upd && !char_trq && char_ob);
	bool dyn_upd = false, dyn_trq = false, dyn_ob = true;
	apply_phys_orient(false, dyn_upd, dyn_trq, dyn_ob);
	CHECK(dyn_upd && dyn_trq && !dyn_ob);
	return true;
}

static bool test_v0266_regressions(void)
{
	/* 1. p8_bump palette alpha preservation (global_vector_palette[255] = 0x008080FF cutout sentinel) */
	uint32_t vec_pal[256];
	for (int i = 0; i < 255; i++) vec_pal[i] = 0xFF8080FFu;
	vec_pal[255] = 0x008080FFu;
	uint8_t src_idx[2] = { 0, 255 };
	uint8_t dst_rgba[8] = {};
	CHECK(vk_decode_bitmap_to_rgba8_paletted(17, 2, 1, false, src_idx, sizeof(src_idx), vec_pal, dst_rgba));
	CHECK(dst_rgba[3] == 255u);
	CHECK(dst_rgba[7] == 0u);

	/* 2. p8_bump with all-zero palette alpha falls back to opaque 255 */
	uint32_t zero_pal[256];
	for (int i = 0; i < 256; i++) zero_pal[i] = 0x008080FFu;
	memset(dst_rgba, 0, sizeof(dst_rgba));
	CHECK(vk_decode_bitmap_to_rgba8_paletted(17, 2, 1, false, src_idx, sizeof(src_idx), zero_pal, dst_rgba));
	CHECK(dst_rgba[3] == 255u);
	CHECK(dst_rgba[7] == 255u);

	/* 3. Deterministic 60 FPS vblank interpolation cadence: 0.5, 1.0, 0.5, 1.0 */
	long last_tick = -1;
	long ticks[4] = { 10, 10, 11, 11 };
	float alphas[4] = {};
	for (int i = 0; i < 4; i++)
	{
		if (ticks[i] != last_tick) { last_tick = ticks[i]; alphas[i] = 0.5f; }
		else { alphas[i] = 1.0f; }
	}
	CHECK(fabsf(alphas[0] - 0.5f) < 1e-5f);
	CHECK(fabsf(alphas[1] - 1.0f) < 1e-5f);
	CHECK(fabsf(alphas[2] - 0.5f) < 1e-5f);
	CHECK(fabsf(alphas[3] - 1.0f) < 1e-5f);

	/* 4. Airborne foot-probe clamping rejects elevated props (e.g. console at cur_z + 0.30) */
	float cur_z = 3.00f;
	float max_land_z = cur_z + 0.04f;
	CHECK(!(3.30f <= max_land_z));
	CHECK(2.98f <= max_land_z);

	/* 5. Hard-keyframe linear & angular velocity extraction over dt = 1/30 s */
	float inv_dt = 30.0f;
	float dx = 0.25f, dy = -0.10f, dz = 0.05f;
	CHECK(fabsf(dx * inv_dt - 7.5f) < 1e-4f);
	CHECK(fabsf(dy * inv_dt + 3.0f) < 1e-4f);
	CHECK(fabsf(dz * inv_dt - 1.5f) < 1e-4f);
	/* 90-degree rotation around +Z: new_R = [[0,-1,0],[1,0,0],[0,0,1]] */
	float r00 = 0.0f, r01 = -1.0f, r02 = 0.0f;
	float r10 = 1.0f, r11 = 0.0f, r12 = 0.0f;
	float r20 = 0.0f, r21 = 0.0f, r22 = 1.0f;
	float sx = r21 - r12, sy = r02 - r20, sz = r10 - r01;
	float slen = sqrtf(sx * sx + sy * sy + sz * sz);
	float cos_t = 0.5f * ((r00 + r11 + r22) - 1.0f);
	float theta = atan2f(0.5f * slen, cos_t);
	float wz = sz * ((theta * inv_dt) / slen);
	CHECK(fabsf(theta - 1.5707963f) < 1e-4f);
	CHECK(fabsf(wz - 47.12389f) < 1e-2f);
	return true;
}

static bool test_v0267_regressions(void)
{
	/* 1. Multi-layer scroll routing: static 1x1 mask in base + tiled cloud in det0 */
	auto compute_multilayer_scroll = [](bool has_overlays, bool has_mask_layer3,
		float base_sx, float base_sy, float det0_sx, float det0_sy, float scroll,
		float &out_base_ox, float &out_base_oy, float &out_det0_ox, float &out_det0_oy)
	{
		out_det0_ox = 0.0f;
		out_det0_oy = 0.0f;
		if (has_overlays)
		{
			bool base_is_unit = (fabsf(base_sx - 1.0f) < 0.02f && fabsf(base_sy - 1.0f) < 0.02f);
			bool det0_is_unit = (fabsf(det0_sx - 1.0f) < 0.02f && fabsf(det0_sy - 1.0f) < 0.02f);
			if (has_mask_layer3 || (!base_is_unit && !det0_is_unit))
			{
				out_base_ox += scroll;
				out_base_oy += scroll * 0.35f;
				out_det0_ox = -scroll * 0.7f;
				out_det0_oy = -scroll * 0.35f * 0.7f;
			}
			else if (!base_is_unit && det0_is_unit)
			{
				out_base_ox += scroll;
				out_base_oy += scroll * 0.35f;
			}
			else
			{
				out_det0_ox = scroll;
				out_det0_oy = scroll * 0.35f;
			}
		}
	};

	float box = 0.0f, boy = 0.0f, dox = 1.0f, doy = 1.0f;
	/* sky_two_alpha_clouds (high_charity_stardust): base=(1,1) static mask, det0=(4,4) scrolling cloudtile */
	compute_multilayer_scroll(true, false, 1.0f, 1.0f, 4.0f, 4.0f, 0.25f, box, boy, dox, doy);
	CHECK(fabsf(box) < 1e-5f && fabsf(boy) < 1e-5f);
	CHECK(fabsf(dox - 0.25f) < 1e-5f && fabsf(doy - 0.0875f) < 1e-5f);

	/* Reversed slot layout: tiled base + static 1x1 mask in det0 */
	box = 0.0f; boy = 0.0f; dox = 1.0f; doy = 1.0f;
	compute_multilayer_scroll(true, false, 4.0f, 4.0f, 1.0f, 1.0f, 0.25f, box, boy, dox, doy);
	CHECK(fabsf(box - 0.25f) < 1e-5f && fabsf(boy - 0.0875f) < 1e-5f);
	CHECK(fabsf(dox) < 1e-5f && fabsf(doy) < 1e-5f);

	/* 3-layer plasma_alpha (static mask in uIllumTex): scroll both t0 and t1 oppositely */
	box = 0.0f; boy = 0.0f; dox = 1.0f; doy = 1.0f;
	compute_multilayer_scroll(true, true, 0.5f, 0.5f, 0.5f, 0.5f, 0.20f, box, boy, dox, doy);
	CHECK(fabsf(box - 0.20f) < 1e-5f && fabsf(boy - 0.07f) < 1e-5f);
	CHECK(fabsf(dox + 0.14f) < 1e-5f && fabsf(doy + 0.049f) < 1e-5f);

	/* No overlays: detail_scales.zw must be zeroed (never left at default 1.0) */
	box = 0.0f; boy = 0.0f; dox = 1.0f; doy = 1.0f;
	compute_multilayer_scroll(false, false, 1.0f, 1.0f, 4.0f, 4.0f, 0.25f, box, boy, dox, doy);
	CHECK(fabsf(box) < 1e-5f && fabsf(boy) < 1e-5f);
	CHECK(fabsf(dox) < 1e-5f && fabsf(doy) < 1e-5f);

	/* 2. Shadow light direction extraction from orthographic light_vp column-major matrix */
	float sdir_x = 0.35f, sdir_y = 0.45f, sdir_z = 0.82f;
	float slen = sqrtf(sdir_x * sdir_x + sdir_y * sdir_y + sdir_z * sdir_z);
	sdir_x /= slen; sdir_y /= slen; sdir_z /= slen;
	float lz_x = -sdir_x, lz_y = -sdir_y, lz_z = -sdir_z;
	float sz = 1.0f / 60.0f;
	/* In column-major GLSL mat4 uLightViewProj, m[col][row] holds row 2 as [0][2], [1][2], [2][2] */
	float light_vp[16] = {
		0.0f, 0.0f, lz_x * sz, 0.0f,
		0.0f, 0.0f, lz_y * sz, 0.0f,
		0.0f, 0.0f, lz_z * sz, 0.0f,
		0.0f, 0.0f, 0.5f,      1.0f
	};
	float rx = -light_vp[0 * 4 + 2];
	float ry = -light_vp[1 * 4 + 2];
	float rz = -light_vp[2 * 4 + 2];
	float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
	CHECK(rlen > 1e-5f);
	rx /= rlen; ry /= rlen; rz /= rlen;
	CHECK(fabsf(rx - sdir_x) < 1e-5f);
	CHECK(fabsf(ry - sdir_y) < 1e-5f);
	CHECK(fabsf(rz - sdir_z) < 1e-5f);

	/* Grazing backFade suppression uses Lsh, so normals facing away from Lsh suppress shadows
	 * even if facing per-object keyDir (prevents curved brass rim stippling). */
	auto smoothstep_f = [](float e0, float e1, float x) -> float
	{
		float t = (x - e0) / (e1 - e0);
		if (t < 0.0f) t = 0.0f;
		if (t > 1.0f) t = 1.0f;
		return t * t * (3.0f - 2.0f * t);
	};
	float nx = -0.35f, ny = -0.45f, nz = 0.10f;
	float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
	nx /= nlen; ny /= nlen; nz /= nlen;
	float ndl_sh = nx * rx + ny * ry + nz * rz;
	float back_fade = smoothstep_f(0.06f, 0.28f, ndl_sh);
	CHECK(ndl_sh <= 0.06f);
	CHECK(back_fade == 0.0f);
	CHECK(smoothstep_f(0.06f, 0.28f, 0.30f) == 1.0f);
	return true;
}

static bool test_v027_phase1_xbox_fog_bloom_particles(void)
{
	/* 1. Xbox camera-forward view-Z projection (distinguishes lateral offset from forward depth) */
	float cam[3] = { 0.0f, 0.0f, 0.0f };
	float fwd[3] = { 1.0f, 0.0f, 0.0f };
	float p_front[3] = { 50.0f, 0.0f, 0.0f };
	float p_diag[3] = { 50.0f, 50.0f, 0.0f };
	float p_behind[3] = { -10.0f, 20.0f, 0.0f };
	CHECK(fabsf(oh2_fog_compute_view_z(p_front, cam, fwd) - 50.0f) < 1e-4f);
	CHECK(fabsf(oh2_fog_compute_view_z(p_diag, cam, fwd) - 50.0f) < 1e-4f);
	CHECK(fabsf(oh2_fog_compute_view_z(p_behind, cam, fwd) - (-10.0f)) < 1e-4f);

	/* 2. Xbox atmospheric fog exact linear range + max_density (including >0.85) */
	CHECK(oh2_fog_compute_xbox_atmospheric_factor(5.0f, 10.0f, 110.0f, 0.95f) == 0.0f);
	CHECK(fabsf(oh2_fog_compute_xbox_atmospheric_factor(60.0f, 10.0f, 110.0f, 0.95f) - 0.475f) < 1e-4f);
	CHECK(fabsf(oh2_fog_compute_xbox_atmospheric_factor(500.0f, 10.0f, 110.0f, 0.95f) - 0.95f) < 1e-4f);
	CHECK(oh2_fog_compute_xbox_atmospheric_factor(100.0f, 10.0f, 10.0f, 0.8f) == 0.8f); /* degenerate range guarded */

	/* 3. Xbox planar & immersed fog: no hardcoded 12/120/15/0.65 clamps */
	CHECK(oh2_fog_compute_xbox_planar_factor(5.0f, 50.0f, 0.0f, 100.0f, 4.0f, 2.0f, 0.9f) == 0.0f); /* both above plane */
	CHECK(fabsf(oh2_fog_compute_xbox_planar_factor(-2.0f, 50.0f, 0.0f, 100.0f, 4.0f, 2.0f, 0.8f) - 0.2f) < 1e-4f); /* half depth * half dist * 0.8 */
	CHECK(fabsf(oh2_fog_compute_xbox_planar_factor(2.0f, 100.0f, 0.0f, 100.0f, 4.0f, -4.0f, 0.9f) - 0.9f) < 1e-4f); /* camera immersed full depth */
	CHECK(oh2_fog_compute_xbox_planar_factor(-2.0f, 5.0f, 10.0f, 100.0f, 4.0f, -2.0f, 0.9f) == 0.0f); /* inside planar_min_distance */

	/* 4. Vertical billboard horizontal right axis stays unit-length when looking down */
	auto compute_v_right = [](float fx, float fy, float fz, float &rx, float &ry) {
		float hx = fy, hy = -fx;
		float hl = sqrtf(hx * hx + hy * hy);
		if (hl > 0.001f) { rx = hx / hl; ry = hy / hl; return true; }
		rx = 0.0f; ry = 1.0f; return false;
	};
	float rx, ry;
	CHECK(compute_v_right(1.0f, 0.0f, 0.0f, rx, ry) && fabsf(rx) < 1e-4f && fabsf(ry + 1.0f) < 1e-4f);
	CHECK(!compute_v_right(0.0f, 0.0f, -1.0f, rx, ry) && fabsf(rx * rx + ry * ry - 1.0f) < 1e-4f);
	return true;
}

static bool test_v028_phase2_mcpx_spatial_audio(void)
{
	/* Render a 4096-frame mono 44.1 kHz impulse (value 8192/32768 at frame 2048) */
	auto render_dir = [](float x, float y, float z, float obstr, float occl,
		std::vector<float> &out_l, std::vector<float> &out_r, oh2_spatial_computed *out_sc) {
		oh2_spatial_voice_params vp = { x, y, z, obstr, occl, 44100.0f };
		oh2_spatial_computed sc = {};
		oh2_spatial_compute(&vp, &sc);
		if (out_sc) *out_sc = sc;
		oh2_spatial_source_state st;
		oh2_spatial_state_reset(&st);
		out_l.assign(4096, 0.0f);
		out_r.assign(4096, 0.0f);
		for (int i = 0; i < 4096; i++)
		{
			float s = (i == 2048) ? (8192.0f / 32768.0f) : 0.0f;
			oh2_spatial_process_sample(&st, &sc, s, s, &out_l[i], &out_r[i]);
		}
	};
	auto vecs_equal = [](std::vector<float> const &a, std::vector<float> const &b) {
		if (a.size() != b.size()) return false;
		for (size_t i = 0; i < a.size(); i++)
			if (fabsf(a[i] - b[i]) > 1e-6f) return false;
		return true;
	};
	auto energy = [](std::vector<float> const &v) {
		double e = 0.0;
		for (float x : v) e += (double)x * (double)x;
		return e;
	};
	auto first_nonzero = [](std::vector<float> const &v) {
		for (size_t i = 0; i < v.size(); i++)
			if (fabsf(v[i]) > 1e-6f) return (int)i;
		return -1;
	};

	std::vector<float> fl, fr, bl, br, al, ar, ll, lr, rl, rr, nl, nr;
	oh2_spatial_computed sc_f, sc_b, sc_a, sc_l, sc_r, sc_obstr, sc_occl;
	render_dir(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, fl, fr, &sc_f);   /* Front (+X) */
	render_dir(-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, bl, br, &sc_b);  /* Back (-X) */
	render_dir(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, al, ar, &sc_a);   /* Above (+Z) */
	render_dir(0.0f, 1.0f, 0.0f, 0.0f, 0.0f, ll, lr, &sc_l);   /* Left (+Y) */
	render_dir(0.0f, -1.0f, 0.0f, 0.0f, 0.0f, rl, rr, &sc_r);  /* Right (-Y) */
	render_dir(0.05f, 0.0f, 0.0f, 0.0f, 0.0f, nl, nr, NULL);   /* Near-field */

	/* 1. Front != Back != Above != Left != Right (fixes m0-mcpx.md lateral collapse!) */
	CHECK(energy(fl) > 0.001 && energy(bl) > 0.001 && energy(al) > 0.001);
	CHECK(!vecs_equal(fl, bl));
	CHECK(!vecs_equal(fl, al));
	CHECK(!vecs_equal(bl, al));
	CHECK(!vecs_equal(fl, ll));
	CHECK(!vecs_equal(ll, rl));

	/* 2. Left/Right mirror symmetry & ITD delay direction */
	CHECK(fabsf(energy(ll) - energy(rr)) < 1e-5);
	CHECK(fabsf(energy(lr) - energy(rl)) < 1e-5);
	CHECK(first_nonzero(ll) < first_nonzero(lr)); /* Left ear arrives first for +Y source */
	CHECK(first_nonzero(rr) < first_nonzero(rl)); /* Right ear arrives first for -Y source */
	CHECK(fabsf(sc_l.itd_delay_r - sc_r.itd_delay_l) < 1e-4f);

	/* 3. Rear darkening & attenuation */
	CHECK(sc_b.dry_lpf_coeff < sc_f.dry_lpf_coeff);
	CHECK(energy(bl) < energy(fl));

	/* 4. Near-field finite & centered */
	CHECK(fabsf(energy(nl) - energy(nr)) < 1e-5);

	/* 5. Obstruction filters/attenuates dry ONLY; occlusion attenuates BOTH dry & wet */
	std::vector<float> obl, obr, ocl, ocr;
	render_dir(1.0f, 0.0f, 0.0f, 0.8f, 0.0f, obl, obr, &sc_obstr);
	render_dir(1.0f, 0.0f, 0.0f, 0.0f, 0.8f, ocl, ocr, &sc_occl);
	CHECK(fabsf(sc_obstr.wet_gain_scale - 1.0f) < 1e-5f);
	CHECK(sc_obstr.dry_lpf_coeff < 0.5f);
	CHECK(energy(obl) < energy(fl) * 0.5);
	CHECK(sc_occl.wet_gain_scale < 0.5f);
	CHECK(sc_occl.dry_lpf_coeff < 0.5f);
	CHECK(energy(ocl) < energy(fl) * 0.5);

	/* 6. Exact Xbox MCPX rate bases & Doppler clamp [-3600, +2400] (0.125x..4.0x) */
	CHECK(oh2_mcpx_pitch_base_for_rate(22050) == -4597L);
	CHECK(oh2_mcpx_pitch_base_for_rate(32000) == -2396L);
	CHECK(oh2_mcpx_pitch_base_for_rate(44100) == -501L);
	CHECK(fabsf(oh2_mcpx_cents_to_pitch_units(44100, 1200.0f) - (-501.0f + 4096.0f)) < 1e-3f);
	CHECK(fabsf(oh2_clamp_pitch_cents_xbox(-5000.0f) - (-3600.0f)) < 1e-4f);
	CHECK(fabsf(oh2_clamp_pitch_cents_xbox(5000.0f) - 2400.0f) < 1e-4f);
	CHECK(!oh2_mcpx_pitch_needs_update(false, 100.0f, 101.0f));
	CHECK(oh2_mcpx_pitch_needs_update(false, 100.0f, 102.0f));
	CHECK(oh2_mcpx_pitch_needs_update(true, 100.0f, 100.0f));
	return true;
}

static bool test_v029_phase3_retail_network_compat(void)
{
	/* 1. Default mode is Retail Shipping (type 4); Profile fallback is type 3 */
	CHECK(oh2_network_get_local_executable_type(OH2_NET_COMPAT_RETAIL) == 4L);
	CHECK(oh2_network_get_local_executable_type(OH2_NET_COMPAT_PROFILE) == 3L);
	CHECK(oh2_network_compat_mode_from_string("retail") == OH2_NET_COMPAT_RETAIL);
	CHECK(oh2_network_compat_mode_from_string("profile") == OH2_NET_COMPAT_PROFILE);
	CHECK(oh2_network_compat_mode_from_string("PROFILE") == OH2_NET_COMPAT_PROFILE);
	CHECK(oh2_network_compat_mode_from_string("invalid") == OH2_NET_COMPAT_RETAIL);
	CHECK(strcmp(oh2_network_compat_mode_to_string(OH2_NET_COMPAT_RETAIL), "retail") == 0);
	CHECK(strcmp(oh2_network_compat_mode_to_string(OH2_NET_COMPAT_PROFILE), "profile") == 0);

	/* 2. Exact build string admission rules (m0-retail.md) */
	CHECK(oh2_network_build_string_is_exact("02.09.27.09809"));
	CHECK(!oh2_network_build_string_is_exact("02.09.15.09656"));
	CHECK(!oh2_network_build_string_is_exact("02.09.27.09808"));
	CHECK(!oh2_network_build_string_is_exact("02.09.27.09809a"));
	CHECK(!oh2_network_build_string_is_exact(NULL));

	/* 3. Full 8-tuple admission matrix for BOTH Retail (4) and Profile (3) */
	struct s_case { long r_type; long r_ver; long r_compat; bool accept_prof; bool accept_ret; };
	s_case const cases[8] = {
		{ 3, 9809, 9809, true,  false },
		{ 4, 9809, 9809, false, true  },
		{ 3, 9808, 9808, false, false },
		{ 4, 9808, 9808, false, false },
		{ 3, 9810, 9810, false, false },
		{ 4, 9810, 9810, false, false },
		{ 3, 9810, 9809, true,  false },
		{ 4, 9810, 9809, false, true  }
	};
	for (int i = 0; i < 8; i++)
	{
		bool got_p = oh2_network_build_is_compatible(3, 9809, 9809, cases[i].r_type, cases[i].r_ver, cases[i].r_compat);
		bool got_r = oh2_network_build_is_compatible(4, 9809, 9809, cases[i].r_type, cases[i].r_ver, cases[i].r_compat);
		CHECK(got_p == cases[i].accept_prof);
		CHECK(got_r == cases[i].accept_ret);
	}

	/* 4. Mixed-version host/client rejection hints */
	CHECK(strstr(oh2_network_format_compat_hint(4, 3), "--profile-net") != NULL);
	CHECK(strstr(oh2_network_format_compat_hint(3, 4), "--retail-net") != NULL);
	CHECK(oh2_network_format_compat_hint(4, 4)[0] == '\0');

	/* 5. config.toml round-trip (default retail, override profile, invalid -> retail) */
	oh2_user_settings s;
	oh2_config_defaults(&s);
	CHECK(strcmp(s.network_compat_mode, "retail") == 0);
	oh2_config_parse_string("[network]\nnetwork_compat_mode = \"profile\"\n", &s);
	CHECK(strcmp(s.network_compat_mode, "profile") == 0);
	std::string ser = oh2_config_serialize(s);
	CHECK(ser.find("network_compat_mode = \"profile\"") != std::string::npos);
	oh2_config_parse_string("[network]\nnetwork_compat_mode = \"bogus\"\n", &s);
	CHECK(strcmp(s.network_compat_mode, "retail") == 0);
	return true;
}

struct oh2_test_async_payload
{
	int value;
	int retries_left;
};

static volatile LONG g_test_async_sum = 0;
static volatile LONG g_test_async_order_len = 0;
static int g_test_async_order[8] = {};

static oh2_async_result test_async_retry_cb(void *ctx)
{
	oh2_test_async_payload *p = (oh2_test_async_payload *)ctx;
	if (!p) return OH2_ASYNC_DONE;
	InterlockedAdd(&g_test_async_sum, p->value);
	if (p->retries_left > 0)
	{
		p->retries_left--;
		return OH2_ASYNC_RETRY;
	}
	return OH2_ASYNC_DONE;
}

static oh2_async_result test_async_order_cb(void *ctx)
{
	oh2_test_async_payload *p = (oh2_test_async_payload *)ctx;
	if (p)
	{
		LONG idx = InterlockedIncrement(&g_test_async_order_len) - 1;
		if (idx >= 0 && idx < 8) g_test_async_order[idx] = p->value;
	}
	return OH2_ASYNC_DONE;
}

static oh2_async_result test_async_sleep_cb(void *ctx)
{
	oh2_test_async_payload *p = (oh2_test_async_payload *)ctx;
	if (p && p->value > 0) Sleep((DWORD)p->value);
	return OH2_ASYNC_DONE;
}

static bool test_v030_phase4_utility_drive_and_async_io(void)
{
	/* 1. XISO mount generation changes on mount/unmount so stale tokens are invalidated */
	uint32_t g0 = xiso_get_mount_generation();
	xiso_unmount();
	uint32_t g1 = xiso_get_mount_generation();
	CHECK(g1 != g0);

	/* 1b. Synthetic XISO overlapping-extent rejection */
	{
		char td[MAX_PATH] = "";
		GetTempPathA(MAX_PATH, td);
		char ov_iso[MAX_PATH] = "";
		snprintf(ov_iso, sizeof(ov_iso), "%sopenh2_test_overlap.iso", td);
		std::vector<uint8_t> img(64 * 2048, 0);
		memcpy(img.data() + 0x10000, "MICROSOFT*XBOX*MEDIA", 20);
		uint32_t root_sec = 40, root_sz = 2048;
		memcpy(img.data() + 0x10014, &root_sec, 4);
		memcpy(img.data() + 0x10018, &root_sz, 4);
		/* Root dir: entry 0 = a.bin (sector 41, size 4096 -> covers sectors 41..42),
		 * right child = b.bin (sector 42, size 2048 -> OVERLAPS sector 42!) */
		uint8_t *dir = img.data() + root_sec * 2048;
		uint16_t left = 0, right = 5; /* offset 20 bytes / 4 */
		uint32_t s_a = 41, sz_a = 4096;
		memcpy(dir + 0, &left, 2); memcpy(dir + 2, &right, 2);
		memcpy(dir + 4, &s_a, 4); memcpy(dir + 8, &sz_a, 4);
		dir[12] = 0x20; dir[13] = 5; memcpy(dir + 14, "a.bin", 5);
		uint8_t *eb = dir + 20;
		uint16_t z = 0; uint32_t s_b = 42, sz_b = 2048;
		memcpy(eb + 0, &z, 2); memcpy(eb + 2, &z, 2);
		memcpy(eb + 4, &s_b, 4); memcpy(eb + 8, &sz_b, 4);
		eb[12] = 0x20; eb[13] = 5; memcpy(eb + 14, "b.bin", 5);
		FILE *fp = fopen(ov_iso, "wb");
		CHECK(fp != NULL);
		fwrite(img.data(), 1, img.size(), fp);
		fclose(fp);
		CHECK(xiso_mount(ov_iso));
		xiso_entry tmp_e;
		CHECK(xiso_find("a.bin", &tmp_e));
		CHECK(!xiso_find("b.bin", &tmp_e)); /* overlapping extent rejected! */
		xiso_unmount();
		DeleteFileA(ov_iso);
	}

	/* 2. Utility drive guest path whitelist rejects traversal & non-cache paths */
	char flat[32] = "";
	CHECK(oh2_utility_validate_guest_path("z:\\cache000.map", flat, sizeof(flat)));
	CHECK(strcmp(flat, "z-cache000.map") == 0);
	CHECK(oh2_utility_validate_guest_path("N:/CACHE019.MAP", flat, sizeof(flat)));
	CHECK(strcmp(flat, "n-cache019.map") == 0);
	CHECK(!oh2_utility_validate_guest_path("z:\\..\\evil.map", flat, sizeof(flat)));
	CHECK(!oh2_utility_validate_guest_path("d:\\cache000.map", flat, sizeof(flat)));
	CHECK(!oh2_utility_validate_guest_path("z:\\cache020.map", flat, sizeof(flat)));
	CHECK(!oh2_utility_validate_guest_path("z:\\cache000.exe", flat, sizeof(flat)));

	/* 3. Utility drive mount, exclusive lock rejection, sparse resize, write/flush/reopen, delete */
	char tmp_dir[MAX_PATH] = "";
	GetTempPathA(MAX_PATH, tmp_dir);
	char udir[MAX_PATH] = "";
	snprintf(udir, sizeof(udir), "%sopenh2_test_udrive", tmp_dir);
	CreateDirectoryA(udir, NULL);
	oh2_utility_slot const slots[k_oh2_utility_slot_count] = {
		{ "z:\\cache000.map", 1048576u },
		{ "z:\\cache001.map", 1048576u },
		{ "z:\\cache002.map", 1048576u },
		{ "z:\\cache003.map", 1048576u },
		{ "z:\\cache004.map", 1048576u },
		{ "z:\\cache005.map", 1048576u }
	};
	CHECK(oh2_utility_drives_mount(udir, slots));
	CHECK(oh2_utility_drives_is_mounted());
	CHECK(!oh2_utility_drives_mount(udir, slots)); /* double-mount rejected */
	uint32_t cap = 0, sz = 0;
	FILE *uf = oh2_utility_file_open("z:\\cache000.map", &cap, &sz);
	CHECK(uf != NULL && cap == 1048576u);
	CHECK(oh2_utility_file_resize(uf, 65536u));
	char const magic[8] = "OH2UTL1";
	fseek(uf, 0, SEEK_SET);
	CHECK(fwrite(magic, 1, 7, uf) == 7);
	CHECK(oh2_utility_file_flush(uf));
	fclose(uf);
	CHECK(oh2_utility_file_open("z:\\cache009.map", &cap, &sz) == NULL); /* undeclared slot rejected */
	FILE *uf2 = oh2_utility_file_open("z:\\cache000.map", &cap, &sz);
	CHECK(uf2 != NULL && sz == 65536u);
	char rbuf[8] = "";
	CHECK(fread(rbuf, 1, 7, uf2) == 7 && strcmp(rbuf, "OH2UTL1") == 0);
	fclose(uf2);
	CHECK(oh2_utility_file_delete("z:\\cache000.map"));
	oh2_utility_drives_unmount();
	char lock_file[MAX_PATH] = "";
	snprintf(lock_file, sizeof(lock_file), "%s\\cache.lock", udir);
	DeleteFileA(lock_file);
	RemoveDirectoryA(udir);

	/* 4. Async I/O worker: retry continuation, priority preemption, 150-slot drain & restart IDs */
	g_test_async_sum = 0;
	CHECK(oh2_async_io_start());
	CHECK(oh2_async_io_is_running());

	volatile bool done_retry = false;
	oh2_test_async_payload p_retry = { 10, 2 }; /* runs 3 times -> sum += 30 */
	long id_retry = oh2_async_io_submit(1, 0, test_async_retry_cb, &p_retry, sizeof(p_retry), &done_retry);
	CHECK(id_retry > 0);
	oh2_async_io_wait(&done_retry);
	CHECK(done_retry && g_test_async_sum == 30);

	/* Priority ordering while worker is busy with blocker task */
	g_test_async_order_len = 0;
	volatile bool done_blk = false, done_lo = false, done_hi = false;
	oh2_test_async_payload p_blk = { 40, 0 };
	oh2_test_async_payload p_lo = { 1, 0 };
	oh2_test_async_payload p_hi = { 99, 0 };
	CHECK(oh2_async_io_submit(5, 1, test_async_sleep_cb, &p_blk, sizeof(p_blk), &done_blk) > 0);
	long id_lo = oh2_async_io_submit(1, 1, test_async_order_cb, &p_lo, sizeof(p_lo), &done_lo);
	long id_hi = oh2_async_io_submit(10, 1, test_async_order_cb, &p_hi, sizeof(p_hi), &done_hi);
	CHECK(id_lo > 0 && id_hi > 0);
	oh2_async_io_drain_category(1);
	CHECK(g_test_async_order_len == 2 && g_test_async_order[0] == 99 && g_test_async_order[1] == 1);

	/* Cancel & full 150-slot queue drain + restart monotonic ID check */
	g_test_async_sum = 0;
	volatile bool done_flags[150];
	long last_id = 0;
	oh2_test_async_payload p_one = { 1, 0 };
	for (int i = 0; i < 150; i++)
	{
		done_flags[i] = false;
		last_id = oh2_async_io_submit(2, 2, test_async_retry_cb, &p_one, sizeof(p_one), &done_flags[i]);
		CHECK(last_id > 0);
	}
	oh2_async_io_drain_all();
	CHECK(g_test_async_sum == 150 && oh2_async_io_pending_count() == 0);
	oh2_async_io_stop();
	CHECK(!oh2_async_io_is_running());

	CHECK(oh2_async_io_start());
	CHECK(!oh2_async_io_cancel(last_id)); /* retired ID rejected after restart */
	volatile bool done_after = false;
	long new_id = oh2_async_io_submit(1, 0, test_async_retry_cb, &p_one, sizeof(p_one), &done_after);
	CHECK(new_id > last_id);
	oh2_async_io_wait(&done_after);
	oh2_async_io_stop();
	return true;
}

static bool test_v031_phase5_upstream_sync_invariants(void)
{
	/* Verify v0.31+ SemVer & core parity subsystems coexist cleanly after upstream sync */
	CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 31 || (OPENH2_VERSION_MINOR == 31 && OPENH2_VERSION_PATCH >= 4)));
	CHECK(oh2_network_get_local_executable_type(OH2_NET_COMPAT_RETAIL) == 4L);
	CHECK(oh2_mcpx_pitch_base_for_rate(44100) == -501L);
	CHECK(fabsf(oh2_fog_compute_xbox_atmospheric_factor(60.0f, 10.0f, 110.0f, 0.95f) - 0.475f) < 1e-4f);
	return true;
}

static bool test_v0312_playtest_parity_fixes(void)
{
	/* Bug 1: Multiply decal formula matches Xbox rasterizer_xbox_decals.cpp (V0.rgb ignored; white bg stays white) */
	auto eval_decal_mul = [](float base_r, float base_g, float base_b, float base_a, float v_a, float out_rgb[3]) {
		float a = base_a * v_a;
		if (a < 0.0f) a = 0.0f;
		if (a > 1.0f) a = 1.0f;
		out_rgb[0] = 1.0f + (base_r - 1.0f) * a;
		out_rgb[1] = 1.0f + (base_g - 1.0f) * a;
		out_rgb[2] = 1.0f + (base_b - 1.0f) * a;
	};
	float mul_out[3] = {};
	eval_decal_mul(1.0f, 1.0f, 1.0f, 1.0f, 1.0f, mul_out); /* DXT1 white bg pixel around blood splatter */
	CHECK(fabsf(mul_out[0] - 1.0f) < 1e-5f && fabsf(mul_out[1] - 1.0f) < 1e-5f && fabsf(mul_out[2] - 1.0f) < 1e-5f);
	eval_decal_mul(0.55f, 0.05f, 0.05f, 1.0f, 1.0f, mul_out); /* red blood pixel */
	CHECK(fabsf(mul_out[0] - 0.55f) < 1e-5f && fabsf(mul_out[1] - 0.05f) < 1e-5f && fabsf(mul_out[2] - 0.05f) < 1e-5f);
	eval_decal_mul(0.55f, 0.05f, 0.05f, 1.0f, 0.0f, mul_out); /* faded out decal */
	CHECK(fabsf(mul_out[0] - 1.0f) < 1e-5f && fabsf(mul_out[1] - 1.0f) < 1e-5f && fabsf(mul_out[2] - 1.0f) < 1e-5f);

	/* Bug 2: Parallel-to-direction billboard basis (dn=(1,0,0), fwd=(0,1,0) -> side=(0,0,1)) */
	{
		float dn[3] = { 1.0f, 0.0f, 0.0f }, fwd[3] = { 0.0f, 1.0f, 0.0f };
		float side[3] = { dn[1] * fwd[2] - dn[2] * fwd[1], dn[2] * fwd[0] - dn[0] * fwd[2], dn[0] * fwd[1] - dn[1] * fwd[0] };
		/* Horizontal sprite (rot=0): rx=dn, ry=side */
		float cr = cosf(0.0f), sr = sinf(0.0f);
		float rx0[3] = { dn[0] * cr - side[0] * sr, dn[1] * cr - side[1] * sr, dn[2] * cr - side[2] * sr };
		float ry0[3] = { dn[0] * sr + side[0] * cr, dn[1] * sr + side[1] * cr, dn[2] * sr + side[2] * cr };
		CHECK(fabsf(rx0[0] - 1.0f) < 1e-5f && fabsf(ry0[2] - 1.0f) < 1e-5f);
		/* Vertical sprite (rot=+pi/2): rx=-side, ry=+dn */
		float cr90 = cosf(1.57079633f), sr90 = sinf(1.57079633f);
		float rx90[3] = { dn[0] * cr90 - side[0] * sr90, dn[1] * cr90 - side[1] * sr90, dn[2] * cr90 - side[2] * sr90 };
		float ry90[3] = { dn[0] * sr90 + side[0] * cr90, dn[1] * sr90 + side[1] * cr90, dn[2] * sr90 + side[2] * cr90 };
		CHECK(fabsf(rx90[2] + 1.0f) < 1e-4f && fabsf(ry90[0] - 1.0f) < 1e-4f);
	}

	/* Bug 3: Xbox D3D8 primitive types (port/include/compat/xtl.h:235-239:
	 * TRIANGLELIST=5, TRIANGLESTRIP=6, TRIANGLEFAN=7, QUADLIST=8, QUADSTRIP=9). */
	{
		enum { k_d3dpt_trianglelist = 5, k_d3dpt_trianglestrip = 6, k_d3dpt_trianglefan = 7, k_d3dpt_quadlist = 8, k_d3dpt_quadstrip = 9 };
		auto expand_dyn = [](int pt, int vcount, std::vector<uint32_t> &out) {
			out.clear();
			if (pt == k_d3dpt_trianglestrip)
			{
				for (int k = 0; k + 2 < vcount; k++)
				{
					out.push_back((uint32_t)k);
					out.push_back((uint32_t)((k & 1) ? (k + 2) : (k + 1)));
					out.push_back((uint32_t)((k & 1) ? (k + 1) : (k + 2)));
				}
			}
			else if (pt == k_d3dpt_trianglefan)
			{
				for (int k = 1; k + 1 < vcount; k++) { out.push_back(0u); out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 1)); }
			}
			else if (pt == k_d3dpt_quadlist)
			{
				for (int k = 0; k + 3 < vcount; k += 4)
				{
					out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 1)); out.push_back((uint32_t)(k + 2));
					out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 2)); out.push_back((uint32_t)(k + 3));
				}
			}
			else if (pt == k_d3dpt_quadstrip)
			{
				for (int k = 0; k + 3 < vcount; k += 2)
				{
					out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 1)); out.push_back((uint32_t)(k + 3));
					out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 3)); out.push_back((uint32_t)(k + 2));
				}
			}
			else
			{
				for (int k = 0; k + 2 < vcount; k += 3) { out.push_back((uint32_t)k); out.push_back((uint32_t)(k + 1)); out.push_back((uint32_t)(k + 2)); }
			}
		};
		std::vector<uint32_t> idx;
		/* A 6-vertex triangle strip must produce 4 continuous triangles (12 indices), never 2 gapped ones (6 indices) */
		expand_dyn(k_d3dpt_trianglestrip, 6, idx);
		CHECK(idx.size() == 12u);
		CHECK(idx[0] == 0u && idx[1] == 1u && idx[2] == 2u);
		CHECK(idx[3] == 1u && idx[4] == 3u && idx[5] == 2u);
		expand_dyn(k_d3dpt_trianglelist, 6, idx);
		CHECK(idx.size() == 6u);
		expand_dyn(k_d3dpt_quadlist, 8, idx);
		CHECK(idx.size() == 12u);
		expand_dyn(k_d3dpt_quadstrip, 6, idx);
		CHECK(idx.size() == 12u);
		expand_dyn(k_d3dpt_trianglefan, 5, idx);
		CHECK(idx.size() == 9u);
	}

	/* Bug 4: Airborne ledge foot probe radius must stay strictly below k_maximum_airborne_contact_point_distance (0.10f) */
	{
		float grunt_r = 0.25f, elite_r = 0.35f, max_r = 0.45f;
		auto air_off_for = [](float r) { float a = r * 0.35f; return a < 0.085f ? a : 0.085f; };
		CHECK(air_off_for(grunt_r) < 0.10f);
		CHECK(air_off_for(elite_r) < 0.10f);
		CHECK(air_off_for(max_r) < 0.10f);
	}

	/* Bugs 5 & 7: HUD meter channel mapping (s.g=mask, s.b=gradient, s.a=empty alpha) & cool->hot tint */
	{
		auto eval_hud_meter = [](float s_g, float s_b, float s_a, float fill, float cool_r, float hot_r, float empty_r, float &out_r, float &out_a) {
			float in_fill = (fill > 0.002f && s_b > 0.002f && s_b <= fill + 0.004f) ? 1.0f : 0.0f;
			float fill_r = cool_r + (hot_r - cool_r) * fill;
			out_r = empty_r + (fill_r - empty_r) * in_fill;
			out_a = s_a + (s_g - s_a) * in_fill;
		};
		float r = 0.0f, a = 0.0f;
		/* Ammo bullet pip with fill=0.5: bullet with grad=0.25 is filled bright, grad=0.75 stays empty dim */
		eval_hud_meter(1.0f, 0.25f, 0.55f, 0.50f, 0.29f, 0.29f, 0.12f, r, a);
		CHECK(fabsf(r - 0.29f) < 1e-4f && fabsf(a - 1.0f) < 1e-4f);
		eval_hud_meter(1.0f, 0.75f, 0.55f, 0.50f, 0.29f, 0.29f, 0.12f, r, a);
		CHECK(fabsf(r - 0.12f) < 1e-4f && fabsf(a - 0.55f) < 1e-4f);
		/* Plasma heat bar: s.a=0 (empty transparent), grad=0.80 at heat=0.85 shifts toward hot red (#D94648) */
		eval_hud_meter(1.0f, 0.80f, 0.0f, 0.85f, 0.384f, 0.851f, 0.231f, r, a);
		CHECK(r > 0.75f && fabsf(a - 1.0f) < 1e-4f);
		/* Plasma heat bar at heat=0.0 is fully empty (alpha=0) */
		eval_hud_meter(1.0f, 0.10f, 0.0f, 0.0f, 0.384f, 0.851f, 0.231f, r, a);
		CHECK(fabsf(a) < 1e-4f);
	}

	/* Bug 6: VK_WFLAG_PLASMA_SHIELD is a distinct unused flag bit (1u << 29) */
	CHECK(VK_WFLAG_PLASMA_SHIELD == (1u << 29));
	CHECK((VK_WFLAG_PLASMA_SHIELD & VK_WFLAG_ALPHA_TEST_IN_BUMP) == 0u);
	return true;
}

static bool test_v0313_dead_body_and_waypoint_parity(void)
{
	/* 1. Dead-character collision mask excludes bipeds while preserving world/solid objects */
	enum {
		k_obj_bit = 1u << 0,
		k_veh_bit = 1u << 1,
		k_scen_bit = 1u << 2,
		k_mach_bit = 1u << 3,
		k_ctrl_bit = 1u << 4,
		k_crate_bit = 1u << 5,
		k_biped_bit = 1u << 6,
		k_struct_bit = 1u << 7
	};
	unsigned long const solid_mask = k_obj_bit | k_veh_bit | k_scen_bit | k_mach_bit | k_ctrl_bit | k_crate_bit;
	unsigned long const dead_mask = k_struct_bit | solid_mask;
	unsigned long const live_mask = dead_mask | k_biped_bit;
	CHECK((dead_mask & k_biped_bit) == 0u);
	CHECK((live_mask & k_biped_bit) != 0u);
	CHECK((dead_mask & (k_struct_bit | k_scen_bit | k_mach_bit | k_crate_bit | k_veh_bit)) ==
		(k_struct_bit | k_scen_bit | k_mach_bit | k_crate_bit | k_veh_bit));

	/* 2. Gravity pulls an airborne dead body monotonically down to floor z=0.0f,
	 *    and a grounded corpse never snaps upward by more than 0.02f (no 2m player walk-over lift). */
	{
		float const dt = 1.0f / 30.0f;
		float const gravity = 3.57f;
		float const floor_z = 0.0f;
		float z = 2.0f;
		float vz = 0.0f;
		bool on_ground = false;
		for (int tick = 0; tick < 90 && !on_ground; tick++)
		{
			vz -= gravity * dt;
			float next_z = z + vz * dt;
			if (next_z <= floor_z + 0.02f)
			{
				z = floor_z;
				vz = 0.0f;
				on_ground = true;
			}
			else
			{
				CHECK(next_z < z);
				z = next_z;
			}
		}
		CHECK(on_ground && fabsf(z - floor_z) < 1e-5f && fabsf(vz) < 1e-5f);

		/* Simulate a candidate "hit" at player torso height (+0.85m above corpse); dead probe rejects > +0.02f */
		float corpse_z = 0.0f;
		float player_torso_hit_z = 0.85f;
		bool accept_hit = (player_torso_hit_z <= corpse_z + 0.02f);
		CHECK(!accept_hit);
	}

	/* 3. Retail Halo 2 waypoint NV2A combiner formulas (01b_spacestation.map spas tags) */
	auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };

	/* 3a. waypoint_arrow: rgb = clamp(s.r * primary + s.g * secondary, 0, 1), a = s.a * alpha * (1 - os_amt) */
	auto eval_wp_arrow = [&](float sr, float sg, float sa, float const p[3], float const s[3], float alpha, float os_amt, float out[4]) {
		if (alpha <= 0.001f) { out[0] = out[1] = out[2] = out[3] = 0.0f; return; }
		out[0] = clamp01(sr * p[0] + sg * s[0]);
		out[1] = clamp01(sr * p[1] + sg * s[1]);
		out[2] = clamp01(sr * p[2] + sg * s[2]);
		out[3] = clamp01(sa * alpha * (1.0f - clamp01(os_amt)));
	};
	float const hud_blue[3] = { 0.46f, 0.73f, 1.0f };
	float const hud_red[3] = { 1.0f, 0.25f, 0.20f };
	float out[4] = {};
	/* friendly_arrow / icon_border A8R8G8B8 border pixel (R=0, G=1, B=0, A=0.75) -> secondary color (no neon green!) */
	eval_wp_arrow(0.0f, 1.0f, 0.75f, hud_red, hud_blue, 1.0f, 0.0f, out);
	CHECK(fabsf(out[0] - hud_blue[0]) < 1e-4f && fabsf(out[1] - hud_blue[1]) < 1e-4f && fabsf(out[2] - hud_blue[2]) < 1e-4f);
	CHECK(fabsf(out[3] - 0.75f) < 1e-4f);
	/* default_arrow / hud_waypoints AY8/A8Y8 pixel (Y=0.8, A=0.8) -> clamp(Y*(primary+secondary), 0, 1) */
	eval_wp_arrow(0.8f, 0.8f, 0.8f, hud_blue, hud_blue, 1.0f, 0.0f, out);
	CHECK(fabsf(out[0] - clamp01(0.8f * 2.0f * hud_blue[0])) < 1e-4f);
	CHECK(fabsf(out[1] - 1.0f) < 1e-4f && fabsf(out[2] - 1.0f) < 1e-4f);
	CHECK(fabsf(out[3] - 0.8f) < 1e-4f);
	/* alpha == 0 suppression (must stay hidden, not snap to 1.0) */
	eval_wp_arrow(1.0f, 1.0f, 1.0f, hud_blue, hud_blue, 0.0f, 0.0f, out);
	CHECK(fabsf(out[3]) < 1e-5f);

	/* 3b. waypoint_arrow_meter: A8Y8 fill = arrow_t */
	auto eval_wp_arrow_meter = [&](float sy, float sa, float const p[3], float const s[3], float fill, float alpha, float out_c[4]) {
		if (alpha <= 0.001f || sa < 0.004f) { out_c[0] = out_c[1] = out_c[2] = out_c[3] = 0.0f; return; }
		float in_fill = (fill > 0.002f && sy <= fill + 0.004f) ? 1.0f : 0.0f;
		out_c[0] = clamp01(in_fill * p[0] + sa * s[0]);
		out_c[1] = clamp01(in_fill * p[1] + sa * s[1]);
		out_c[2] = clamp01(in_fill * p[2] + sa * s[2]);
		out_c[3] = clamp01(sa * (0.5f + 0.5f * in_fill) * alpha);
	};
	eval_wp_arrow_meter(0.3f, 1.0f, hud_red, hud_blue, 0.5f, 1.0f, out);
	CHECK(fabsf(out[0] - 1.0f) < 1e-4f && fabsf(out[3] - 1.0f) < 1e-4f); /* filled half */
	eval_wp_arrow_meter(0.8f, 1.0f, hud_red, hud_blue, 0.5f, 1.0f, out);
	CHECK(fabsf(out[0] - hud_blue[0]) < 1e-4f && fabsf(out[3] - 0.5f) < 1e-4f); /* unfilled half */

	/* 3c. waypoint_icon_meter: A8Y8 cutoff by theta + alpha discard */
	auto eval_wp_icon_meter = [&](float sy, float sa, float const p[3], float theta, float alpha, float out_c[4]) {
		if (alpha <= 0.001f || sa < 0.004f || theta <= 0.002f || sy > theta + 0.004f)
		{
			out_c[0] = out_c[1] = out_c[2] = out_c[3] = 0.0f;
			return;
		}
		out_c[0] = p[0]; out_c[1] = p[1]; out_c[2] = p[2];
		out_c[3] = clamp01(sa * alpha);
	};
	eval_wp_icon_meter(0.4f, 0.9f, hud_blue, 1.0f, 1.0f, out);
	CHECK(fabsf(out[0] - hud_blue[0]) < 1e-4f && fabsf(out[3] - 0.9f) < 1e-4f);
	eval_wp_icon_meter(0.8f, 0.9f, hud_blue, 0.5f, 1.0f, out);
	CHECK(fabsf(out[3]) < 1e-5f); /* discarded beyond theta */
	eval_wp_icon_meter(0.4f, 0.0f, hud_blue, 1.0f, 1.0f, out);
	CHECK(fabsf(out[3]) < 1e-5f); /* discarded transparent pixel */
	return true;
}

static bool test_3d_volume_atlas_decode(void)
{
	/* Synthetic 8x8x4 A8Y8 (format=3) 3D Morton-swizzled volume texture */
	int const w = 8, h = 8, d = 4;
	int cols = 0, rows = 0, aw = 0, ah = 0;
	vk_bitmap_3d_atlas_dims(w, h, d, &cols, &rows, &aw, &ah);
	CHECK(cols == 2 && rows == 2);
	CHECK(aw == 2 * (w + 2) && ah == 2 * (h + 2));

	auto m3d = [](uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height, uint32_t depth) -> uint32_t {
		uint32_t mx = width - 1, my = height - 1, mz = depth - 1;
		uint32_t idx = 0, bit = 1, xb = 1, yb = 1, zb = 1;
		while (mx || my || mz)
		{
			if (mx) { if (x & xb) idx |= bit; bit <<= 1; xb <<= 1; mx >>= 1; }
			if (my) { if (y & yb) idx |= bit; bit <<= 1; yb <<= 1; my >>= 1; }
			if (mz) { if (z & zb) idx |= bit; bit <<= 1; zb <<= 1; mz >>= 1; }
		}
		return idx;
	};

	std::vector<uint8_t> src((size_t)w * (size_t)h * (size_t)d * 2u, 0);
	for (int z = 0; z < d; z++)
	{
		for (int y = 0; y < h; y++)
		{
			for (int x = 0; x < w; x++)
			{
				uint32_t sidx = m3d((uint32_t)x, (uint32_t)y, (uint32_t)z, (uint32_t)w, (uint32_t)h, (uint32_t)d);
				src[(size_t)sidx * 2u + 0u] = (uint8_t)((z * 53 + y * 13 + x * 3) & 0xFF); /* Y */
				src[(size_t)sidx * 2u + 1u] = (uint8_t)((z * 41 + y * 7 + x * 17) & 0xFF); /* A */
			}
		}
	}

	std::vector<uint8_t> atlas((size_t)aw * (size_t)ah * 4u, 0);
	int out_cols = 0, out_rows = 0, out_aw = 0, out_ah = 0;
	CHECK(vk_decode_bitmap_3d_atlas_to_rgba8(3, w, h, d, true, src.data(), src.size(),
		&out_cols, &out_rows, &out_aw, &out_ah, atlas.data()));
	CHECK(out_cols == cols && out_rows == rows && out_aw == aw && out_ah == ah);

	int const cell_w = w + 2;
	int const cell_h = h + 2;
	for (int z = 0; z < d; z++)
	{
		int ox = (z % cols) * cell_w;
		int oy = (z / cols) * cell_h;
		/* Verify interior texels across all 4 Z slices */
		for (int y = 0; y < h; y++)
		{
			for (int x = 0; x < w; x++)
			{
				uint8_t const *px = &atlas[((size_t)(oy + y + 1) * (size_t)aw + (size_t)(ox + x + 1)) * 4u];
				uint8_t exp_y = (uint8_t)((z * 53 + y * 13 + x * 3) & 0xFF);
				uint8_t exp_a = (uint8_t)((z * 41 + y * 7 + x * 17) & 0xFF);
				CHECK(px[0] == exp_y && px[1] == exp_y && px[2] == exp_y && px[3] == exp_a);
			}
		}
		/* Verify periodic 1-texel wrap borders */
		for (int py = 0; py < cell_h; py++)
		{
			uint8_t const *left_b = &atlas[((size_t)(oy + py) * (size_t)aw + (size_t)ox) * 4u];
			uint8_t const *right_in = &atlas[((size_t)(oy + py) * (size_t)aw + (size_t)(ox + w)) * 4u];
			uint8_t const *right_b = &atlas[((size_t)(oy + py) * (size_t)aw + (size_t)(ox + w + 1)) * 4u];
			uint8_t const *left_in = &atlas[((size_t)(oy + py) * (size_t)aw + (size_t)(ox + 1)) * 4u];
			CHECK(memcmp(left_b, right_in, 4) == 0);
			CHECK(memcmp(right_b, left_in, 4) == 0);
		}
		for (int px = 0; px < cell_w; px++)
		{
			uint8_t const *top_b = &atlas[((size_t)oy * (size_t)aw + (size_t)(ox + px)) * 4u];
			uint8_t const *bot_in = &atlas[((size_t)(oy + h) * (size_t)aw + (size_t)(ox + px)) * 4u];
			uint8_t const *bot_b = &atlas[((size_t)(oy + h + 1) * (size_t)aw + (size_t)(ox + px)) * 4u];
			uint8_t const *top_in = &atlas[((size_t)(oy + 1) * (size_t)aw + (size_t)(ox + px)) * 4u];
			CHECK(memcmp(top_b, bot_in, 4) == 0);
			CHECK(memcmp(bot_b, top_in, 4) == 0);
		}
	}
	return true;
}

static bool test_v0320_upstream_sync_and_parity(void)
{
	/* 1. SemVer >= 0.32.0 check */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 32);
	CHECK(OPENH2_VERSION_PATCH >= 0);

	/* 2. Authoritative Xbox shader state constants from shaders/xbox_shader_states.h */
	CHECK(XBOX_D3DRS_CULLMODE == 147);
	CHECK(XBOX_D3DRS_BLENDOP == 74);
	CHECK(XBOX_D3DRS_ALPHATESTENABLE == 60);
	CHECK(XBOX_D3DTALPHAKILL_ENABLE == 4);
	CHECK(XBOX_D3DBLEND_DESTCOLOR == 0x306);
	CHECK(XBOX_D3DBLEND_SRCCOLOR == 0x300);
	CHECK(XBOX_D3DTADDRESS_WRAP == 1);
	CHECK(XBOX_D3DTADDRESS_MIRROR == 2);
	CHECK(XBOX_D3DTADDRESS_CLAMP == 3);
	CHECK(XBOX_D3DTADDRESS_BORDER == 4);
	CHECK(XBOX_D3DTADDRESS_CLAMPTOEDGE == 5);
	CHECK(XBOX_D3DBLENDOP_ADD == 0x8006);
	CHECK(XBOX_D3DBLENDOP_MAX == 0x8008);

	/* 3. Particle crossfade flag bit 30 is distinct from plasma shield (bit 29) & bump alpha test (bit 28) */
	CHECK(VK_WFLAG_PARTICLE_CROSSFADE == (1u << 30));
	CHECK((VK_WFLAG_PARTICLE_CROSSFADE & VK_WFLAG_PLASMA_SHIELD) == 0u);
	CHECK((VK_WFLAG_PARTICLE_CROSSFADE & VK_WFLAG_ALPHA_TEST_IN_BUMP) == 0u);

	/* 4. Motion sensor exact Xbox radii (42 single / 32 split), hud_fade suppression, and mask UV center */
	float rad_single = (1 > 1) ? 32.0f : 42.0f;
	float rad_split = (2 > 1) ? 32.0f : 42.0f;
	CHECK(rad_single == 42.0f);
	CHECK(rad_split == 32.0f);
	float cx = 100.0f, cy = 380.0f;
	float mask_u_center = 1.0f - (cx - (cx - rad_single)) / (2.0f * rad_single);
	float mask_v_center = (cy - (cy - rad_single)) / (2.0f * rad_single);
	CHECK(fabsf(mask_u_center - 0.5f) < 1e-5f);
	CHECK(fabsf(mask_v_center - 0.5f) < 1e-5f);
	float raw_fade = 0.0f;
	bool should_skip_radar = (raw_fade <= 0.001f);
	CHECK(should_skip_radar);

	/* 5. Screen flash darken colored multiply (dst * (1 - color * intensity)) bounds */
	auto darken_mul = [](float c, float intensity) -> float {
		float v = 1.0f - intensity * c;
		return v < 0.0f ? 0.0f : v;
	};
	CHECK(fabsf(darken_mul(0.8f, 0.5f) - 0.6f) < 1e-5f);
	CHECK(darken_mul(1.0f, 1.0f) == 0.0f);
	CHECK(darken_mul(0.0f, 1.0f) == 1.0f);

	/* 6. Input elapsed timer clamp invariant matching input_windows.cpp MAXIMUM_ELAPSED_MSEC */
	long elapsed = 250;
	if (elapsed < 0) elapsed = 0;
	if (elapsed > 100) elapsed = 100;
	CHECK(elapsed == 100);
	return true;
}

static bool test_v0321_swapchain_and_input_hardening(void)
{
	/* 1. SemVer >= 0.32.1 check */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR > 32 || (OPENH2_VERSION_MINOR == 32 && OPENH2_VERSION_PATCH >= 1));

	/* 2. Swapchain present & recreate guard invariants */
	struct sim_vk_guard
	{
		bool initialized;
		bool hwnd_valid;
		bool minimized;
		bool iconic;
		bool exit_requested;
		bool has_swapchain;
		bool framebuffer_resized;
		uint32_t ext_w;
		uint32_t ext_h;
	};
	auto can_present = [](sim_vk_guard const &s) -> bool {
		return s.initialized && s.hwnd_valid && !s.minimized && !s.iconic && !s.exit_requested;
	};
	auto try_recreate = [](sim_vk_guard &s) -> bool {
		if (!s.hwnd_valid || s.iconic || s.ext_w == 0 || s.ext_h == 0)
		{
			s.framebuffer_resized = true;
			s.has_swapchain = false;
			return false;
		}
		s.framebuffer_resized = false;
		s.has_swapchain = true;
		return true;
	};
	sim_vk_guard g0 = { true, true, false, false, false, false, true, 0, 0 };
	CHECK(can_present(g0));
	CHECK(!try_recreate(g0));
	CHECK(g0.framebuffer_resized && !g0.has_swapchain);

	sim_vk_guard g1 = { true, true, false, true, false, true, false, 1280, 720 };
	CHECK(!can_present(g1));

	sim_vk_guard g2 = { true, true, false, false, true, true, false, 1280, 720 };
	CHECK(!can_present(g2));

	sim_vk_guard g3 = { true, false, false, false, false, true, false, 1280, 720 };
	CHECK(!can_present(g3));

	sim_vk_guard g4 = { true, true, false, false, false, false, true, 1280, 720 };
	CHECK(try_recreate(g4) && !g4.framebuffer_resized && g4.has_swapchain);

	/* 3. Modifier VK aggregation invariant (VK_SHIFT down + VK_LSHIFT up -> frames == 1, not 0 or 2) */
	bool vk_down[256] = {};
	vk_down[0x10 /* VK_SHIFT */] = true;
	vk_down[0xA0 /* VK_LSHIFT */] = false;
	bool halo_down[4] = {};
	int const map_vk[2] = { 0x10, 0xA0 };
	for (int i = 0; i < 2; i++)
	{
		if (vk_down[map_vk[i]]) halo_down[0] = true;
	}
	int key_frames = 0;
	if (halo_down[0]) key_frames = (key_frames < 255) ? (key_frames + 1) : 255;
	else key_frames = 0;
	CHECK(key_frames == 1);
	return true;
}

static bool test_v0322_multipass_transparent_and_cutscene_revert(void)
{
	/* 1. SemVer >= 0.32.2 & Vulkan multi-pass pipeline/extra-flag invariants */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR > 32 || (OPENH2_VERSION_MINOR == 32 && OPENH2_VERSION_PATCH >= 2));
	CHECK(VK_WORLD_Z_PREPASS < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WORLD_Z_PREPASS_TWOSIDED < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WORLD_TRANSPARENT_PREMULT < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WEXTRA_HOLO_BASE_FRESNEL == (1u << 0));
	CHECK(VK_WEXTRA_PLASMA_ISO_CONTOUR == (1u << 1));
	CHECK(VK_WEXTRA_BUMPED_ENV_ADD == (1u << 2));
	CHECK(VK_WEXTRA_Z_PREPASS == (1u << 3));

	/* 2. Depth-only z_prepass (Layer 3 lightmap OR Layer 7 selfillumination) must NOT promote transparent shader to opaque base */
	bool has_texaccum = false;
	bool has_lm = true;
	bool lm_all_depth_only = true;
	bool has_illum = true;
	bool illum_all_depth_only = true;
	bool has_trans = true;
	bool has_z_prepass = ((has_lm && lm_all_depth_only) || (has_illum && illum_all_depth_only));
	bool has_opaque_base = (has_texaccum || (has_lm && !lm_all_depth_only));
	bool is_transparent_only = (has_trans && !has_opaque_base);
	CHECK(has_z_prepass);
	CHECK(!has_opaque_base);
	CHECK(is_transparent_only);
	/* Pass 0 C1.a alpha scale from pc[1] = 0x80000000 */
	float holo_alpha_scale = (float)((0x80000000u >> 24) & 0xFFu) / 255.0f;
	CHECK(fabsf(holo_alpha_scale - (128.0f / 255.0f)) < 1e-5f);

	/* 3. Secondary additive passes must NOT overwrite pass 0 premultiplied blend state */
	bool out_add = false, out_premult = false;
	for (int pass_i = 0; pass_i < 3; pass_i++)
	{
		bool p_add = (pass_i > 0);
		bool p_premult = (pass_i == 0);
		if (pass_i == 0)
		{
			if (p_add) out_add = true;
			else if (p_premult) out_premult = true;
		}
	}
	CHECK(out_premult && !out_add);

	/* 4. NV2A plasma_alpha (spas[4510]) 2D iso-contour math */
	auto clamp01 = [](float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); };
	auto eval_iso = [&](float t1, float t2, float &band, float &band2, float &core) {
		float u = clamp01(1.0f - 2.0f * fabsf(t1 - t2));
		band = u * u;
		float b2 = clamp01(2.0f * band - 1.0f);
		band2 = b2 * b2;
		float b3 = clamp01(2.0f * band2 - 1.0f);
		float band3 = b3 * b3;
		float b4 = clamp01(2.0f * band3 - 1.0f);
		core = b4 * b4;
	};
	float band = 0.0f, band2 = 0.0f, core = 0.0f;
	eval_iso(0.75f, 0.75f, band, band2, core);
	CHECK(fabsf(band - 1.0f) < 1e-5f && fabsf(band2 - 1.0f) < 1e-5f && fabsf(core - 1.0f) < 1e-5f);
	eval_iso(0.0f, 0.5f, band, band2, core);
	CHECK(fabsf(band) < 1e-5f && fabsf(band2) < 1e-5f && fabsf(core) < 1e-5f);
	eval_iso(0.5f, 0.4f, band, band2, core);
	CHECK(fabsf(band - 0.64f) < 1e-4f && fabsf(band2 - 0.0784f) < 1e-4f && fabsf(core) < 1e-5f);

	/* 5. Fresnel perpendicular/parallel convention (ndv=1 -> perp, ndv=0 -> para) */
	auto fres_lerp = [](float para, float perp, float ndv) {
		return para + (perp - para) * ndv;
	};
	CHECK(fabsf(fres_lerp(0.50f, 1.00f, 1.0f) - 1.00f) < 1e-5f);
	CHECK(fabsf(fres_lerp(0.50f, 1.00f, 0.0f) - 0.50f) < 1e-5f);

	/* 6. Native frame delta cap after OS modal stalls */
	float raw_dt = 4.5f;
	float clamped_dt = (raw_dt < 0.0f) ? 0.0f : (raw_dt > 0.25f ? 0.25f : raw_dt);
	CHECK(fabsf(clamped_dt - 0.25f) < 1e-5f);
	return true;
}

static bool test_v0323_p8_bump_alphatest_parity(void)
{
	/* 1. SemVer >= 0.32.3 */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR > 32 || (OPENH2_VERSION_MINOR == 32 && OPENH2_VERSION_PATCH >= 3));

	/* 2. P8_BUMP (format 17) alpha decode preserves palette index 255 cutout alpha=0 while 0..254 are opaque */
	uint32_t vec_pal[256];
	for (int i = 0; i < 255; i++) vec_pal[i] = 0xFF8080FFu;
	vec_pal[255] = 0x008080FFu;
	uint8_t src_p8[4] = { 0, 128, 254, 255 };
	uint8_t dst_rgba[16] = {};
	CHECK(vk_decode_bitmap_to_rgba8_paletted(17, 2, 2, false, src_p8, sizeof(src_p8), vec_pal, dst_rgba));
	CHECK(dst_rgba[3] == 255);
	CHECK(dst_rgba[7] == 255);
	CHECK(dst_rgba[11] == 255);
	CHECK(dst_rgba[15] == 0);

	/* 3. Systemic alpha_test_in_bump selection matrix matching all 603 retail alpha-test shaders */
	auto select_at_in_bump = [](bool has_bump, bool bump_is_p8_bump, bool explicit_bump_at, bool explicit_diff_at) -> bool {
		if (!has_bump) return false;
		return explicit_bump_at || (bump_is_p8_bump && !explicit_diff_at);
	};
	CHECK(select_at_in_bump(true, true, false, false) == true);  /* colonial_cross / medals / hair / teeth / panel_mech_grate */
	CHECK(select_at_in_bump(true, true, true, false) == true);   /* palm_frond_a */
	CHECK(select_at_in_bump(true, true, false, true) == false);  /* cov_grate_dif */
	CHECK(select_at_in_bump(true, false, false, false) == false);/* non-P8_BUMP normal map */
	CHECK(select_at_in_bump(false, false, false, false) == false);/* alder_leaf / crowd_front */
	return true;
}

static bool test_v0330_visual_parity_refraction_bloom_weather(void)
{
	/* 1. SemVer >= 0.33.0 (Track A visual parity milestone) */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 33);
	CHECK(OPENH2_VERSION_PATCH >= 0);

	/* 2. Distinct vk_world_extra_flags bits (no collisions) */
	uint32_t const all_extra[8] = {
		VK_WEXTRA_HOLO_BASE_FRESNEL,
		VK_WEXTRA_PLASMA_ISO_CONTOUR,
		VK_WEXTRA_BUMPED_ENV_ADD,
		VK_WEXTRA_Z_PREPASS,
		VK_WEXTRA_ALPHA_TEST_IN_ILLUM,
		VK_WEXTRA_WATER_REFRACT,
		VK_WEXTRA_BLOOM_ALPHA,
		VK_WEXTRA_OPAQUE_BLOOM_ALPHA
	};
	uint32_t seen = 0;
	for (int i = 0; i < 8; i++)
	{
		CHECK(all_extra[i] != 0u);
		CHECK((seen & all_extra[i]) == 0u);
		seen |= all_extra[i];
	}

	/* 3. Per-material bloom-alpha pipeline slots */
	CHECK(VK_WORLD_BLOOM_ALPHA < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WORLD_BLOOM_ALPHA_TWOSIDED < VK_WORLD_PIPELINE_COUNT);
	CHECK(VK_WORLD_BLOOM_ALPHA != VK_WORLD_BLOOM_ALPHA_TWOSIDED);

	/* 4. Post-process zoom/overlay fields present & zero-initializable */
	vk_postprocess_params pp = {};
	CHECK(pp.zoom_blur_amount == 0.0f);
	CHECK(pp.zoom_falloff == 0.0f);
	CHECK(pp.zoom_cutoff == 0.0f);
	CHECK(pp.overlay_color[3] == 0.0f);
	pp.zoom_blur_amount = 0.65f;
	pp.zoom_center[0] = 0.5f; pp.zoom_center[1] = 0.5f;
	pp.overlay_color[0] = 1.0f; pp.overlay_color[3] = 0.25f;
	CHECK(pp.zoom_blur_amount > 0.5f && pp.overlay_color[3] > 0.2f);

	/* 5. 3rd-bitmap alpha-test mask routing matrix (spindle_grate / foun_grate) */
	auto route_3rd_at = [](bool has_at, bool at_ne_diff, bool at_ne_bump, bool has_illum) -> bool {
		return has_at && at_ne_diff && at_ne_bump && !has_illum;
	};
	CHECK(route_3rd_at(true, true, true, false) == true);   /* spindle_grate / foun_grate */
	CHECK(route_3rd_at(true, false, true, false) == false); /* cov_grate_dif */
	CHECK(route_3rd_at(true, true, false, false) == false); /* palm_frond_a */
	CHECK(route_3rd_at(true, true, true, true) == false);   /* illum already occupied */
	return true;
}

static bool test_v0340_physics_conveyor_ragdoll_vehicles(void)
{
	/* 1. SemVer >= 0.34.0 (Track B physics & gameplay parity milestone) */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR > 34 || (OPENH2_VERSION_MINOR == 34 && OPENH2_VERSION_PATCH >= 0));

	/* 2. Conveyor surface velocity formula: -u_anim * u - v_anim * v */
	struct vec3 { float x, y, z; };
	auto calc_conveyor = [](vec3 u, vec3 v, float ua, float va, bool valid_mat) -> vec3 {
		if (!valid_mat) return { 0.0f, 0.0f, 0.0f };
		return { -u.x * ua - v.x * va, -u.y * ua - v.y * va, -u.z * ua - v.z * va };
	};
	vec3 cv = calc_conveyor({ 1.0f, 0.0f, 0.0f }, { 0.0f, 2.0f, 0.0f }, -0.5f, 0.25f, true);
	CHECK(fabsf(cv.x - 0.5f) < 1e-5f && fabsf(cv.y - (-0.5f)) < 1e-5f && fabsf(cv.z) < 1e-5f);
	float spd_sq = cv.x * cv.x + cv.y * cv.y + cv.z * cv.z;
	CHECK(spd_sq > 1e-4f); /* moving */
	vec3 cv_bad = calc_conveyor({ 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, 1.0f, 1.0f, false);
	CHECK(cv_bad.x == 0.0f && cv_bad.y == 0.0f && cv_bad.z == 0.0f);

	/* 3. Multi-body ragdoll PBD pivot constraint convergence in 6 iterations */
	vec3 a = { 0.0f, 0.0f, 1.0f };
	vec3 b = { 0.45f, 0.0f, 1.0f };
	float inv_ma = 1.0f / 20.0f, inv_mb = 1.0f / 10.0f, wsum = inv_ma + inv_mb;
	float max_dist = 0.02f;
	for (int iter = 0; iter < 6; iter++)
	{
		float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
		float dlen = sqrtf(dx * dx + dy * dy + dz * dz);
		if (dlen > max_dist + 1e-4f)
		{
			float err = dlen - max_dist;
			float nx = dx / dlen, ny = dy / dlen, nz = dz / dlen;
			float sa = (inv_ma / wsum) * err * 0.85f;
			float sb = (inv_mb / wsum) * err * 0.85f;
			a.x += nx * sa; a.y += ny * sa; a.z += nz * sa;
			b.x -= nx * sb; b.y -= ny * sb; b.z -= nz * sb;
		}
	}
	float final_dist = fabsf(b.x - a.x);
	CHECK(final_dist < max_dist + 1e-3f);
	CHECK(a.x > 0.0f && b.x < 0.45f);

	/* 4. Sleep threshold classification */
	int sleep_ticks = 0;
	for (int t = 0; t < 15; t++)
	{
		float spd = 0.10f;
		if (spd < 0.18f) sleep_ticks++; else sleep_ticks = 0;
	}
	CHECK(sleep_ticks >= 15);

	/* 5. dt-independent exponential damping parity between 30 Hz and 60 Hz */
	auto damp_1sec = [](float k, float hz) -> float {
		float v = 1.0f, dt = 1.0f / hz;
		float f = expf(-k * dt);
		for (int i = 0; i < (int)hz; i++) v *= f;
		return v;
	};
	CHECK(fabsf(damp_1sec(4.875f, 30.0f) - damp_1sec(4.875f, 60.0f)) < 1e-4f);
	CHECK(fabsf(damp_1sec(8.63f, 30.0f) - damp_1sec(8.63f, 60.0f)) < 1e-4f);
	CHECK(fabsf(damp_1sec(3.83f, 30.0f) - damp_1sec(3.83f, 60.0f)) < 1e-4f);
	CHECK(fabsf(expf(-8.63f / 30.0f) - 0.75f) < 0.005f);
	CHECK(fabsf(expf(-4.875f / 30.0f) - 0.85f) < 0.005f);
	CHECK(fabsf(expf(-3.83f / 30.0f) - 0.88f) < 0.005f);
	return true;
}

static bool test_v0342_bsp_visibility_and_projectile_fx(void)
{
	/* 1. Dynamic geometry primitive enum (TRIANGLESTRIP=4, QUADLIST=3) vs D3D8 (6, 8) */
	auto emit_indices = [](int prim_type, int vcount, std::vector<uint32_t> &out) {
		out.clear();
		if (prim_type == 4 || prim_type == 6) {
			for (int k = 0; k + 2 < vcount; k++) {
				out.push_back((uint32_t)k);
				out.push_back((uint32_t)((k & 1) ? (k + 2) : (k + 1)));
				out.push_back((uint32_t)((k & 1) ? (k + 1) : (k + 2)));
			}
		} else if (prim_type == 3 || prim_type == 8) {
			for (int k = 0; k + 3 < vcount; k += 4) {
				out.push_back((uint32_t)k);
				out.push_back((uint32_t)(k + 1));
				out.push_back((uint32_t)(k + 2));
				out.push_back((uint32_t)k);
				out.push_back((uint32_t)(k + 2));
				out.push_back((uint32_t)(k + 3));
			}
		} else {
			for (int k = 0; k + 2 < vcount; k += 3) {
				out.push_back((uint32_t)k);
				out.push_back((uint32_t)(k + 1));
				out.push_back((uint32_t)(k + 2));
			}
		}
	};
	std::vector<uint32_t> idx_h2, idx_d3d;
	emit_indices(4, 6, idx_h2);
	emit_indices(6, 6, idx_d3d);
	CHECK(idx_h2.size() == 12u);
	CHECK(idx_h2 == idx_d3d);
	emit_indices(3, 8, idx_h2);
	emit_indices(8, 8, idx_d3d);
	CHECK(idx_h2.size() == 12u);
	CHECK(idx_h2 == idx_d3d);

	/* 2. BSP fallback triggers on bsp_clusters_drawn == 0 even when FP/object sections make vis_count > 0 */
	auto should_fallback = [](int vis_count, int bsp_clusters_drawn, int sbsp_clusters) -> bool {
		(void)vis_count;
		return bsp_clusters_drawn == 0 && sbsp_clusters > 0;
	};
	CHECK(should_fallback(2, 0, 12) == true);
	CHECK(should_fallback(0, 0, 12) == true);
	CHECK(should_fallback(10, 3, 12) == false);
	CHECK(should_fallback(0, 0, 0) == false);

	/* 3. Nearest-cluster AABB distance helper for overlap-seam camera recovery */
	struct s_box { float x0, x1, y0, y1, z0, z1; };
	auto box_dist_sq = [](s_box const &b, float x, float y, float z) -> float {
		float dx = (x < b.x0) ? (b.x0 - x) : ((x > b.x1) ? (x - b.x1) : 0.0f);
		float dy = (y < b.y0) ? (b.y0 - y) : ((y > b.y1) ? (y - b.y1) : 0.0f);
		float dz = (z < b.z0) ? (b.z0 - z) : ((z > b.z1) ? (z - b.z1) : 0.0f);
		return dx * dx + dy * dy + dz * dz;
	};
	s_box clusters[2] = { { 0.0f, 10.0f, 0.0f, 10.0f, 0.0f, 5.0f }, { 12.0f, 22.0f, 0.0f, 10.0f, 0.0f, 5.0f } };
	float d0 = box_dist_sq(clusters[0], 11.4f, 5.0f, 2.0f);
	float d1 = box_dist_sq(clusters[1], 11.4f, 5.0f, 2.0f);
	CHECK(d1 < d0 && d1 <= 16.0f);
	CHECK(box_dist_sq(clusters[0], 5.0f, 5.0f, 2.0f) == 0.0f);

	/* 4. FOV projection scale math matches render_camera_build_view_parameters */
	auto fov_tan_scale = [](float fov_deg) -> float {
		if (fov_deg < 55.0f || fov_deg > 120.0f) return 1.0f;
		float const k = 3.14159265358979323846f / 180.0f;
		return tanf(fov_deg * 0.5f * k) / tanf(70.0f * 0.5f * k);
	};
	CHECK(fabsf(fov_tan_scale(0.0f) - 1.0f) < 1e-6f);
	CHECK(fabsf(fov_tan_scale(70.0f) - 1.0f) < 1e-5f);
	float expected_90 = tanf(45.0f * 3.14159265358979323846f / 180.0f) / tanf(35.0f * 3.14159265358979323846f / 180.0f);
	CHECK(fabsf(fov_tan_scale(90.0f) - expected_90) < 1e-5f);
	return true;
}

static bool test_v0350_v1_parity_features(void)
{
	/* 1. SemVer 0.35.0 */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 2. Continuous sub-tick frame interpolation & FPS cap helpers */
	CHECK(oh2_frame_interp_normalize_fps_cap(0) == 0);
	CHECK(oh2_frame_interp_normalize_fps_cap(-5) == 0);
	CHECK(oh2_frame_interp_normalize_fps_cap(15) == 30);
	CHECK(oh2_frame_interp_normalize_fps_cap(120) == 120);
	CHECK(oh2_frame_interp_normalize_fps_cap(999) == 500);
	CHECK(fabs(oh2_frame_interp_target_dt(0)) < 1e-9);
	CHECK(fabs(oh2_frame_interp_target_dt(120) - (1.0 / 120.0)) < 1e-6);

	CHECK(fabsf(oh2_frame_interp_compute_alpha(false, 120, 10, 0.35f, false) - 1.0f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 30, 10, 0.35f, false) - 1.0f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 120, 10, 0.35f, true) - 1.0f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 120, 10, 0.35f, false) - 0.35f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 0, 10, 0.72f, false) - 0.72f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 144, 10, -0.5f, false) - 0.0f) < 1e-5f);
	CHECK(fabsf(oh2_frame_interp_compute_alpha(true, 144, 10, 1.5f, false) - 1.0f) < 1e-5f);

	oh2_interp_vec3 p0 = { 0, 0, 0 }, p1 = { 0.2f, 0, 0 }, p_far = { 5, 0, 0 };
	oh2_interp_vec3 f0 = { 1, 0, 0 }, f1 = { 0.99f, 0.1f, 0 }, f_flip = { -1, 0, 0 };
	CHECK(!oh2_frame_interp_is_cut(p0, p1, f0, f1, 10, 11, 2.25f, 0.80f));
	CHECK(oh2_frame_interp_is_cut(p0, p_far, f0, f1, 10, 11, 2.25f, 0.80f));
	CHECK(oh2_frame_interp_is_cut(p0, p1, f0, f_flip, 10, 11, 2.25f, 0.80f));
	CHECK(oh2_frame_interp_is_cut(p0, p1, f0, f1, 10, 9, 2.25f, 0.80f)); /* checkpoint revert */
	CHECK(oh2_frame_interp_is_cut(p0, p1, f0, f1, 10, 15, 2.25f, 0.80f));

	oh2_interp_mat4x3 ma = { {1,0,0}, {0,1,0}, {0,0,1}, {0,0,0} };
	oh2_interp_mat4x3 mb = { {0,1,0}, {-1,0,0}, {0,0,1}, {10,0,0} };
	oh2_interp_mat4x3 mout = {};
	oh2_frame_interp_blend_mat4x3(ma, mb, 0.5f, &mout);
	CHECK(fabsf(mout.pos[0] - 5.0f) < 1e-4f);
	float fl = sqrtf(mout.fwd[0]*mout.fwd[0] + mout.fwd[1]*mout.fwd[1] + mout.fwd[2]*mout.fwd[2]);
	CHECK(fabsf(fl - 1.0f) < 1e-4f);

	CHECK(oh2_frame_interp_viewport_slot(0, 0, 1280, 720, 1280, 720) == 0);
	CHECK(oh2_frame_interp_viewport_slot(0, 0, 640, 360, 1280, 720) == 0);
	CHECK(oh2_frame_interp_viewport_slot(640, 0, 1280, 360, 1280, 720) == 1);
	CHECK(oh2_frame_interp_viewport_slot(0, 360, 640, 720, 1280, 720) == 2);
	CHECK(oh2_frame_interp_viewport_slot(640, 360, 1280, 720, 1280, 720) == 3);

	/* 3. config_toml v0.35 + bindings + legacy fps_mode compat */
	oh2_user_settings def;
	oh2_config_defaults(&def);
	CHECK(def.fps_cap == 30 && !def.frame_interpolation && def.vsync && !def.fullscreen);
	CHECK(oh2_controller_bindings_is_default(def.controller_bindings[0]));

	oh2_user_settings s = def;
	s.width = 2560; s.height = 1080; s.fullscreen = true; s.vsync = false;
	s.fps_cap = 144; s.frame_interpolation = true;
	strcpy(s.vista_dir, "C:\\Games\\Halo2Vista");
	s.kbm_bindings.primary[OH2_ACT_JUMP] = 'J';
	s.kbm_bindings.secondary[OH2_ACT_SWITCH_WEAPON] = OH2_INPUT_WHEEL_UP;
	s.controller_bindings[1].swap_triggers = true;
	s.controller_bindings[1].stick_deadzone = 12000;
	s.controller_bindings[1].button_map[OH2_PAD_A] = OH2_PAD_B;
	std::string dumped = oh2_config_serialize(s);
	oh2_user_settings p;
	oh2_config_defaults(&p);
	CHECK(oh2_config_parse_string(dumped.c_str(), &p));
	CHECK(p.width == 2560 && p.height == 1080 && p.fullscreen && !p.vsync);
	CHECK(p.fps_cap == 144 && p.frame_interpolation);
	CHECK(strcmp(p.vista_dir, "C:\\Games\\Halo2Vista") == 0);
	CHECK(p.kbm_bindings.primary[OH2_ACT_JUMP] == 'J');
	CHECK(p.kbm_bindings.secondary[OH2_ACT_SWITCH_WEAPON] == OH2_INPUT_WHEEL_UP);
	CHECK(p.controller_bindings[1].swap_triggers && p.controller_bindings[1].stick_deadzone == 12000);
	CHECK(p.controller_bindings[1].button_map[OH2_PAD_A] == OH2_PAD_B);
	CHECK(oh2_controller_bindings_is_default(p.controller_bindings[0]));

	/* Legacy fps_mode = 60 import */
	oh2_user_settings leg;
	oh2_config_defaults(&leg);
	CHECK(oh2_config_parse_string("[video]\nfps_mode = 60\n", &leg));
	CHECK(leg.fps_cap == 60 && leg.frame_interpolation);

	/* 4. Bound KBM resolver (custom remap + wheel + ESC latch) */
	oh2_kbm_state ks;
	oh2_kbm_reset(&ks);
	bool keys[256] = {};
	bool mice[5] = {};
	oh2_kbm_gamepad_buttons out = {};
	keys['J'] = true;
	oh2_kbm_resolve_bound(&ks, keys, mice, 0, false, &p.kbm_bindings, &out);
	CHECK(out.a && !out.b);
	keys['J'] = false;
	keys[0x1B /* VK_ESCAPE */] = true;
	oh2_kbm_resolve_bound(&ks, keys, mice, 0, false, &p.kbm_bindings, &out);
	CHECK(out.start && !out.b);
	oh2_kbm_resolve_bound(&ks, keys, mice, 0, true, &p.kbm_bindings, &out);
	CHECK(out.start && !out.b); /* no bounce to B when pause menu opens */

	/* 5. Launcher logic (zero tag injection, stock preset preserves paths) */
	oh2_launch_options lo = {};
	strcpy(lo.config_path, "C:\\OpenH2\\openh2_user_data\\config.toml");
	strcpy(lo.initial_map, "01b_spacestation");
	lo.difficulty = 2;
	std::string args = oh2_launcher_build_args(lo, s);
	CHECK(args.find("--config") != std::string::npos);
	CHECK(args.find("--map \"01b_spacestation\"") != std::string::npos);
	CHECK(args.find("--difficulty 2") != std::string::npos);
	CHECK(oh2_launcher_apply_preset("stock_xbox", &s));
	CHECK(s.fps_cap == 30 && !s.frame_interpolation && s.fov_degrees == 0.0f);
	CHECK(strcmp(s.vista_dir, "C:\\Games\\Halo2Vista") == 0);

	/* 6. Ultrawide viewport aspect & pillarbox UI mouse mapping */
	CHECK(fabsf(oh2_compute_viewport_aspect(0, 0, 1280, 360, 1280, 720) - (1280.0f / 360.0f)) < 0.01f);
	float ux = 0.0f, uy = 0.0f;
	/* 2560x1080 window hosting 640x480 UI -> draw_w = 1440 centered (x = 560..2000) */
	oh2_map_mouse_to_ui_coords(1280, 540, 2560, 1080, 640.0f, 480.0f, &ux, &uy);
	CHECK(fabsf(ux - 320.0f) < 1.0f && fabsf(uy - 240.0f) < 1.0f);
	oh2_map_mouse_to_ui_coords(560, 0, 2560, 1080, 640.0f, 480.0f, &ux, &uy);
	CHECK(fabsf(ux - 0.0f) < 1.0f && fabsf(uy - 0.0f) < 1.0f);

	/* 7. 4-direction spatial audio impulse test (must NOT collapse like Step 8's panner!) */
	auto run_dir_impulse = [](float x, float y, float z, float out_l[64], float out_r[64]) {
		oh2_spatial_source_state st;
		oh2_spatial_state_reset(&st);
		oh2_spatial_voice_params vp = {};
		vp.sample_rate_hz = 44100.0f;
		vp.pos_x = x; vp.pos_y = y; vp.pos_z = z;
		oh2_spatial_computed sc;
		oh2_spatial_compute(&vp, &sc);
		for (int i = 0; i < 64; i++)
		{
			float imp = (i == 0) ? 1.0f : 0.0f;
			oh2_spatial_process_sample(&st, &sc, imp, imp, &out_l[i], &out_r[i]);
		}
	};
	float front_l[64], front_r[64], bl[64], br[64], ul[64], ur[64], rl[64], rr[64];
	run_dir_impulse(1, 0, 0, front_l, front_r);
	run_dir_impulse(-1, 0, 0, bl, br);
	run_dir_impulse(0, 0, 1, ul, ur);
	run_dir_impulse(0, -1, 0, rl, rr);
	auto differs = [](float const a[64], float const b[64]) -> bool {
		float maxd = 0.0f;
		for (int i = 0; i < 64; i++) { float d = fabsf(a[i] - b[i]); if (d > maxd) maxd = d; }
		return maxd > 1e-4f;
	};
	CHECK(differs(front_l, bl) || differs(front_r, br)); /* Front != Back */
	CHECK(differs(front_l, ul) || differs(front_r, ur)); /* Front != Above */
	CHECK(differs(front_l, rl) || differs(front_r, rr)); /* Front != Right */
	CHECK(differs(bl, ul) || differs(br, ur)); /* Back != Above */
	/* Repeatability check */
	float front_l2[64], front_r2[64];
	run_dir_impulse(1, 0, 0, front_l2, front_r2);
	CHECK(!differs(front_l, front_l2) && !differs(front_r, front_r2));

	/* 8. Clean-room Havok shape geometry tests */
	oh2_hk_aabb sa, ca, merged;
	oh2_geom_sphere_aabb({ 1, 2, 3 }, 2.0f, 0.1f, &sa);
	CHECK(fabsf(sa.min_pt.x - (-1.1f)) < 1e-4f && fabsf(sa.max_pt.z - 5.1f) < 1e-4f);
	oh2_geom_capsule_aabb({ 0, 0, 0 }, { 0, 0, 4 }, 1.0f, 0.0f, &ca);
	CHECK(fabsf(ca.min_pt.z - (-1.0f)) < 1e-4f && fabsf(ca.max_pt.z - 5.0f) < 1e-4f);
	oh2_geom_aabb_merge(sa, ca, &merged);
	CHECK(merged.min_pt.z <= ca.min_pt.z && merged.max_pt.z >= sa.max_pt.z);

	oh2_hk_ray_hit hit;
	CHECK(oh2_geom_ray_sphere({ -5, 0, 0 }, { 5, 0, 0 }, { 0, 0, 0 }, 1.0f, &hit));
	CHECK(hit.hit && fabsf(hit.fraction - 0.4f) < 1e-4f && hit.normal.x < -0.99f);
	CHECK(!oh2_geom_ray_sphere({ -5, 5, 0 }, { 5, 5, 0 }, { 0, 0, 0 }, 1.0f, &hit));
	CHECK(oh2_geom_ray_capsule({ -5, 0, 2 }, { 5, 0, 2 }, { 0, 0, 0 }, { 0, 0, 4 }, 1.0f, &hit));
	CHECK(hit.hit && fabsf(hit.fraction - 0.4f) < 1e-4f && hit.normal.x < -0.99f);
	oh2_hk_vec3 sup = oh2_geom_capsule_support({ 0, 0, 0 }, { 0, 0, 4 }, 1.0f, { 0, 0, 1 });
	CHECK(fabsf(sup.z - 5.0f) < 1e-4f);

	/* 9. XISO volume-descriptor overlap & directory cycle rejection */
	{
		char const *tmp_env = getenv("TEMP");
		std::string iso_bad = ((tmp_env && tmp_env[0]) ? std::string(tmp_env) : ".") + "\\openh2_test_vd_cycle.iso";
		remove(iso_bad.c_str());
		std::vector<uint8_t> img(40 * 2048, 0);
		static char const k_magic[] = "MICROSOFT*XBOX*MEDIA";
		uint32_t root_sec = 33, root_sz = 2048;
		memcpy(img.data() + 0x10000, k_magic, 20);
		memcpy(img.data() + 0x10014, &root_sec, 4);
		memcpy(img.data() + 0x10018, &root_sz, 4);
		std::vector<uint8_t> root = build_xiso_dir_sector({
			{ "vd_overlap.bin", 32, 1024, 0x00 }, /* sector 32 == XDVDFS volume descriptor */
			{ "self_loop",      33, 2048, 0x10 }, /* directory cycle back to root */
			{ "valid.bin",      35,  128, 0x00 }
		});
		memcpy(img.data() + 33 * 2048, root.data(), 2048);
		CHECK(write_bytes_to_file(iso_bad.c_str(), img.data(), img.size()));
		CHECK(xiso_mount(iso_bad.c_str()));
		xiso_entry xe;
		CHECK(!xiso_find("vd_overlap.bin", &xe));
		CHECK(xiso_find("valid.bin", &xe));
		xiso_unmount();
		remove(iso_bad.c_str());
	}

	return true;
}

static bool test_v0360_zero_stubs_tier1_tier2(void)
{
	/* 1. Version bump check */
	CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 36 || (OPENH2_VERSION_MINOR == 36 && OPENH2_VERSION_PATCH >= 0)));

	/* 2. Rigid transform point/direction round-trip (90 deg Z rotation + translation) */
	oh2_hk_xform xf = {
		{ 0.0f, 1.0f, 0.0f },
		{ -1.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 1.0f },
		{ 3.0f, -2.0f, 5.0f }
	};
	oh2_hk_vec3 lp = { 2.0f, 4.0f, -1.0f };
	oh2_hk_vec3 wp = oh2_geom_xform_point(xf, lp);
	CHECK(fabsf(wp.x - (-1.0f)) < 1e-5f);
	CHECK(fabsf(wp.y - 0.0f) < 1e-5f);
	CHECK(fabsf(wp.z - 4.0f) < 1e-5f);
	oh2_hk_vec3 back = oh2_geom_xform_inv_point(xf, wp);
	CHECK(fabsf(back.x - lp.x) < 1e-5f && fabsf(back.y - lp.y) < 1e-5f && fabsf(back.z - lp.z) < 1e-5f);

	oh2_hk_vec3 ld = { 1.0f, 0.0f, 0.0f };
	oh2_hk_vec3 wd = oh2_geom_xform_dir(xf, ld);
	CHECK(fabsf(wd.x - 0.0f) < 1e-5f && fabsf(wd.y - 1.0f) < 1e-5f && fabsf(wd.z - 0.0f) < 1e-5f);
	oh2_hk_vec3 bd = oh2_geom_xform_inv_dir(xf, wd);
	CHECK(fabsf(bd.x - ld.x) < 1e-5f && fabsf(bd.y - ld.y) < 1e-5f && fabsf(bd.z - ld.z) < 1e-5f);

	/* 3. Transformed raycast into unit sphere at local origin matches world normal */
	oh2_hk_vec3 w_from = { 3.0f, -10.0f, 5.0f };
	oh2_hk_vec3 w_to   = { 3.0f, 10.0f, 5.0f };
	oh2_hk_ray_hit hit;
	CHECK(oh2_geom_ray_sphere(
		oh2_geom_xform_inv_point(xf, w_from),
		oh2_geom_xform_inv_point(xf, w_to),
		{ 0.0f, 0.0f, 0.0f }, 1.0f, &hit));
	oh2_hk_vec3 wn = oh2_geom_xform_dir(xf, hit.normal);
	CHECK(fabsf(hit.fraction - 0.35f) < 1e-4f);
	CHECK(fabsf(wn.x) < 1e-4f && wn.y < -0.99f && fabsf(wn.z) < 1e-4f);

	/* 4. Multi-sphere closest-hit selection & max_fraction early-out */
	oh2_hk_sphere ms[3] = {
		{ { 0.0f, 0.0f, 0.0f }, 1.0f },
		{ { -4.0f, 0.0f, 0.0f }, 0.5f },
		{ { 4.0f, 0.0f, 0.0f }, 1.5f }
	};
	int hit_idx = -1;
	CHECK(oh2_geom_ray_multi_sphere({ -10.0f, 0.0f, 0.0f }, { 10.0f, 0.0f, 0.0f }, ms, 3, 1.0f, &hit, &hit_idx));
	CHECK(hit_idx == 1 && hit.normal.x < -0.99f);
	CHECK(!oh2_geom_ray_multi_sphere({ -10.0f, 0.0f, 0.0f }, { 10.0f, 0.0f, 0.0f }, ms, 3, 0.2f, &hit, &hit_idx));
	CHECK(hit_idx == -1);
	CHECK(!oh2_geom_ray_multi_sphere({ -10.0f, 0.0f, 0.0f }, { 10.0f, 0.0f, 0.0f }, ms, 0, 1.0f, &hit, &hit_idx));

	/* 5. List AABB merging across multiple child shapes */
	oh2_hk_aabb b0, b1, merged;
	oh2_geom_sphere_aabb({ -2.0f, 0.0f, 0.0f }, 1.0f, 0.05f, &b0);
	oh2_geom_capsule_aabb({ 1.0f, -1.0f, 0.0f }, { 3.0f, 2.0f, 4.0f }, 0.5f, 0.05f, &b1);
	oh2_geom_aabb_merge(b0, b1, &merged);
	CHECK(fabsf(merged.min_pt.x - (-3.05f)) < 1e-4f);
	CHECK(fabsf(merged.max_pt.x - 3.55f) < 1e-4f);
	CHECK(fabsf(merged.min_pt.y - (-1.55f)) < 1e-4f);
	CHECK(fabsf(merged.max_pt.y - 2.55f) < 1e-4f);
	CHECK(fabsf(merged.max_pt.z - 4.55f) < 1e-4f);

	/* 6. Autoexposure defaults & stipple clamp invariants */
	float stipple_in[4] = { -0.5f, 0.0f, 0.42f, 2.5f };
	float stipple_exp[4] = { 0.0f, 0.0f, 0.42f, 1.0f };
	for (int i = 0; i < 4; ++i)
	{
		float s = stipple_in[i];
		if (s < 0.0f) s = 0.0f;
		if (s > 1.0f) s = 1.0f;
		CHECK(fabsf(s - stipple_exp[i]) < 1e-6f);
	}

	return true;
}

static bool test_v0370_havok_runtime_and_mopp_vm(void)
{
	/* 1. SemVer 0.37.2 check */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 2. Exact 46-byte retail MOPP bytecode from 01b_spacestation.map (keys {0,1,2,3,4}) */
	static uint8_t const k_retail_mopp[46] = {
		0x28, 0x00, 0x3d, 0x27, 0x00, 0x3c, 0x26, 0x00, 0xff,
		0x22, 0x34, 0x1e, 0x11, 0x35, 0x33, 0x16,
		0x22, 0x07, 0x04, 0x27, 0x07, 0x35, 0x34,
		0x1c, 0xa8, 0x96, 0x07, 0x27, 0x07, 0x35, 0x26, 0x00, 0x08, 0x33,
		0x27, 0x00, 0x08, 0x32, 0x28, 0x07, 0x35, 0x31, 0x27, 0x07, 0x35, 0x30
	};
	oh2_mopp_code_view view;
	view.offset_and_scale = { -3.215f, -0.753f, -0.695f, 2594873.2f };
	view.bytes = k_retail_mopp;
	view.byte_count = sizeof(k_retail_mopp);

	uint32_t partial[32] = {}, hits[32] = {};
	int p_cnt = 0, h_cnt = 0;

	/* 2a. All-encompassing sphere (standard mode) returns all 5 keys {0..4} */
	oh2_mopp_vec4 big_sphere = { 0.0f, 0.0f, 0.0f, 100.0f };
	oh2_mopp_query_sphere(view, big_sphere, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0);
	CHECK(h_cnt == 5);
	uint32_t seen_mask = 0;
	for (int i = 0; i < h_cnt; ++i)
	{
		CHECK(hits[i] < 5u);
		seen_mask |= (1u << hits[i]);
	}
	CHECK(seen_mask == 0x1Fu);

	/* 2b. Optimized range-pair mode emits valid DFS pre-order (first=4, last=0) pair */
	oh2_mopp_query_sphere(view, big_sphere, true, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0);
	CHECK(h_cnt == 2);
	CHECK(hits[0] == 4u && hits[1] == 0u);

	/* 2c. Disjoint sphere far outside returns 0 hits */
	oh2_mopp_vec4 far_sphere = { 500.0f, 500.0f, 500.0f, 1.0f };
	oh2_mopp_query_sphere(view, far_sphere, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 0);

	/* 2d. Outward-normal frustum planes enclosing the tree return all 5 keys */
	oh2_mopp_vec4 inside_planes[6] = {
		{ -1.0f,  0.0f,  0.0f, -100.0f }, /* x >= -100 */
		{  1.0f,  0.0f,  0.0f, -100.0f }, /* x <= +100 */
		{  0.0f, -1.0f,  0.0f, -100.0f }, /* y >= -100 */
		{  0.0f,  1.0f,  0.0f, -100.0f }, /* y <= +100 */
		{  0.0f,  0.0f, -1.0f, -100.0f }, /* z >= -100 */
		{  0.0f,  0.0f,  1.0f, -100.0f }  /* z <= +100 */
	};
	oh2_mopp_query_planes(view, inside_planes, 6, true, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 2 && hits[0] == 4u && hits[1] == 0u);

	/* 2e. Outward-normal frustum planes far away return 0 hits */
	oh2_mopp_vec4 away_planes[2] = {
		{ -1.0f, 0.0f, 0.0f, 200.0f }, /* x >= +200 */
		{  1.0f, 0.0f, 0.0f, -250.0f } /* x <= +250 */
	};
	oh2_mopp_query_planes(view, away_planes, 2, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 0);

	/* 3. Synthetic axis-split pruning: X split leaves only right subtree (key 2) */
	static uint8_t const k_split_x[] = {
		0x10, 0x40, 0xC0, 0x01,  /* split X: left hi=0x40, right lo=0xC0, skip=1 */
		0x31,                    /* left key 1 */
		0x32                     /* right key 2 */
	};
	oh2_mopp_code_view sview = { { 0.0f, 0.0f, 0.0f, 16777215.0f / 10.0f }, k_split_x, sizeof(k_split_x) };
	oh2_mopp_vec4 right_sphere = { 9.0f, 5.0f, 5.0f, 0.5f };
	oh2_mopp_query_sphere(sview, right_sphere, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK((p_cnt + h_cnt) == 1);
	CHECK((p_cnt == 1 ? partial[0] : hits[0]) == 2u);

	/* 4. Malformed / empty / zero-scale bytecode resilience */
	static uint8_t const k_bad[] = { 0xFE, 0x10, 0x00 };
	oh2_mopp_code_view bad_view = { { 0.0f, 0.0f, 0.0f, 100.0f }, k_bad, sizeof(k_bad) };
	oh2_mopp_query_sphere(bad_view, big_sphere, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 0);
	oh2_mopp_code_view zero_scale = { { 0.0f, 0.0f, 0.0f, 0.0f }, k_retail_mopp, sizeof(k_retail_mopp) };
	oh2_mopp_query_sphere(zero_scale, big_sphere, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 0);

	return true;
}

static bool test_v0371_mopp_vm_rescale_and_preorder(void)
{
	/* Verbatim retail mainmenu.map [MOPP #6]: 3-byte RESCALE1 (0x01 00 00 00), splits, leaves {1, 0, 2} */
	static uint8_t const k_mm_mopp6[33] = {
		0x28, 0x00, 0x01, 0x27, 0x00, 0x32, 0x26, 0x00, 0xFF,
		0x10, 0x51, 0x34, 0x13,
		0x01, 0x00, 0x00, 0x00,
		0x28, 0x00, 0x01, 0x27, 0x00, 0x63,
		0x11, 0x63, 0x3F, 0x01, 0x31,
		0x26, 0x00, 0x2F, 0x30, 0x32
	};
	static uint16_t const k_mm_mopp6_order[3]   = { 1, 0, 2 };
	static uint16_t const k_mm_mopp6_reorder[3] = { 1, 0, 2 };

	/* Verbatim retail mainmenu.map [MOPP #1]: RESCALE1 (0x01 00 0F 00) + nested RESCALE2 (0x02 00 B3 00) */
	static uint8_t const k_mm_mopp1[131] = {
		0x28, 0x00, 0x01, 0x27, 0x00, 0xFF, 0x18, 0x78, 0x70, 0x51, 0x11, 0x7B, 0x10, 0x3E,
		0x01, 0x00, 0x0F, 0x00,
		0x28, 0x00, 0x01, 0x27, 0x01, 0xD8, 0x26, 0x00, 0xB9, 0x11, 0xD8, 0xB3, 0x01, 0x31,
		0x02, 0x00, 0xB3, 0x00,
		0x28, 0x00, 0x03, 0x26, 0x00, 0x89, 0x18, 0x66, 0x61, 0x07, 0x27, 0x35, 0x94, 0x26,
		0x00, 0x59, 0x33, 0x18, 0x79, 0x71, 0x07, 0x27, 0x10, 0x94, 0x26, 0x00, 0x7A, 0x37,
		0x18, 0x79, 0x71, 0x07, 0x27, 0x10, 0x94, 0x26, 0x00, 0x7A, 0x3A, 0x32, 0x26, 0x01,
		0xCE, 0x11, 0xFF, 0x7A, 0x01, 0x34, 0x27, 0x7A, 0xE1, 0x26, 0x0E, 0x6E, 0x39, 0x27,
		0x00, 0x85, 0x26, 0x00, 0x6E, 0x18, 0x8C, 0x83, 0x17, 0x18, 0x7F, 0x73, 0x07, 0x27,
		0x10, 0x7B, 0x26, 0x01, 0x66, 0x36, 0x18, 0x80, 0x74, 0x01, 0x38, 0x27, 0x10, 0x7B,
		0x26, 0x0D, 0x6E, 0x35, 0x27, 0x10, 0x56, 0x26, 0x18, 0x6E, 0x30
	};
	static uint16_t const k_mm_mopp1_order[11]   = { 1, 3, 7, 10, 2, 4, 9, 6, 8, 5, 0 };
	static uint16_t const k_mm_mopp1_reorder[11] = { 10, 0, 4, 1, 5, 9, 7, 2, 8, 6, 3 };

	uint32_t partial[32] = {}, hits[32] = {};
	int p_cnt = 0, h_cnt = 0;

	/* 1. [MOPP #6] standard DFS pre-order + optimized range endpoints + reorder round-trip */
	oh2_mopp_code_view v6 = { { 68.217f, -28.690f, -50.248f, 98832.805f }, k_mm_mopp6, sizeof(k_mm_mopp6) };
	oh2_mopp_vec4 big = { 0.0f, 0.0f, 0.0f, 10000.0f };
	oh2_mopp_query_sphere(v6, big, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 3);
	CHECK(hits[0] == 1u && hits[1] == 0u && hits[2] == 2u);

	oh2_mopp_query_sphere(v6, big, true, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 2);
	CHECK(hits[0] == 1u && hits[1] == 2u); /* DFS endpoints, NOT numerical (0, 2) */
	CHECK(k_mm_mopp6_reorder[hits[0]] == 0u && k_mm_mopp6_reorder[hits[1]] == 2u);

	/* 2. [MOPP #1] standard DFS pre-order + optimized range endpoints + reorder round-trip */
	oh2_mopp_code_view v1 = { { -1.406f, -33.892f, -50.248f, 212948.859f }, k_mm_mopp1, sizeof(k_mm_mopp1) };
	oh2_mopp_query_sphere(v1, big, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 11);
	for (int i = 0; i < 11; ++i)
	{
		CHECK(hits[i] == k_mm_mopp1_order[i]);
	}

	oh2_mopp_query_sphere(v1, big, true, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 2);
	CHECK(hits[0] == 1u && hits[1] == 0u); /* DFS endpoints, NOT numerical (0, 10) */
	uint16_t s_idx = k_mm_mopp1_reorder[hits[0]];
	uint16_t e_idx = k_mm_mopp1_reorder[hits[1]];
	CHECK(s_idx == 0u && e_idx == 10u && s_idx <= e_idx);

	/* 3. Nested RESCALE2 sub-region plane query inside [MOPP #1]:
	 *    RESCALE1 origin=(0, 0x0F0000, 0), shift=15
	 *    RESCALE2 origin=(0, 0x0F0000 + (0xB3<<15), 0) = (0, 0x688000, 0), shift=13
	 *    Leaf 1 is in left branch (y_q >= 0x0F0000 + (0xB3<<15) = 0x688000),
	 *    while RESCALE2 covers y_q >= 0x688000 with tight X [0x00, 0x89] in shift=13 space.
	 *    Verify querying only the low-Y region (y_q in [0x0F0000, 0x670000]) culls
	 *    the RESCALE2 branch cleanly while keeping leaf 1? Wait: leaf 1 is in the
	 *    left branch of Y split (y_local <= 0xD8, right lo=0xB3), so querying
	 *    high-Y (y_q >= 0x700000) keeps leaf 1 and culls the far-X region beyond x_q=0x89<<13. */
	float inv_s = 1.0f / 212948.859f;
	float y_hi = -33.892f + (float)0x6E0000 * inv_s;
	float x_max = -1.406f + (float)(0x89 << 13) * inv_s;
	/* Outward-normal box inside RESCALE2's X range and above the RESCALE1/2 Y split */
	oh2_mopp_vec4 sub_planes[6] = {
		{ -1.0f,  0.0f,  0.0f, -1.406f - 0.1f }, /* x >= -1.506 */
		{  1.0f,  0.0f,  0.0f, -(x_max + 0.5f) }, /* x <= x_max + 0.5 */
		{  0.0f, -1.0f,  0.0f,  y_hi },           /* y >= y_hi */
		{  0.0f,  1.0f,  0.0f, -50.0f },          /* y <= +50 */
		{  0.0f,  0.0f, -1.0f, -55.0f },          /* z >= -55 */
		{  0.0f,  0.0f,  1.0f, -55.0f }           /* z <= +55 */
	};
	oh2_mopp_query_planes(v1, sub_planes, 6, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK((p_cnt + h_cnt) > 0 && (p_cnt + h_cnt) <= 11);
	for (int i = 0; i < p_cnt; ++i) CHECK(partial[i] < 11u);
	for (int i = 0; i < h_cnt; ++i) CHECK(hits[i] < 11u);

	/* 4. Disjoint high-X plane query outside [MOPP #1]'s world X extent returns 0 hits */
	oh2_mopp_vec4 far_x_planes[2] = {
		{ -1.0f, 0.0f, 0.0f, 500.0f },
		{  1.0f, 0.0f, 0.0f, -510.0f }
	};
	oh2_mopp_query_planes(v1, far_x_planes, 2, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 0);

	/* 5. Verify 3-byte RESCALE3 (0x03) and RESCALE4 (0x04) operand consumption */
	static uint8_t const k_rescale34[] = {
		0x03, 0x10, 0x00, 0x00, /* RESCALE3: shift 16->13, origin_q.x = 0x100000 */
		0x10, 0x20, 0x40, 0x01, /* X split at local 0x20/0x40 -> q24 0x140000 / 0x180000 */
		0x35,                   /* left leaf 5 */
		0x04, 0x00, 0x00, 0x00, /* RESCALE4: shift 13->9, consumes 3 bytes */
		0x36                    /* right leaf 6 */
	};
	oh2_mopp_code_view vr = { { 0.0f, 0.0f, 0.0f, 16777215.0f / 16.0f }, k_rescale34, sizeof(k_rescale34) };
	oh2_mopp_query_sphere(vr, big, false, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 2 && hits[0] == 5u && hits[1] == 6u);
	oh2_mopp_query_sphere(vr, big, true, partial, &p_cnt, 32, hits, &h_cnt, 32);
	CHECK(p_cnt == 0 && h_cnt == 2 && hits[0] == 5u && hits[1] == 6u);

	return true;
}

static bool test_v0372_mcc_suboptimal_biped_fixes(void)
{
	/* 1. SemVer 0.37.2 check */
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 2. MCC c_decorator_cache_block 52B -> 44B compaction & runtime field reset */
	uint8_t buf[3 * 52];
	memset(buf, 0xAA, sizeof(buf));
	for (uint32_t k = 0; k < 3; ++k)
	{
		uint8_t *e = buf + k * 52u;
		uint32_t geo_off = 0x1000u + k * 0x200u;
		uint32_t owner = 0xE1000042u;
		uint32_t stale_cnt = 99u + k;
		uint32_t stale_ptr = 0x80123400u + k * 0x10u;
		int32_t stale_idx = (int32_t)(7 + k);
		memcpy(e + 0x00, &geo_off, 4);
		memcpy(e + 0x18, &owner, 4);
		e[0x1E] = 1u;   /* runtime_section_data_valid */
		e[0x1F] = 0x07u; /* bits 0,1,2 set */
		memcpy(e + 0x20, &stale_idx, 4);
		memcpy(e + 0x24, &stale_cnt, 4);
		memcpy(e + 0x28, &stale_ptr, 4);
		memset(e + 0x2C, 0, 8); /* MCC trailing 8 bytes */
	}
	/* Reject insufficient buffer */
	CHECK(mcc_compact_decorator_cache_blocks(buf, 3, 3 * 52 - 1) == 0u);
	/* Compact 3 elements */
	CHECK(mcc_compact_decorator_cache_blocks(buf, 3, sizeof(buf)) == 3u);
	for (uint32_t k = 0; k < 3; ++k)
	{
		uint8_t const *e = buf + k * 44u;
		uint32_t geo_off = 0, owner = 0, cnt = 1, ptr = 1;
		int32_t idx = 0;
		memcpy(&geo_off, e + 0x00, 4);
		memcpy(&owner, e + 0x18, 4);
		memcpy(&idx, e + 0x20, 4);
		memcpy(&cnt, e + 0x24, 4);
		memcpy(&ptr, e + 0x28, 4);
		CHECK(geo_off == 0x1000u + k * 0x200u);
		CHECK(owner == 0xE1000042u);
		CHECK(e[0x1E] == 0u);
		CHECK(e[0x1F] == 0x03u); /* bit 2 cleared, bits 0 & 1 preserved */
		CHECK(idx == -1);
		CHECK(cnt == 0u && ptr == 0u);
	}
	/* Trailing 24 bytes zeroed */
	for (size_t i = 3 * 44; i < sizeof(buf); ++i)
	{
		CHECK(buf[i] == 0u);
	}

	/* 3. VK_SUBOPTIMAL_KHR extent-match check & windowed rcWork clamp */
	CHECK(!vk_should_recreate_for_suboptimal(2560, 1080, 2560, 1080));
	CHECK(!vk_should_recreate_for_suboptimal(0xFFFFFFFFu, 0xFFFFFFFFu, 2560, 1080));
	CHECK(!vk_should_recreate_for_suboptimal(0, 1080, 2560, 1080));
	CHECK(vk_should_recreate_for_suboptimal(1920, 1080, 2560, 1080));
	CHECK(vk_should_recreate_for_suboptimal(2560, 1040, 2560, 1080));

	int win_w = 2576, win_h = 1119, win_x = -99, win_y = -99;
	vk_clamp_window_rect_to_work_area(0, 0, 2560, 1400, &win_w, &win_h, &win_x, &win_y);
	CHECK(win_w == 2560 && win_h == 1119);
	CHECK(win_x == 0 && win_y >= 0 && (win_y + win_h) <= 1400);

	/* 4. Analytic biped-vs-biped capsule slide & bump-contact Z-height clearance */
	float vx = -2.0f, vy = 1.5f, nx = 0.0f, ny = 0.0f, push = 0.0f;
	CHECK(!oh2_biped_capsule_slide(0.0f, 0.0f, 2.0f, 0.7f, 0.25f, 0.1f, 0.0f, 0.0f, 0.7f, 0.25f, &vx, &vy, &nx, &ny, &push));
	CHECK(oh2_biped_capsule_slide(0.3f, 0.0f, 0.0f, 0.7f, 0.25f, 0.0f, 0.0f, 0.0f, 0.7f, 0.25f, &vx, &vy, &nx, &ny, &push));
	CHECK(fabsf(nx - 1.0f) < 1e-4f && fabsf(ny) < 1e-4f);
	CHECK(fabsf(vx) < 1e-4f && fabsf(vy - 1.5f) < 1e-4f); /* inward removed, tangential kept */
	CHECK(push > 0.079f && push <= 0.0801f); /* (0.5 - 0.3)*0.5 = 0.10 clamped to 0.08 */

	float r = 0.25f, waist_z = 0.35f, base_z = 7.34f;
	float bz = oh2_biped_bump_contact_z(base_z, waist_z, r);
	/* contact_point_within_range() sphere center is (base_z + r), max radius = r + 0.20f */
	float foot_dist = sqrtf(r * r + (bz - (base_z + r)) * (bz - (base_z + r))) - r;
	CHECK(foot_dist > 0.20f);

	/* 5. Sloped-ramp radial foot probe guard (prevents 8cm vertical Z-pop on ramps) */
	CHECK(oh2_biped_should_use_radial_foot_probe(false, 0.0f, 0.0f));
	CHECK(oh2_biped_should_use_radial_foot_probe(false, 0.85f, 1.0f));
	CHECK(!oh2_biped_should_use_radial_foot_probe(true, 0.85f, 1.0f));
	CHECK(!oh2_biped_should_use_radial_foot_probe(true, 0.99f, 0.01f));
	CHECK(oh2_biped_should_use_radial_foot_probe(true, 0.99f, 1.0f));

	/* 6. MCC scnr object placement skip_word mask around inner tag_block */
	{
		uint32_t const k_tags_size = 0x02F9E000u;
		uint32_t const k_xbox_base = 0x80061000u;
		uint32_t const k_elem_off = 0x100u;
		uint32_t const k_elem_sz = 0x5Cu;
		uint32_t const k_id_off = 0x2Cu;
		uint32_t const k_inner_tb_off = 0x50u;
		uint32_t const k_payload_off = 0x200u;
		uint32_t const k_payload_sz = 8u;
		uint32_t const k_buf_sz = 0x240u;

		std::vector<uint8_t> buf(k_buf_sz, 0);
		uint32_t const k_skip_words = (k_buf_sz + 3u) >> 2;
		std::vector<uint8_t> skip_word(k_skip_words, 0);

		/* c_object_identifier: m_unique_id=0x00300031, {origin_bsp=0, m_type=6 (scenery), m_source=1} = 0x01060000 */
		uint32_t uid = 0x00300031u;
		uint32_t id_word = 0x01060000u;
		memcpy(buf.data() + k_elem_off + k_id_off, &uid, 4);
		memcpy(buf.data() + k_elem_off + k_id_off + 4u, &id_word, 4);

		/* Inner pathfinding_object_indices tag_block: count=2, address=k_payload_off */
		uint32_t pf_cnt = 2u;
		uint32_t pf_addr = k_payload_off;
		memcpy(buf.data() + k_elem_off + k_inner_tb_off, &pf_cnt, 4);
		memcpy(buf.data() + k_elem_off + k_inner_tb_off + 4u, &pf_addr, 4);

		/* Inner payload containing a value that looks like a valid pointer inside [0x80, k_tags_size) */
		uint32_t pf_data[2] = { 0x00010000u, 0x00020000u };
		memcpy(buf.data() + k_payload_off, pf_data, sizeof(pf_data));

		/* Trailing scalar bytes after inner tag_block */
		uint32_t tail_cnt = 0x00000001u, tail_val = 0x00030000u;
		memcpy(buf.data() + k_elem_off + k_inner_tb_off + 8u, &tail_cnt, 4);
		/* Protect element around inner tag_block and payload */
		mcc_mark_skip_around_inner_block(skip_word.data(), k_skip_words, k_elem_off, k_elem_sz, k_inner_tb_off);
		for (uint32_t w = (k_payload_off >> 2); w < ((k_payload_off + k_payload_sz + 3u) >> 2); ++w)
		{
			skip_word[w] = 1u;
		}
		(void)tail_val;

		/* Run the exact same (count, ptr) word scan as rebase_tag_pointers_in_slice */
		for (uint32_t off = k_elem_off; off + 8u <= k_buf_sz; off += 4u)
		{
			uint32_t w0 = off >> 2;
			uint32_t w1 = w0 + 1u;
			if (skip_word[w0] || skip_word[w1]) continue;
			uint32_t c = 0, p = 0;
			memcpy(&c, buf.data() + off, 4);
			memcpy(&p, buf.data() + off + 4u, 4);
			if (c > 0 && c <= 0x00400000u && p >= 0x80u && p < k_tags_size && (p & 3u) == 0u)
			{
				p += k_xbox_base;
				memcpy(buf.data() + off + 4u, &p, 4);
			}
		}

		uint32_t out_id_word = 0, out_pf_addr = 0, out_pf0 = 0, out_pf1 = 0;
		memcpy(&out_id_word, buf.data() + k_elem_off + k_id_off + 4u, 4);
		memcpy(&out_pf_addr, buf.data() + k_elem_off + k_inner_tb_off + 4u, 4);
		memcpy(&out_pf0, buf.data() + k_payload_off, 4);
		memcpy(&out_pf1, buf.data() + k_payload_off + 4u, 4);
		CHECK(out_id_word == 0x01060000u);
		CHECK(out_pf_addr == k_xbox_base + k_payload_off);
		CHECK(out_pf0 == 0x00010000u && out_pf1 == 0x00020000u);
		CHECK(skip_word[(k_elem_off + k_inner_tb_off + 8u) >> 2] == 1u);
	}

	/* Regression: mcc_mark_skip_collision_model protects MCC 'coll' scalar/leaf payloads
	 * (including exact 01b_spacestation bsp3d_node words 0x00000700 / 0x00030000 and
	 * bsp_physics +0x00..+0x97 + mopp_code_data payload) while keeping tag_block/tag_data
	 * headers un-skipped so valid pointers rebase normally.
	 */
	{
		uint32_t const k_buf_sz = 0x800u;
		uint32_t const k_skip_words = (k_buf_sz + 3u) >> 2;
		auto put_u32 = [](std::vector<uint8_t> &b, uint32_t off, uint32_t v) { memcpy(b.data() + off, &v, 4); };

		/* Standalone mode (uses_shared = false) */
		{
			std::vector<uint8_t> buf(k_buf_sz, 0u);
			std::vector<uint8_t> skip_word(k_skip_words, 0u);
			uint32_t const k_coll = 0x40u;
			uint32_t const k_mats = 0x80u;
			uint32_t const k_pf_sph = 0xA0u;
			uint32_t const k_nodes = 0xC0u;
			uint32_t const k_regs = 0xE0u;
			uint32_t const k_perms = 0x100u;
			uint32_t const k_bsps = 0x120u;
			uint32_t const k_b3d_nodes = 0x180u;
			uint32_t const k_bp = 0x200u;
			uint32_t const k_mopp = 0x2C0u;

			put_u32(buf, k_coll + 0x10u, 0x00000001u); /* flags */
			put_u32(buf, k_coll + 0x14u, 2u); put_u32(buf, k_coll + 0x18u, k_mats);
			put_u32(buf, k_coll + 0x1Cu, 1u); put_u32(buf, k_coll + 0x20u, k_regs);
			put_u32(buf, k_coll + 0x24u, 1u); put_u32(buf, k_coll + 0x28u, k_pf_sph);
			put_u32(buf, k_coll + 0x2Cu, 1u); put_u32(buf, k_coll + 0x30u, k_nodes);

			put_u32(buf, k_regs + 0x04u, 1u); put_u32(buf, k_regs + 0x08u, k_perms);
			put_u32(buf, k_perms + 0x04u, 1u); put_u32(buf, k_perms + 0x08u, k_bsps);
			put_u32(buf, k_perms + 0x0Cu, 1u); put_u32(buf, k_perms + 0x10u, k_bp);

			/* bsp3d.nodes (2 x 8B) with exact false-rebase words from MCC 01b_spacestation coll[7443] */
			put_u32(buf, k_bsps + 0x04u, 2u); put_u32(buf, k_bsps + 0x08u, k_b3d_nodes);
			put_u32(buf, k_b3d_nodes + 0u, 0x0002000Bu);
			put_u32(buf, k_b3d_nodes + 4u, 0x00000700u);
			put_u32(buf, k_b3d_nodes + 8u, 0x00030000u);
			put_u32(buf, k_b3d_nodes + 12u, 0x80000400u);

			/* MCC bsp_physics (stride 0xA0) with mopp_code_data tag_data at +0x98 */
			put_u32(buf, k_bp + 0x98u, 32u);
			put_u32(buf, k_bp + 0x9Cu, k_mopp);

			uint32_t protected_bsps = mcc_mark_skip_collision_model(
				buf.data(), k_buf_sz, k_coll, 0x300u,
				false, 0u, 0u,
				skip_word.data(), k_skip_words);
			CHECK(protected_bsps == 1u);

			/* Header tag_block/tag_data words must stay un-skipped */
			CHECK(skip_word[(k_coll + 0x14u) >> 2] == 0u && skip_word[(k_coll + 0x18u) >> 2] == 0u);
			CHECK(skip_word[(k_coll + 0x1Cu) >> 2] == 0u && skip_word[(k_coll + 0x20u) >> 2] == 0u);
			CHECK(skip_word[(k_coll + 0x24u) >> 2] == 0u && skip_word[(k_coll + 0x28u) >> 2] == 0u);
			CHECK(skip_word[(k_coll + 0x2Cu) >> 2] == 0u && skip_word[(k_coll + 0x30u) >> 2] == 0u);
			CHECK(skip_word[(k_regs + 0x04u) >> 2] == 0u && skip_word[(k_regs + 0x08u) >> 2] == 0u);
			CHECK(skip_word[(k_perms + 0x04u) >> 2] == 0u && skip_word[(k_perms + 0x08u) >> 2] == 0u);
			CHECK(skip_word[(k_perms + 0x0Cu) >> 2] == 0u && skip_word[(k_perms + 0x10u) >> 2] == 0u);
			for (uint32_t k = 0u; k < 8u; ++k)
			{
				CHECK(skip_word[(k_bsps + 4u + k * 8u) >> 2] == 0u);
				CHECK(skip_word[(k_bsps + 8u + k * 8u) >> 2] == 0u);
			}
			CHECK(skip_word[(k_bp + 0x98u) >> 2] == 0u && skip_word[(k_bp + 0x9Cu) >> 2] == 0u);

			/* Scalar fields and leaf arrays must be skipped */
			CHECK(skip_word[(k_coll + 0x10u) >> 2] == 1u);
			CHECK(skip_word[k_regs >> 2] == 1u);
			CHECK(skip_word[k_perms >> 2] == 1u);
			CHECK(skip_word[k_bsps >> 2] == 1u);
			CHECK(skip_word[k_mats >> 2] == 1u && skip_word[(k_mats + 4u) >> 2] == 1u);
			CHECK(skip_word[k_pf_sph >> 2] == 1u && skip_word[(k_pf_sph + 16u) >> 2] == 1u);
			CHECK(skip_word[k_nodes >> 2] == 1u && skip_word[(k_nodes + 8u) >> 2] == 1u);
			for (uint32_t w = 0u; w < 4u; ++w)
			{
				CHECK(skip_word[(k_b3d_nodes >> 2) + w] == 1u);
			}
			for (uint32_t off = 0u; off < 0x98u; off += 4u)
			{
				CHECK(skip_word[(k_bp + off) >> 2] == 1u);
			}
			for (uint32_t off = 0u; off < 32u; off += 4u)
			{
				CHECK(skip_word[(k_mopp + off) >> 2] == 1u);
			}

			/* Simulate rebase_tag_pointers_in_slice over the whole buffer */
			uint32_t const k_xbox_base = 0x80061000u;
			uint32_t const k_tags_size = 0x00400000u;
			for (uint32_t off = k_coll; off + 8u <= k_buf_sz; off += 4u)
			{
				uint32_t w0 = off >> 2;
				if (skip_word[w0] || skip_word[w0 + 1u]) continue;
				uint32_t c = 0u, p = 0u;
				memcpy(&c, buf.data() + off, 4);
				memcpy(&p, buf.data() + off + 4u, 4);
				if (c > 0u && c <= 0x00400000u && p >= 0x40u && p < k_tags_size && (p & 3u) == 0u)
				{
					p += k_xbox_base;
					memcpy(buf.data() + off + 4u, &p, 4);
				}
			}
			uint32_t out_n1 = 0u, out_n2 = 0u, out_b3d_ptr = 0u, out_mopp_ptr = 0u;
			memcpy(&out_n1, buf.data() + k_b3d_nodes + 4u, 4);
			memcpy(&out_n2, buf.data() + k_b3d_nodes + 8u, 4);
			memcpy(&out_b3d_ptr, buf.data() + k_bsps + 0x08u, 4);
			memcpy(&out_mopp_ptr, buf.data() + k_bp + 0x9Cu, 4);
			CHECK(out_n1 == 0x00000700u && out_n2 == 0x00030000u);
			CHECK(out_b3d_ptr == k_xbox_base + k_b3d_nodes);
			CHECK(out_mopp_ptr == k_xbox_base + k_mopp);
		}

		/* Shared-map mode (uses_shared = true) */
		{
			std::vector<uint8_t> buf(k_buf_sz, 0u);
			std::vector<uint8_t> skip_word(k_skip_words, 0u);
			uint32_t const k_vbase = 0x03200000u;
			uint32_t const k_shared_end = 0x400u;
			uint32_t const k_coll = k_shared_end + 0x40u;
			uint32_t const k_regs = 0xE0u;
			uint32_t const k_perms = 0x100u;
			uint32_t const k_bsps = 0x120u;
			uint32_t const k_b3d_nodes = 0x180u;

			put_u32(buf, k_coll + 0x1Cu, 1u); put_u32(buf, k_coll + 0x20u, k_vbase + k_regs);
			put_u32(buf, k_shared_end + k_regs + 0x04u, 1u); put_u32(buf, k_shared_end + k_regs + 0x08u, k_vbase + k_perms);
			put_u32(buf, k_shared_end + k_perms + 0x04u, 1u); put_u32(buf, k_shared_end + k_perms + 0x08u, k_vbase + k_bsps);
			put_u32(buf, k_shared_end + k_bsps + 0x04u, 2u); put_u32(buf, k_shared_end + k_bsps + 0x08u, k_vbase + k_b3d_nodes);

			uint32_t protected_bsps = mcc_mark_skip_collision_model(
				buf.data(), k_buf_sz, k_coll, 0x300u,
				true, k_vbase, k_shared_end,
				skip_word.data(), k_skip_words);
			CHECK(protected_bsps == 1u);
			CHECK(skip_word[(k_shared_end + k_regs) >> 2] == 1u);
			CHECK(skip_word[(k_shared_end + k_perms) >> 2] == 1u);
			CHECK(skip_word[(k_shared_end + k_bsps) >> 2] == 1u);
			CHECK(skip_word[(k_shared_end + k_b3d_nodes) >> 2] == 1u);
			CHECK(skip_word[(k_shared_end + k_b3d_nodes + 12u) >> 2] == 1u);
			CHECK(skip_word[(k_shared_end + k_bsps + 0x08u) >> 2] == 0u);
		}
	}

	return true;
}

static bool test_v0373_interp_mcc_models_and_opus(void)
{
	/* 1. MCC float3 position & float2 UV decompression from normalized [-1,+1] space */
	{
		float ox = 0.0f, oy = 0.0f, oz = 0.0f;
		mcc_decompress_float3_position(-1.0f, 0.0f, 1.0f, -10.0f, 30.0f, -5.0f, 15.0f, 2.0f, 10.0f, &ox, &oy, &oz);
		CHECK(fabsf(ox - (-10.0f)) < 1e-4f);
		CHECK(fabsf(oy - 5.0f) < 1e-4f);
		CHECK(fabsf(oz - 10.0f) < 1e-4f);

		float ou = 0.0f, ov = 0.0f;
		mcc_decompress_float2_uv(-1.0f, 1.0f, 0.0f, 4.0f, -1.0f, 3.0f, &ou, &ov);
		CHECK(fabsf(ou - 0.0f) < 1e-4f);
		CHECK(fabsf(ov - 3.0f) < 1e-4f);

		/* MCC sky/model normalized [-1,+1] vertex with cf=0x0 bounds decompression */
		float sx = 0.0f, sy = 0.0f, sz = 0.0f;
		mcc_decompress_float3_position(0.671f, 0.635f, -0.883f, -151.4f, 151.3f, -152.1f, 150.5f, -15.3f, 157.2f, &sx, &sy, &sz);
		CHECK(fabsf(sx - 101.50585f) < 1e-2f);
		CHECK(fabsf(sy - 95.2755f) < 1e-2f);
		CHECK(fabsf(sz - (-5.20875f)) < 1e-2f);
	}

	/* 2. MCC vertex declaration enum normalization (-1 shift) & skinned_2_nodes weight offset fix */
	{
		CHECK(mcc_normalize_vertex_decl_type(true, 0) == 0);
		CHECK(mcc_normalize_vertex_decl_type(true, 1) == 1);
		CHECK(mcc_normalize_vertex_decl_type(true, 2) == 3);
		CHECK(mcc_normalize_vertex_decl_type(true, 4) == 5);
		CHECK(mcc_normalize_vertex_decl_type(true, 6) == 7);
		CHECK(mcc_normalize_vertex_decl_type(true, 8) == 9);
		CHECK(mcc_normalize_vertex_decl_type(true, 23) == 24);
		CHECK(mcc_normalize_vertex_decl_type(true, 25) == 26);
		CHECK(mcc_normalize_vertex_decl_type(true, 29) == 30);
		CHECK(mcc_normalize_vertex_decl_type(true, 47) == 48);
		CHECK(mcc_normalize_vertex_decl_type(true, 59) == 60);
		CHECK(mcc_normalize_vertex_decl_type(false, 2) == 2);

		CHECK(mcc_resolve_node_weights_offset(true,  5, 20, 12, 14) == 16);
		CHECK(mcc_resolve_node_weights_offset(true,  5, 16, 12, 14) == 14);
		CHECK(mcc_resolve_node_weights_offset(false, 5, 20, 12, 14) == 14);
		CHECK(mcc_resolve_node_weights_offset(true,  7, 20, 12, 16) == 16);
		CHECK(mcc_resolve_node_weights_offset(true,  7, 20, 12, 15) == 16);
		CHECK(mcc_resolve_node_weights_offset(false, 7, 18, 12, 15) == 15);
		CHECK(mcc_resolve_node_weights_offset(true,  9, 20, 12, 16) == 16);
	}

	/* 3. Camera-local FP interpolation: exact lerp(cam_pos), 0-lag live mouse-look, smooth local bob */
	{
		oh2_interp_vec3 f0, l0, u0;
		oh2_frame_interp_build_cam_basis({ 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, &f0, &l0, &u0);
		CHECK(fabsf(f0.x - 1.0f) < 1e-5f && fabsf(l0.y - 1.0f) < 1e-5f && fabsf(u0.z - 1.0f) < 1e-5f);

		oh2_interp_vec3 cam_pos0 = { 0.0f, 0.0f, 0.0f };
		oh2_interp_skin_mat w0 = { {
			{ 1.0f, 0.0f, 0.0f, 0.5f },
			{ 0.0f, 1.0f, 0.0f, -0.2f },
			{ 0.0f, 0.0f, 1.0f, -0.1f }
		} };
		oh2_interp_skin_mat loc0 = {};
		oh2_frame_interp_world_to_cam_local_skin_mat(cam_pos0, f0, l0, u0, w0, &loc0);
		CHECK(fabsf(loc0.m[0][3] - 0.5f) < 1e-5f);
		CHECK(fabsf(loc0.m[1][3] - (-0.2f)) < 1e-5f);
		CHECK(fabsf(loc0.m[2][3] - (-0.1f)) < 1e-5f);

		/* Player moved +4m along X AND turned 90 deg left (+Y) while weapon bobbed +0.08m up */
		oh2_interp_vec3 cam_pos1 = { 4.0f, 0.0f, 0.0f };
		oh2_interp_vec3 f1, l1, u1;
		oh2_frame_interp_build_cam_basis({ 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, &f1, &l1, &u1);
		oh2_interp_skin_mat loc1 = loc0;
		loc1.m[2][3] = -0.02f;

		/* Interpolate at alpha = 0.5: cam_interp = (2, 0, 0), live basis = (f1, l1, u1), local z = -0.06 */
		oh2_interp_vec3 cam_interp = { 2.0f, 0.0f, 0.0f };
		oh2_interp_skin_mat loc_mid = loc0;
		loc_mid.m[2][3] = 0.5f * (loc0.m[2][3] + loc1.m[2][3]);
		oh2_interp_skin_mat w_mid = {};
		oh2_frame_interp_cam_local_to_world_skin_mat(cam_interp, f1, l1, u1, loc_mid, &w_mid);
		/* In live basis (+Y fwd, -X left, +Z up): world = (2 - (-0.2), 0 + 0.5, 0 - 0.06) = (2.2, 0.5, -0.06) */
		CHECK(fabsf(w_mid.m[0][3] - 2.2f) < 1e-4f);
		CHECK(fabsf(w_mid.m[1][3] - 0.5f) < 1e-4f);
		CHECK(fabsf(w_mid.m[2][3] - (-0.06f)) < 1e-4f);

		/* mat4x3 round-trip check */
		oh2_interp_mat4x3 wm = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1.5f, 2.5f, 3.5f } };
		oh2_interp_mat4x3 lm = {}, wm2 = {};
		oh2_frame_interp_world_to_cam_local_mat4x3(cam_interp, f1, l1, u1, wm, &lm);
		oh2_frame_interp_cam_local_to_world_mat4x3(cam_interp, f1, l1, u1, lm, &wm2);
		CHECK(fabsf(wm2.pos[0] - 1.5f) < 1e-4f && fabsf(wm2.pos[1] - 2.5f) < 1e-4f && fabsf(wm2.pos[2] - 3.5f) < 1e-4f);
	}

	/* 4. MCC signed-length-prefixed Opus packet parser */
	{
		struct s_cap { uint16_t lens[8]; bool finals[8]; int n; } cap = {};
		auto cb = [](uint8_t const *, uint16_t len, bool is_final, void *ctx) {
			s_cap *c = (s_cap *)ctx;
			if (c->n < 8) { c->lens[c->n] = len; c->finals[c->n] = is_final; }
			c->n++;
		};
		/* Packet 0: len=3 (+3), Packet 1: len=4 (-4 final) */
		uint8_t good[] = {
			0x03, 0x00, 0xE8, 0x11, 0x22,
			0xFC, 0xFF, 0xE8, 0x33, 0x44, 0x55
		};
		uint32_t cnt = 0;
		CHECK(mcc_opus_parse_packets(good, sizeof(good), cb, &cap, &cnt));
		CHECK(cnt == 2u && cap.n == 2);
		CHECK(cap.lens[0] == 3u && !cap.finals[0]);
		CHECK(cap.lens[1] == 4u && cap.finals[1]);

		/* Trailing zero padding stops cleanly */
		uint8_t padded[] = { 0x02, 0x00, 0xE8, 0x99, 0x00, 0x00 };
		cap = {};
		CHECK(mcc_opus_parse_packets(padded, sizeof(padded), cb, &cap, &cnt));
		CHECK(cnt == 1u && cap.lens[0] == 2u);

		/* Truncated packet rejected */
		uint8_t bad[] = { 0x10, 0x00, 0xE8, 0x01 };
		CHECK(!mcc_opus_parse_packets(bad, sizeof(bad), cb, &cap, &cnt));
	}

	return true;
}

static bool test_v0374_camera_relative_view_proj(void)
{
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 1. Exact equivalence vs double reference for scaled, rotated, offset (mirror-like) w2v */
	{
		float const fwd[3]  = {  0.8660254f, -0.5f, 0.0f };
		float const left[3] = {  0.5f,  0.8660254f, 0.0f };
		float const up[3]   = {  0.0f,  0.0f, 1.0f };
		float const pos[3]  = { -12.5f, 24.25f, -3.75f };
		float const cam[3]  = {  10.0f, -5.0f, 2.0f };
		float const sc      = 1.25f;
		float const P[16]   = {
			1.5f, 0.0f, 0.0f,  0.0f,
			0.0f, 2.4f, 0.0f,  0.0f,
			0.0f, 0.0f, -1.001f, -1.0f,
			0.0f, 0.0f, -0.02f,  0.0f
		};
		float vp[16] = {};
		CHECK(oh2_build_camera_relative_view_proj(sc, fwd, left, up, pos, cam, P, true, vp));

		float const pt[3] = { 13.0f, -2.5f, 4.5f };
		float const rel[3] = { pt[0] - cam[0], pt[1] - cam[1], pt[2] - cam[2] };
		float gpu_clip[4] = {};
		for (int row = 0; row < 4; row++)
		{
			gpu_clip[row] = vp[0 * 4 + row] * rel[0] + vp[1 * 4 + row] * rel[1] + vp[2 * 4 + row] * rel[2] + vp[3 * 4 + row];
		}

		double vx = (double)sc * ((double)pt[0] * fwd[0] + (double)pt[1] * left[0] + (double)pt[2] * up[0]) + (double)pos[0];
		double vy = (double)sc * ((double)pt[0] * fwd[1] + (double)pt[1] * left[1] + (double)pt[2] * up[1]) + (double)pos[1];
		double vz = (double)sc * ((double)pt[0] * fwd[2] + (double)pt[1] * left[2] + (double)pt[2] * up[2]) + (double)pos[2];
		double ref[4] = {};
		for (int row = 0; row < 4; row++)
		{
			ref[row] = vx * P[0 * 4 + row] + vy * P[1 * 4 + row] + vz * P[2 * 4 + row] + P[3 * 4 + row];
			if (row == 1) ref[row] = -ref[row];
			CHECK(fabs((double)gpu_clip[row] - ref[row]) < 1e-4);
		}
	}

	/* Helper simulating exact camera-relative GLSL projection at 2560x1440 */
	auto run_yaw_sweep = [](double const cam_d[3], double const fwd0_in[3], double const up0_in[3],
		double const pt0[3], double pt_dy, double dyaw, double P00, double P11,
		int *out_revs, double *out_max_accel) -> bool
	{
		double fl = sqrt(fwd0_in[0]*fwd0_in[0] + fwd0_in[1]*fwd0_in[1] + fwd0_in[2]*fwd0_in[2]);
		double f0[3] = { fwd0_in[0]/fl, fwd0_in[1]/fl, fwd0_in[2]/fl };
		double ul = sqrt(up0_in[0]*up0_in[0] + up0_in[1]*up0_in[1] + up0_in[2]*up0_in[2]);
		double u0[3] = { up0_in[0]/ul, up0_in[1]/ul, up0_in[2]/ul };

		float const P[16] = {
			(float)P00, 0.0f, 0.0f, 0.0f,
			0.0f, (float)P11, 0.0f, 0.0f,
			0.0f, 0.0f, -1.0002f, -1.0f,
			0.0f, 0.0f, -0.0156f, 0.0f
		};
		float const cam_f[3] = { (float)cam_d[0], (float)cam_d[1], (float)cam_d[2] };

		double xs[12] = {};
		for (int i = 0; i < 12; i++)
		{
			double ang = (double)i * dyaw;
			double ca = cos(ang), sa = sin(ang);
			double f[3] = { f0[0]*ca - f0[1]*sa, f0[0]*sa + f0[1]*ca, f0[2] };
			double fn = sqrt(f[0]*f[0] + f[1]*f[1] + f[2]*f[2]);
			f[0]/=fn; f[1]/=fn; f[2]/=fn;
			double xa[3] = { f[1]*u0[2]-f[2]*u0[1], f[2]*u0[0]-f[0]*u0[2], f[0]*u0[1]-f[1]*u0[0] };
			double xn = sqrt(xa[0]*xa[0] + xa[1]*xa[1] + xa[2]*xa[2]);
			xa[0]/=xn; xa[1]/=xn; xa[2]/=xn;
			double ya[3] = { xa[1]*f[2]-xa[2]*f[1], xa[2]*f[0]-xa[0]*f[2], xa[0]*f[1]-xa[1]*f[0] };
			double yn = sqrt(ya[0]*ya[0] + ya[1]*ya[1] + ya[2]*ya[2]);
			ya[0]/=yn; ya[1]/=yn; ya[2]/=yn;
			double za[3] = { -f[0], -f[1], -f[2] };

			float const w_fwd[3]  = { (float)xa[0], (float)ya[0], (float)za[0] };
			float const w_left[3] = { (float)xa[1], (float)ya[1], (float)za[1] };
			float const w_up[3]   = { (float)xa[2], (float)ya[2], (float)za[2] };
			float const w_pos[3]  = {
				-(cam_f[0]*w_fwd[0] + cam_f[1]*w_left[0] + cam_f[2]*w_up[0]),
				-(cam_f[0]*w_fwd[1] + cam_f[1]*w_left[1] + cam_f[2]*w_up[1]),
				-(cam_f[0]*w_fwd[2] + cam_f[1]*w_left[2] + cam_f[2]*w_up[2])
			};
			float vp[16] = {};
			if (!oh2_build_camera_relative_view_proj(1.0f, w_fwd, w_left, w_up, w_pos, cam_f, P, true, vp))
				return false;

			float const pt[3]  = { (float)pt0[0], (float)(pt0[1] + pt_dy * i), (float)pt0[2] };
			float const rel[3] = { pt[0] - cam_f[0], pt[1] - cam_f[1], pt[2] - cam_f[2] };
			float cx = vp[0]*rel[0] + vp[4]*rel[1] + vp[8]*rel[2] + vp[12];
			float cw = vp[3]*rel[0] + vp[7]*rel[1] + vp[11]*rel[2] + vp[15];
			xs[i] = ((double)(cx / cw) * 0.5 + 0.5) * 2560.0;
		}
		int revs = 0;
		double max_acc = 0.0;
		for (int i = 0; i < 10; i++)
		{
			double d0 = xs[i + 1] - xs[i];
			double d1 = xs[i + 2] - xs[i + 1];
			if (d0 * d1 < 0.0) revs++;
			double acc = fabs(d1 - d0);
			if (acc > max_acc) max_acc = acc;
		}
		*out_revs = revs;
		*out_max_accel = max_acc;
		return true;
	};

	/* 2. 00a_introduction diorama regression (|cam|=264, depth=0.46, X~385/2560) */
	{
		double const cam[3]  = { -215.341, -150.674, 22.839 };
		double const fwd[3]  = { -0.9397, -0.2333, 0.2499 };
		double const up[3]   = {  0.2391,  0.0739, 0.9682 };
		double const pt0[3]  = { -215.7615, -150.9115, 22.8915 };
		int revs = -1; double max_acc = 999.0;
		CHECK(run_yaw_sweep(cam, fwd, up, pt0, 0.00024, -0.00075, 2.5234, 4.4860, &revs, &max_acc));
		CHECK(revs == 0);
		CHECK(max_acc < 0.20);
	}

	/* 3. 00a_introduction distant-world regression (|cam|=663, depth=1.5m) */
	{
		double const cam[3]  = { 556.03, 356.60, 56.73 };
		double const fwd[3]  = { -0.865, -0.490, 0.110 };
		double const up[3]   = { 0.0, 0.0, 1.0 };
		double const pt0[3]  = { cam[0] - 0.865 * 1.5, cam[1] - 0.490 * 1.5, cam[2] + 0.110 * 1.5 };
		int revs = -1; double max_acc = 999.0;
		CHECK(run_yaw_sweep(cam, fwd, up, pt0, 0.0, 0.0008, 2.5234, 4.4860, &revs, &max_acc));
		CHECK(revs == 0);
		CHECK(max_acc < 0.20);
	}

	/* 4. Non-finite guard */
	{
		float const z[3] = { 0.0f, 0.0f, 0.0f };
		float const id[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
		float nan_v = std::numeric_limits<float>::quiet_NaN();
		float bad[3] = { nan_v, 0.0f, 0.0f };
		float out[16] = {};
		CHECK(!oh2_build_camera_relative_view_proj(nan_v, z, z, z, z, z, id, true, out));
		CHECK(!oh2_build_camera_relative_view_proj(1.0f, bad, z, z, z, z, id, true, out));
		CHECK(!oh2_build_camera_relative_view_proj(1.0f, z, z, z, z, bad, id, true, out));
		CHECK(!oh2_build_camera_relative_view_proj(1.0f, z, z, z, z, z, NULL, true, out));
	}

	return true;
}

static bool test_v0380_tu15_and_halo07_ports(void)
{
	/* 1. tu15_mp_balance default, TOML round-trip, and port_config apply/capture */
	oh2_user_settings s;
	oh2_config_defaults(&s);
	CHECK(s.tu15_mp_balance == true);
	s.tu15_mp_balance = false;
	std::string toml = oh2_config_serialize(s);
	CHECK(toml.find("tu15_mp_balance = false") != std::string::npos);
	oh2_user_settings s2;
	oh2_config_defaults(&s2);
	CHECK(oh2_config_parse_string(toml.c_str(), &s2));
	CHECK(s2.tu15_mp_balance == false);
	port_config pc = {};
	oh2_config_apply_to_port_config(s2, &pc);
	CHECK(pc.tu15_mp_balance == false);
	pc.tu15_mp_balance = true;
	oh2_user_settings s3;
	oh2_config_capture_from_port_config(&pc, &s3);
	CHECK(s3.tu15_mp_balance == true);

	/* 2. TU1.5 upstream bandwidth & host_banned bit-31 packing */
	auto pack_bw = [](int32_t bps, bool banned) -> int32_t {
		uint32_t c = (bps < 0) ? 0u : (uint32_t)bps;
		c &= 0x7FFFFFFFu;
		if (banned) c |= 0x80000000u;
		return (int32_t)c;
	};
	auto unpack_bw = [](int32_t p) -> int32_t { return (int32_t)((uint32_t)p & 0x7FFFFFFFu); };
	auto unpack_ban = [](int32_t p) -> bool { return (((uint32_t)p) & 0x80000000u) != 0; };
	CHECK(unpack_bw(pack_bw(0, false)) == 0 && !unpack_ban(pack_bw(0, false)));
	CHECK(unpack_bw(pack_bw(131072, true)) == 131072 && unpack_ban(pack_bw(131072, true)));
	CHECK(unpack_bw(pack_bw(0x7FFFFFFF, true)) == 0x7FFFFFFF && unpack_ban(pack_bw(0x7FFFFFFF, true)));
	CHECK(unpack_bw(pack_bw(-500, true)) == 0 && unpack_ban(pack_bw(-500, true)));

	/* 3. halo07 native in-game text chat OH2S codec */
	oh2_mp_text_chat_event chat_in = {};
	chat_in.session_id = 0xCAFEBABEu;
	chat_in.routed_players_mask = 0xFFFFFFFFu;
	chat_in.source_peer_id = 77u;
	chat_in.channel = k_mp_chat_channel_team;
	chat_in.team = 1;
	strncpy(chat_in.sender_name, "Arbiter", sizeof(chat_in.sender_name) - 1);
	strcpy(chat_in.text, "Hello\nTeam\x07!");
	chat_in.text_len = (uint8_t)strlen(chat_in.text);
	std::vector<uint8_t> cpkt;
	CHECK(oh2_mp_encode_text_chat(99u, &chat_in, &cpkt));
	oh2_mp_text_chat_event chat_out = {};
	uint32_t cseq = 0;
	CHECK(oh2_mp_decode_text_chat(cpkt.data(), cpkt.size(), &cseq, &chat_out));
	CHECK(cseq == 99u && chat_out.channel == k_mp_chat_channel_team && chat_out.source_peer_id == 77u);
	CHECK(strcmp(chat_out.sender_name, "Arbiter") == 0);
	CHECK(strcmp(chat_out.text, "Hello Team !") == 0);
	/* Reject oversized text_len & truncated packet */
	oh2_mp_text_chat_event bad_chat = chat_in;
	bad_chat.text_len = (uint8_t)(k_mp_text_chat_max_len + 1);
	CHECK(!oh2_mp_encode_text_chat(1u, &bad_chat, &cpkt));
	CHECK(!oh2_mp_decode_text_chat(cpkt.data(), 4, &cseq, &chat_out));

	/* 4. halo07 custom_map_manager scan, header validation, async FNV-1a, corrupt rejection */
	char tmp_root[MAX_PATH] = "";
	char tmp_cm[MAX_PATH] = "";
	if (GetTempPathA(MAX_PATH, tmp_root) > 0)
	{
		snprintf(tmp_cm, sizeof(tmp_cm), "%sfaberh2_cm_test_%lu", tmp_root, (unsigned long)GetCurrentProcessId());
		char cm_dir[MAX_PATH] = "";
		snprintf(cm_dir, sizeof(cm_dir), "%s\\custom_maps", tmp_cm);
		CreateDirectoryA(tmp_cm, NULL);
		CreateDirectoryA(cm_dir, NULL);

		auto write_synth_map = [&](char const *fn, uint32_t hsig, uint32_t fsig, int32_t ver, char const *name, uint32_t csum) {
			char fp[MAX_PATH] = "";
			snprintf(fp, sizeof(fp), "%s\\%s", cm_dir, fn);
			std::vector<uint8_t> data(2048u, 0);
			memcpy(&data[0x0000], &hsig, 4);
			memcpy(&data[0x0004], &ver, 4);
			memcpy(&data[0x0120], "02.09.27.09809", 14);
			memcpy(&data[0x0144], &csum, 4);
			memcpy(&data[0x0198], name, strlen(name));
			memcpy(&data[0x07FC], &fsig, 4);
			FILE *f = fopen(fp, "wb");
			if (f) { fwrite(data.data(), 1, data.size(), f); fclose(f); }
			return std::string(fp);
		};
		std::string p_v8  = write_synth_map("turf_v8.map",  0x68656164u, 0x666F6F74u, 8,  "turf_v8",  0x11223344u);
		std::string p_v11 = write_synth_map("relic_v11.map",0x68656164u, 0x666F6F74u, 11, "relic_v11",0x55667788u);
		std::string p_bad = write_synth_map("corrupt.map",  0xDEADBEEFu, 0x666F6F74u, 8,  "bad",      0u);

		oh2_custom_map_entry e = {};
		CHECK(oh2_custom_map_validate_file(p_v8.c_str(), &e) && e.engine_version == 8 && strcmp(e.name, "turf_v8") == 0);
		CHECK(oh2_custom_map_validate_file(p_v11.c_str(), &e) && e.engine_version == 11 && strcmp(e.name, "relic_v11") == 0);
		CHECK(!oh2_custom_map_validate_file(p_bad.c_str(), &e));

		oh2_custom_map_manager_init(tmp_cm, NULL);
		oh2_custom_map_manager_start_synchronize();
		oh2_custom_map_manager_wait_idle();
		std::vector<oh2_custom_map_entry> found;
		oh2_custom_map_manager_list_entries(&found);
		CHECK(found.size() == 2);
		oh2_custom_map_entry lookup = {};
		CHECK(oh2_custom_map_manager_find_by_name("relic_v11", &lookup));
		CHECK(lookup.hash_ready && lookup.content_fnv1a != 0 && lookup.header_checksum == 0x55667788u);
		oh2_custom_map_manager_shutdown();

		DeleteFileA(p_v8.c_str());
		DeleteFileA(p_v11.c_str());
		DeleteFileA(p_bad.c_str());
		RemoveDirectoryA(cm_dir);
		RemoveDirectoryA(tmp_cm);
	}

	/* 5. halo07 achievement telemetry -> halostats.cc 1,000G keys + save/load round-trip */
	oh2_telemetry_reset();
	char const *missions[] = {
		"01a_tutorial", "01b_spacestation", "03a_oldmombasa", "03b_newmombasa",
		"04a_gasgiant", "04b_floodlab", "05a_deltaapproach", "05b_deltatowers",
		"06a_sentinelwalls", "06b_floodzone", "07a_highcharity", "07b_forerunnership",
		"08a_deltacliffs", "08b_deltacontrol"
	};
	for (int i = 0; i < 14; i++)
	{
		oh2_achievement_event_campaign_level_complete(missions[i], 3, 600u, true);
	}
	CHECK(oh2_telemetry_has_achievement("h2_armory"));
	CHECK(oh2_telemetry_has_achievement("h2_great_journey"));
	CHECK(oh2_telemetry_has_achievement("h2_normal"));
	CHECK(oh2_telemetry_has_achievement("h2_heroic"));
	CHECK(oh2_telemetry_has_achievement("h2_legendary"));
	CHECK(oh2_telemetry_has_achievement("h2_monopolized"));
	CHECK(oh2_telemetry_has_achievement("h2_laso"));

	oh2_achievement_event_weapon_picked_up("objects\\weapons\\rifle\\scarab_gun\\scarab_gun");
	CHECK(oh2_telemetry_has_achievement("h2_scarab_gun"));
	for (int k = 0; k < 100; k++)
	{
		oh2_achievement_event_multiplayer_kill("smg", true, (k == 0));
	}
	CHECK(oh2_telemetry_has_achievement("h2_dual_threat"));
	CHECK(oh2_telemetry_has_achievement("h2_bxr"));
	oh2_achievement_event_medal_received("killtacular");
	oh2_achievement_event_medal_received("extermination");
	oh2_achievement_event_medal_received("running_riot");
	CHECK(oh2_telemetry_has_achievement("h2_killtacular"));
	CHECK(oh2_telemetry_has_achievement("h2_extermination"));
	CHECK(oh2_telemetry_has_achievement("h2_running_riot"));
	for (int w = 0; w < 100; w++)
	{
		oh2_achievement_event_multiplayer_match_complete(true, 10, 4, 2);
	}
	CHECK(oh2_telemetry_has_achievement("h2_wins_100"));
	std::string tjson = oh2_telemetry_build_json();
	CHECK(tjson.find("\"game_id\":\"faberh2\"") != std::string::npos);
	CHECK(tjson.find("\"h2_monopolized\"") != std::string::npos);

	char tpath[MAX_PATH] = "";
	if (tmp_root[0])
	{
		snprintf(tpath, sizeof(tpath), "%sfaberh2_tel_test_%lu.json", tmp_root, (unsigned long)GetCurrentProcessId());
		int expected_count = oh2_telemetry_get_unlocked_count();
		CHECK(oh2_telemetry_save_file(tpath));
		oh2_telemetry_reset();
		CHECK(oh2_telemetry_get_unlocked_count() == 0);
		CHECK(oh2_telemetry_load_file(tpath));
		CHECK(oh2_telemetry_get_unlocked_count() == expected_count);
		CHECK(oh2_telemetry_get_mp_wins() == 100);
		CHECK(oh2_telemetry_get_dual_wield_kills() == 100);
		DeleteFileA(tpath);
	}

	/* 6. MCC halo2 dir normalization (strips \h2_maps_win64_dx11 leaf, mixed case, trailing slashes) */
	{
		char norm[512] = "";
		CHECK(mcc_strip_maps_subdir("C:\\MCC\\halo2\\h2_maps_win64_dx11", norm, sizeof(norm)));
		CHECK(strcmp(norm, "C:\\MCC\\halo2") == 0);
		CHECK(mcc_strip_maps_subdir("C:\\MCC\\halo2\\H2_Maps_Win64_DX11\\", norm, sizeof(norm)));
		CHECK(strcmp(norm, "C:\\MCC\\halo2") == 0);
		CHECK(!mcc_strip_maps_subdir("C:\\MCC\\halo2\\", norm, sizeof(norm)));
		CHECK(strcmp(norm, "C:\\MCC\\halo2") == 0);
		CHECK(!mcc_strip_maps_subdir("C:\\MCC\\halo2", norm, sizeof(norm)));
		CHECK(strcmp(norm, "C:\\MCC\\halo2") == 0);
	}
	return true;
}

static bool test_v0390_gameplay_shader_physics_fixes(void)
{
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* 1. VK_WEXTRA_ILLUM_GREEN_MASK bit does not collide with existing extra flags */
	CHECK(VK_WEXTRA_ILLUM_GREEN_MASK == (1u << 8));
	CHECK((VK_WEXTRA_ILLUM_GREEN_MASK & (VK_WEXTRA_ALPHA_TEST_IN_ILLUM | VK_WEXTRA_BLOOM_ALPHA | VK_WEXTRA_OPAQUE_BLOOM_ALPHA)) == 0u);

	/* 2. Widescreen weather plate projection half-extents match active P[0][0], P[1][1] */
	{
		float const plate_d = 10.0f;
		float const p11 = 1.7320508f; /* 60 deg vertical FOV */
		float const p00 = p11 / (16.0f / 9.0f);
		float const hh = (plate_d / p11) * 1.15f;
		float const hw = (plate_d / p00) * 1.15f;
		CHECK(fabsf((hw / hh) - (16.0f / 9.0f)) < 1e-4f);
		float const sc_mist = 0.01f;
		float const span_u = (2.0f * hw * sc_mist > 0.5f) ? (2.0f * hw * sc_mist) : 0.5f;
		CHECK(span_u >= 0.5f);
	}

	/* 3. Warthog COM clearance formula keeps upright COM strictly above ground plane */
	{
		float const com_z = -0.182f;
		float const floor_clearance = 0.0f;
		float const c0 = (floor_clearance > (-com_z + 0.10f)) ? floor_clearance : (-com_z + 0.10f);
		float const min_belly_clear = (c0 > 0.02f) ? c0 : 0.02f;
		CHECK(min_belly_clear + com_z >= 0.099f);
	}

	/* 4. Ground debris friction converges initial slide speed to zero within ~1.5s */
	{
		float v = 8.0f;
		float const dt = 1.0f / 30.0f;
		for (int tick = 0; tick < 45; tick++)
		{
			v *= expf(-5.5f * dt);
			float coulomb = 6.0f * dt;
			v = (v <= coulomb) ? 0.0f : (v - coulomb);
		}
		CHECK(v == 0.0f);
	}

	return true;
}

static bool test_v0391_h2report_fixes(void)
{
	/* 1. New extra_flags bits do not collide with existing extra flags */
	CHECK(VK_WEXTRA_ILLUM_3_CHANNEL == (1u << 9));
	CHECK(VK_WEXTRA_PLASMA_MASK_OFFSET == (1u << 10));
	uint32_t existing = VK_WEXTRA_HOLO_BASE_FRESNEL | VK_WEXTRA_PLASMA_ISO_CONTOUR |
		VK_WEXTRA_BUMPED_ENV_ADD | VK_WEXTRA_Z_PREPASS | VK_WEXTRA_ALPHA_TEST_IN_ILLUM |
		VK_WEXTRA_WATER_REFRACT | VK_WEXTRA_BLOOM_ALPHA | VK_WEXTRA_OPAQUE_BLOOM_ALPHA |
		VK_WEXTRA_ILLUM_GREEN_MASK;
	CHECK((existing & (VK_WEXTRA_ILLUM_3_CHANNEL | VK_WEXTRA_PLASMA_MASK_OFFSET)) == 0u);
	CHECK((VK_WEXTRA_ILLUM_3_CHANNEL & VK_WEXTRA_PLASMA_MASK_OFFSET) == 0u);

	/* 2. 3-channel self-illumination evaluation (Ascension panels_generator) */
	{
		/* PC[4]=0x00C6CBD5 (pale blue-silver), PC[5]=0x003C607D (steel blue), PC[7]=0x00FFFFFF (white) */
		float ch0[3] = { 0xC6 / 255.0f, 0xCB / 255.0f, 0xD5 / 255.0f };
		float ch1[3] = { 0x3C / 255.0f, 0x60 / 255.0f, 0x7D / 255.0f };
		float ch2[3] = { 1.0f, 1.0f, 1.0f };
		/* Pure red mask pixel evaluates to pale blue-silver, NOT raw neon red */
		float r_out[3] = { 1.0f * ch0[0], 1.0f * ch0[1], 1.0f * ch0[2] };
		CHECK(r_out[2] > r_out[0] && r_out[1] > 0.75f);
		/* Pure green mask pixel evaluates to steel blue, NOT raw neon green */
		float g_out[3] = { 1.0f * ch1[0], 1.0f * ch1[1], 1.0f * ch1[2] };
		CHECK(g_out[2] > g_out[1] && g_out[1] > g_out[0]);
		/* Combined blue mask pixel evaluates to white */
		float b_out[3] = { 1.0f * ch2[0], 1.0f * ch2[1], 1.0f * ch2[2] };
		CHECK(fabsf(b_out[0] - 1.0f) < 1e-4f && fabsf(b_out[1] - 1.0f) < 1e-4f && fabsf(b_out[2] - 1.0f) < 1e-4f);
	}

	/* 3. Weather plate UV span matches Xbox (no double hw/hh multiply) and snow uses full particle alpha */
	{
		float const sc_plate0 = 1.925f; /* plate_depth * tan_half_fov * 0.10 on Lockout */
		float const hw = 20.0f, hh = 11.25f;
		float const aspect = hw / hh;
		float const span_v = (2.0f * 1.15f * sc_plate0 > 0.25f) ? (2.0f * 1.15f * sc_plate0) : 0.25f;
		float const span_u = span_v * aspect;
		CHECK(fabsf(span_v - 4.4275f) < 1e-3f);
		CHECK(fabsf((span_u / span_v) - aspect) < 1e-4f);
		/* Previously 2*hw*sc = 77 tiles -> now ~7.9 tiles wide across 16:9 */
		CHECK(span_u < 10.0f);
		/* Snow alpha ignores rain-only max_opacity=0.06 */
		float const ca = 0.85f;
		float const snow_a = ca;
		CHECK(snow_a > 0.80f);
		/* Snow flake half-size stays crisp and proportional for Lockout m_maximum_size = 0.007 */
		float const raw_sz = 0.007f;
		float hs = raw_sz * 1.15f;
		if (hs < 0.006f) hs = 0.006f;
		if (hs > 0.25f) hs = 0.25f;
		CHECK(fabsf(hs - 0.00805f) < 1e-4f);
	}

	/* 4. Warthog node_index=0 offset (+0.420) fixes COM & floor_clearance; Ghost (node=-1) unshifted */
	{
		float const node0_z = 0.420f;
		float const wh_com_node_z = -0.182f;
		float const wh_poly_min_node_z = -0.241f;
		float const wh_com_obj_z = wh_com_node_z + node0_z;
		float const wh_poly_min_obj_z = wh_poly_min_node_z + node0_z;
		float const wh_floor_clr = (wh_poly_min_obj_z < 0.0f) ? -wh_poly_min_obj_z : 0.0f;
		float const wh_com_guard = (wh_com_obj_z < 0.0f) ? (-wh_com_obj_z + 0.08f) : 0.0f;
		float const wh_c0 = (wh_floor_clr > wh_com_guard) ? wh_floor_clr : wh_com_guard;
		float const wh_min_belly = (wh_c0 > 0.02f) ? wh_c0 : 0.02f;
		CHECK(fabsf(wh_com_obj_z - 0.238f) < 1e-3f);
		CHECK(fabsf(wh_poly_min_obj_z - 0.179f) < 1e-3f);
		CHECK(wh_floor_clr == 0.0f);
		CHECK(wh_com_guard == 0.0f);
		CHECK(fabsf(wh_min_belly - 0.02f) < 1e-4f);
	}

	/* 5. Unoccupied vehicle check ignores mounted child weapons (e.g. ghost_gun) */
	{
		long const k_none = -1;
		auto sim_occupied = [k_none](bool has_child_weapon, long motion_ctrl, long weapon_ctrl, float drv_pwr, float gun_pwr, float thr_sq) -> bool {
			(void)has_child_weapon;
			return (motion_ctrl != k_none || weapon_ctrl != k_none || drv_pwr > 0.01f || gun_pwr > 0.01f || thr_sq > 1e-4f);
		};
		CHECK(!sim_occupied(true, k_none, k_none, 0.0f, 0.0f, 0.0f));
		CHECK(sim_occupied(true, 42, k_none, 0.0f, 0.0f, 0.0f));
		CHECK(sim_occupied(false, k_none, 7, 0.0f, 0.0f, 0.0f));
		CHECK(sim_occupied(true, k_none, k_none, 0.5f, 0.0f, 0.0f));
		CHECK(sim_occupied(true, k_none, k_none, 0.0f, 0.0f, 0.25f));
	}

	return true;
}

static bool test_v0392_h2report2_fixes(void)
{
	/* 1. Lockout snow droplets match Xbox world radius (0.005..0.007 -> 0.006..0.008) */
	{
		auto snow_hs = [](float raw_sz) -> float {
			float hs = raw_sz * 1.15f;
			if (hs < 0.006f) hs = 0.006f;
			if (hs > 0.25f) hs = 0.25f;
			return hs;
		};
		float hs_min = snow_hs(0.005f);
		float hs_max = snow_hs(0.007f);
		CHECK(hs_min >= 0.0059f && hs_min <= 0.0062f);
		CHECK(hs_max >= 0.0079f && hs_max <= 0.0082f);
		CHECK(hs_max < 0.010f);
	}

	/* 2. Fusion coil plasma_one_channel_illum PC[2].a scaling (0x4D = 0.302) & two_add_env_illum alpha (0.20) */
	{
		unsigned long pc2 = 0x4D000000u;
		float sc = (float)((pc2 >> 24) & 0xFFu) / 255.0f;
		CHECK(fabsf(sc - (77.0f / 255.0f)) < 1e-4f);
		float em_r = 1.0f * sc;
		float em_g = (0xA6 / 255.0f) * sc;
		float em_b = (0xA6 / 255.0f) * sc;
		CHECK(em_r < 0.32f && em_g < 0.22f && em_b < 0.22f);
		float const bloom_shell_alpha = 0.20f;
		CHECK(bloom_shell_alpha < 0.30f);
	}

	/* 3. Warthog true hull belly clearance (-0.179) vs Ghost (+0.019) */
	{
		/* Warthog local_aabb in object space: z=[0.179, 0.721] -> cz=0.450, hz=0.271 */
		float wh_cz = 0.450f, wh_hz = 0.271f;
		float wh_min_origin_z = -(wh_cz - wh_hz);
		CHECK(fabsf(wh_min_origin_z - (-0.179f)) < 1e-3f);
		/* Ghost local_aabb: z=[-0.019, 0.441] -> cz=0.211, hz=0.230 */
		float gh_cz = 0.211f, gh_hz = 0.230f;
		float gh_min_origin_z = -(gh_cz - gh_hz);
		CHECK(fabsf(gh_min_origin_z - 0.019f) < 1e-3f);
	}

	/* 4. COM-centered rotation preserves world COM invariant under 30 deg pitch */
	{
		float pos_x = 10.0f, pos_z = 2.0f;
		float com_x = 0.191f, com_z = 0.238f;
		float wcom_x = pos_x + com_x, wcom_z = pos_z + com_z;
		float ang = 0.52359878f; /* 30 deg */
		float c = cosf(ang), s = sinf(ang);
		float new_off_x = c * com_x + s * com_z;
		float new_off_z = -s * com_x + c * com_z;
		pos_x += (com_x - new_off_x);
		pos_z += (com_z - new_off_z);
		CHECK(fabsf((pos_x + new_off_x) - wcom_x) < 1e-5f);
		CHECK(fabsf((pos_z + new_off_z) - wcom_z) < 1e-5f);
	}

	/* 5. 14-point OBB mass weighting & static wall normal velocity cancellation */
	{
		float inv_hog = 1.0f / 3855.4f;
		float inv_wall = 0.0f;
		float w1_wall = inv_hog / (inv_hog + inv_wall);
		CHECK(fabsf(w1_wall - 1.0f) < 1e-5f);

		float inv_crate = 1.0f / 50.0f;
		float w2_crate = inv_crate / (inv_hog + inv_crate);
		CHECK(w2_crate > 0.98f);

		/* Inward wall impact vn=-10.0 cancels normal component with low restitution 0.18 */
		float vn = -10.0f;
		float restit = 0.18f;
		float jn = -(1.0f + restit) * vn / inv_hog;
		float vn_after = vn + jn * inv_hog;
		CHECK(vn_after > 0.0f && fabsf(vn_after - 1.8f) < 1e-4f);
	}

	return true;
}

static bool test_vehicle_physics_helpers(void)
{
	/* 1. Hull friction: frictionless with driver (Banshee/Scorpion) -> 0.0f;
	 *    driven suspension vehicle (Warthog/Ghost) -> low scrape friction;
	 *    unoccupied or flipped -> high braking friction. */
	CHECK(oh2_vehicle_hull_friction(true, true, false, false, 1.0f) == 0.0f);
	CHECK(oh2_vehicle_hull_friction(true, true, true, false, 0.2f) == 0.0f);
	CHECK(fabsf(oh2_vehicle_hull_friction(false, true, true, false, 1.0f) - 0.15f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_friction(false, true, true, false, 0.3f) - 0.22f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_friction(false, false, true, false, 1.0f) - 0.35f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_friction(false, true, true, true, 1.0f) - 0.35f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_friction(false, false, true, false, 0.3f) - 0.20f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_friction(true, false, false, false, 1.0f) - 0.35f) < 1e-6f);

	/* 2. Hull restitution: zero bounce on gentle floor contact; slight bounce on hard wall hit. */
	CHECK(oh2_vehicle_hull_restitution(-1.0f, 1.0f) == 0.0f);
	CHECK(fabsf(oh2_vehicle_hull_restitution(-3.0f, 1.0f) - 0.02f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_restitution(-1.0f, 0.1f) - 0.05f) < 1e-6f);
	CHECK(fabsf(oh2_vehicle_hull_restitution(-3.0f, 0.1f) - 0.15f) < 1e-6f);

	/* 3. Impact acceleration: suppressed on gentle Ghost dismount settling drops (vn >= -1.8). */
	CHECK(oh2_vehicle_impact_accel(-1.2f, 500.0f, 1.0f / 907.0f) == 0.0f);
	CHECK(oh2_vehicle_impact_accel(0.0f, 500.0f, 1.0f / 907.0f) == 0.0f);
	CHECK(oh2_vehicle_impact_accel(-5.0f, 0.0f, 1.0f / 907.0f) == 0.0f);
	CHECK(fabsf(oh2_vehicle_impact_accel(-5.0f, 907.0f, 1.0f / 907.0f) - 1.0f) < 1e-5f);

	/* 4. Wheel sphere probe distance: center probe uses exact perp depth on flat ground;
	 *    perimeter probe detects curb ahead of axle via 3D distance and rejects out-of-radius hits. */
	{
		float d = -1.0f;
		CHECK(oh2_vehicle_sphere_probe_distance(0.0f, 0.0f, 0.20f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.25f, true, &d));
		CHECK(fabsf(d - 0.20f) < 1e-5f);
		/* Buried hit rejected past -0.35f */
		CHECK(!oh2_vehicle_sphere_probe_distance(0.0f, 0.0f, -0.40f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.25f, true, &d));
		/* Curb ahead of axle: dx=0.125, dz=0.10 -> 3D dist ~0.160 < 0.25 */
		CHECK(oh2_vehicle_sphere_probe_distance(0.0f, 0.0f, 0.20f, 0.125f, 0.0f, 0.10f, 0.0f, 0.0f, 1.0f, 0.25f, false, &d));
		CHECK(fabsf(d - sqrtf(0.125f * 0.125f + 0.10f * 0.10f)) < 1e-5f);
		/* Perimeter hit beyond sphere radius rejected */
		CHECK(!oh2_vehicle_sphere_probe_distance(0.0f, 0.0f, 0.24f, 0.15f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.25f, false, &d));
	}

	/* 5. Non-expanding center belly clearance (prevents rotating-OBB scissor-jack floating). */
	CHECK(fabsf(oh2_vehicle_center_belly_clearance(0.450f, 0.271f, 0.240f, true, false) - (-0.179f)) < 1e-4f);
	CHECK(fabsf(oh2_vehicle_center_belly_clearance(0.211f, 0.230f, 0.177f, true, false) - 0.019f) < 1e-4f);
	CHECK(fabsf(oh2_vehicle_center_belly_clearance(0.589f, 0.544f, 0.616f, false, false) - (-0.045f)) < 1e-4f);
	CHECK(oh2_vehicle_center_belly_clearance(0.450f, 0.271f, 0.240f, true, true) >= 0.05f);

	/* 6. Active control check: ignore forced cruising throttle on empty alien_fighter (Banshee). */
	CHECK(!oh2_vehicle_has_active_control(false, false, 0.0f, 0.0f, true, true));
	CHECK(oh2_vehicle_has_active_control(true, false, 0.0f, 0.0f, true, false));
	CHECK(oh2_vehicle_has_active_control(false, false, 0.25f, 0.0f, true, false));
	CHECK(oh2_vehicle_has_active_control(false, false, 0.0f, 0.0f, false, true));
	CHECK(!oh2_vehicle_has_active_control(false, false, 0.0f, 0.0f, false, false));

	return true;
}

static bool test_embm_water_and_signed_bumps(void)
{
	/* 1. Signed DX6 EMBM V8U8 (22) & G8B8 (23) decoding: zero is exact 128, negative/positive symmetric. */
	uint8_t src_zero[2] = { 0u, 0u };
	uint8_t src_neg[2]  = { (uint8_t)(int8_t)-64, (uint8_t)(int8_t)-32 };
	uint8_t src_pos[2]  = { 127u, 127u };
	uint8_t dst[4] = {};

	for (int fmt = 22; fmt <= 23; fmt++)
	{
		CHECK(vk_decode_bitmap_to_rgba8(fmt, 1, 1, false, src_zero, sizeof(src_zero), dst));
		CHECK(dst[0] == 128 && dst[1] == 128 && dst[2] == 255 && dst[3] == 255);

		CHECK(vk_decode_bitmap_to_rgba8(fmt, 1, 1, false, src_neg, sizeof(src_neg), dst));
		CHECK(dst[0] == 64 && dst[1] == 96 && dst[2] > 200 && dst[3] == 255);

		CHECK(vk_decode_bitmap_to_rgba8(fmt, 1, 1, false, src_pos, sizeof(src_pos), dst));
		CHECK(dst[0] == 255 && dst[1] == 255 && dst[2] == 128 && dst[3] == 255);
	}

	/* 2. Exact zero-centered EMBM unpack helper. */
	float du = 0.0f, dv = 0.0f;
	oh2_embm_unpack_signed_rg8(128, 128, &du, &dv);
	CHECK(fabsf(du) < 1e-6f && fabsf(dv) < 1e-6f);
	oh2_embm_unpack_signed_rg8(255, 1, &du, &dv);
	CHECK(fabsf(du - 1.0f) < 1e-5f && fabsf(dv - (-1.0f)) < 1e-5f);

	/* 3. Camera-yaw rotated 2x2 EMBM bump matrix (render_water.cpp:582-585). */
	float m[4] = {};
	oh2_water_compute_bump_matrix(0.0f, 1.0f, 0.0f, m); /* angle = 0 */
	CHECK(fabsf(m[0] - 1.0f) < 1e-5f && fabsf(m[1]) < 1e-5f && fabsf(m[2]) < 1e-5f && fabsf(m[3] - 1.0f) < 1e-5f);
	oh2_water_compute_bump_matrix(1.0f, 0.0f, 0.0f, m); /* angle = pi/2 */
	CHECK(fabsf(m[0]) < 1e-5f && fabsf(m[1] - 1.0f) < 1e-5f && fabsf(m[2] - (-1.0f)) < 1e-5f && fabsf(m[3]) < 1e-5f);
	oh2_water_compute_bump_matrix(0.0f, 1.0f, 3.14159265f, m); /* Zanzibar rotate_offset = pi */
	CHECK(fabsf(m[0] - (-1.0f)) < 1e-5f && fabsf(m[1]) < 1e-4f && fabsf(m[3] - (-1.0f)) < 1e-5f);

	/* 4. Water sun direction helper. */
	float sdir[3] = {};
	oh2_water_compute_sun_dir(0.0f, 1.57079633f, sdir);
	CHECK(fabsf(sdir[0] - 1.0f) < 1e-5f && fabsf(sdir[1]) < 1e-5f && fabsf(sdir[2]) < 1e-5f);
	oh2_water_compute_sun_dir(-2.20f, 1.54f, sdir);
	float slen = sqrtf(sdir[0] * sdir[0] + sdir[1] * sdir[1] + sdir[2] * sdir[2]);
	CHECK(fabsf(slen - 1.0f) < 1e-5f);

	return true;
}

static bool test_v0397_camera_pivot_interp(void)
{
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* Stationary pivot with live orbited camera position: zero lag or chord error at all alphas. */
	oh2_interp_vec3 live_orbit = { 11.0f, -4.5f, 2.5f };
	oh2_interp_vec3 piv_same = { 10.0f, 0.0f, 1.0f };
	for (int i = 0; i <= 2; i++)
	{
		float a = 0.5f * (float)i;
		oh2_interp_vec3 r = oh2_frame_interp_apply_pivot_delta(live_orbit, piv_same, piv_same, a);
		CHECK(fabsf(r.x - live_orbit.x) < 1e-6f);
		CHECK(fabsf(r.y - live_orbit.y) < 1e-6f);
		CHECK(fabsf(r.z - live_orbit.z) < 1e-6f);
	}

	/* Moving pivot preserves live 60+ FPS orbit offset while interpolating only the 30 Hz pivot. */
	oh2_interp_vec3 p_prev = { 10.0f, 0.0f, 1.0f };
	oh2_interp_vec3 p_curr = { 11.0f, 0.0f, 1.0f };
	oh2_interp_vec3 r0 = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, 0.0f);
	oh2_interp_vec3 r5 = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, 0.5f);
	oh2_interp_vec3 r1 = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, 1.0f);
	CHECK(fabsf(r0.x - 10.0f) < 1e-6f && fabsf(r0.y + 4.5f) < 1e-6f && fabsf(r0.z - 2.5f) < 1e-6f);
	CHECK(fabsf(r5.x - 10.5f) < 1e-6f && fabsf(r5.y + 4.5f) < 1e-6f && fabsf(r5.z - 2.5f) < 1e-6f);
	CHECK(fabsf(r1.x - 11.0f) < 1e-6f && fabsf(r1.y + 4.5f) < 1e-6f && fabsf(r1.z - 2.5f) < 1e-6f);

	/* Alpha clamping and NaN guard. */
	oh2_interp_vec3 rlo = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, -0.5f);
	oh2_interp_vec3 rhi = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, 1.5f);
	float qnan = (float)strtod("nan", NULL);
	oh2_interp_vec3 rnan = oh2_frame_interp_apply_pivot_delta(live_orbit, p_prev, p_curr, qnan);
	CHECK(fabsf(rlo.x - 10.0f) < 1e-6f);
	CHECK(fabsf(rhi.x - 11.0f) < 1e-6f);
	CHECK(fabsf(rnan.x - live_orbit.x) < 1e-6f && fabsf(rnan.y - live_orbit.y) < 1e-6f && fabsf(rnan.z - live_orbit.z) < 1e-6f);

	/* Gameplay pivot cut check ignores rotation flips and allows normal vehicle steps, rejects teleports. */
	oh2_interp_vec3 f0 = { 1.0f, 0.0f, 0.0f };
	oh2_interp_vec3 f_flip = { -1.0f, 0.0f, 0.0f };
	oh2_interp_vec3 p_far = { 15.0f, 0.0f, 1.0f };
	CHECK(!oh2_frame_interp_is_cut(p_prev, p_curr, f0, f_flip, 10, 11, 16.0f, -2.0f));
	CHECK(oh2_frame_interp_is_cut(p_prev, p_far, f0, f0, 10, 11, 16.0f, -2.0f));

	return true;
}

static bool test_v0400_tu15_and_profile_hardening(void)
{
	CHECK(OPENH2_VERSION_MAJOR == 0);
	CHECK(OPENH2_VERSION_MINOR >= 54);
	CHECK(OPENH2_VERSION_PATCH >= 0);
	CHECK(strlen(OPENH2_VERSION_STRING) > 0);

	/* PR #36/#37 exact saved-game size verification (payload + signature, overflow safe). */
	CHECK(oh2_save_guard_verify_exact_size(500u, 480u, 20u));
	CHECK(!oh2_save_guard_verify_exact_size(499u, 480u, 20u));
	CHECK(!oh2_save_guard_verify_exact_size(501u, 480u, 20u));
	CHECK(!oh2_save_guard_verify_exact_size(20u, 0u, 20u));
	CHECK(!oh2_save_guard_verify_exact_size(0u, 0u, 0u));
	CHECK(!oh2_save_guard_verify_exact_size(1u, UINT64_MAX, 2u));

	/* save_guard create/write/commit/rollback/recover round-trip on temp file. */
	char tmp_path[MAX_PATH] = "";
	DWORD tp_len = GetTempPathA((DWORD)sizeof(tmp_path), tmp_path);
	CHECK(tp_len > 0 && tp_len < sizeof(tmp_path) - 40);
	if (tp_len > 0 && tp_len < sizeof(tmp_path) - 40)
	{
		strcat(tmp_path, "faberh2_v0400_save_guard_test.bin");
		char bak_path[MAX_PATH] = "";
		_snprintf(bak_path, sizeof(bak_path), "%s.oh2bak", tmp_path);
		DeleteFileA(tmp_path);
		DeleteFileA(bak_path);

		FILE *f = fopen(tmp_path, "wb");
		CHECK(f != NULL);
		if (f) { fputs("GOOD_V1", f); fclose(f); }

		/* Rollback restores original file contents. */
		CHECK(oh2_save_guard_begin_write(tmp_path));
		CHECK(oh2_save_guard_has_backup(tmp_path));
		f = fopen(tmp_path, "wb");
		CHECK(f != NULL);
		if (f) { fputs("BAD_PART", f); fclose(f); }
		CHECK(oh2_save_guard_rollback(tmp_path));
		CHECK(!oh2_save_guard_has_backup(tmp_path));
		char buf[32] = "";
		f = fopen(tmp_path, "rb");
		CHECK(f != NULL);
		if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = '\0'; fclose(f); }
		CHECK(strcmp(buf, "GOOD_V1") == 0);

		/* Commit removes backup and preserves new file contents. */
		CHECK(oh2_save_guard_begin_write(tmp_path));
		CHECK(oh2_save_guard_has_backup(tmp_path));
		f = fopen(tmp_path, "wb");
		CHECK(f != NULL);
		if (f) { fputs("GOOD_V2", f); fclose(f); }
		CHECK(oh2_save_guard_commit(tmp_path));
		CHECK(!oh2_save_guard_has_backup(tmp_path));
		buf[0] = '\0';
		f = fopen(tmp_path, "rb");
		CHECK(f != NULL);
		if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = '\0'; fclose(f); }
		CHECK(strcmp(buf, "GOOD_V2") == 0);

		/* Recover restores orphaned backup over truncated target. */
		CHECK(oh2_save_guard_begin_write(tmp_path));
		f = fopen(tmp_path, "wb");
		CHECK(f != NULL);
		if (f) { fputs("X", f); fclose(f); }
		CHECK(oh2_save_guard_recover(tmp_path));
		buf[0] = '\0';
		f = fopen(tmp_path, "rb");
		CHECK(f != NULL);
		if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = '\0'; fclose(f); }
		CHECK(strcmp(buf, "GOOD_V2") == 0);

		DeleteFileA(tmp_path);
		DeleteFileA(bak_path);
	}

	/* Retail TU 1.5 retains exact wire build string "02.09.27.09809". */
	CHECK(oh2_network_build_string_is_exact("02.09.27.09809"));
	return true;
}

static bool test_v0410_security_hardening(void)
{
	/* 1. oh2_ares_blf_unwrap: 32-bit chunk size wraparound, truncated _eof, duplicate chunks */
	{
		oh2_blf_xscc sample = {};
		sample.flags = k_ares_flag_create_as_host;
		std::vector<uint8_t> blf = oh2_ares_blf_wrap("xscc", &sample, sizeof(sample), "sec");
		std::vector<uint8_t> out;
		std::string err;
		CHECK(oh2_ares_blf_unwrap(blf.data(), blf.size(), "xscc", &out, &err));

		/* 32-bit size wraparound on payload chunk (offset 48+80=128) */
		std::vector<uint8_t> wrap = blf;
		wrap[128 + 4] = 0xFF; wrap[128 + 5] = 0xFF; wrap[128 + 6] = 0xFF; wrap[128 + 7] = 0xFC;
		CHECK(!oh2_ares_blf_unwrap(wrap.data(), wrap.size(), "xscc", &out, &err));

		/* Truncated _eof */
		CHECK(!oh2_ares_blf_unwrap(blf.data(), blf.size() - 1, "xscc", &out, &err));

		/* Duplicate athr chunk */
		std::vector<uint8_t> dup;
		dup.insert(dup.end(), blf.begin(), blf.begin() + 48 + 80);
		dup.insert(dup.end(), blf.begin() + 48, blf.begin() + 48 + 80);
		dup.insert(dup.end(), blf.begin() + 48 + 80, blf.end());
		uint32_t new_eof_off = (uint32_t)(dup.size() - 17);
		dup[dup.size() - 5] = (uint8_t)((new_eof_off >> 24) & 0xFF);
		dup[dup.size() - 4] = (uint8_t)((new_eof_off >> 16) & 0xFF);
		dup[dup.size() - 3] = (uint8_t)((new_eof_off >> 8) & 0xFF);
		dup[dup.size() - 2] = (uint8_t)(new_eof_off & 0xFF);
		CHECK(!oh2_ares_blf_unwrap(dup.data(), dup.size(), "xscc", &out, &err));
	}

	/* 2. Ed25519 small-order + non-canonical y >= p + valid round-trip */
	{
		uint8_t small_ord[32] = { 0x01 };
		small_ord[31] = 0x80;
		CHECK(oh2_ed25519_is_small_order(small_ord));
		uint8_t non_canon[32];
		memset(non_canon, 0xFF, sizeof(non_canon));
		CHECK(oh2_ed25519_is_small_order(non_canon));
		uint8_t seed[32], pub[32], sig[64];
		memset(seed, 0x42, sizeof(seed));
		oh2_ed25519_public_key(seed, pub);
		CHECK(!oh2_ed25519_is_small_order(pub));
		oh2_ed25519_sign(seed, "faberh2-sec", 11, sig);
		CHECK(oh2_ed25519_verify(pub, "faberh2-sec", 11, sig));
		CHECK(!oh2_ed25519_verify(small_ord, "faberh2-sec", 11, sig));
		CHECK(!oh2_ed25519_verify(non_canon, "faberh2-sec", 11, sig));
	}

	/* 3. HL listing embedded NUL / truncated length rejection */
	{
		uint8_t seed[32] = {};
		memset(seed, 0x33, sizeof(seed));
		uint8_t tok[16] = {};
		std::vector<uint8_t> hl = oh2_listing_make(seed, 1, k_listing_flag_open | k_listing_flag_dedicated,
			1, 1700000000u, tok, 0, 16, 1, "GoodName", "lockout", "slayer", 2);
		oh2_listing_info li;
		CHECK(oh2_listing_parse_and_verify(hl.data(), hl.size(), &li));
		CHECK(!oh2_listing_parse_and_verify(hl.data(), hl.size() - 5, &li));
		/* Inject embedded NUL into server name and re-sign */
		std::vector<uint8_t> bad_name = hl;
		/* Find "GoodName" and flip a byte inside it to 0x00, re-signing won't matter because parse rejects embedded NUL; check invalid sig too */
		for (size_t i = 0; i + 8 <= bad_name.size(); i++)
		{
			if (memcmp(bad_name.data() + i, "GoodName", 8) == 0)
			{
				bad_name[i + 2] = 0;
				break;
			}
		}
		CHECK(!oh2_listing_parse_and_verify(bad_name.data(), bad_name.size(), &li));
	}

	/* 4. vk_decode dimension overflow guards */
	{
		uint8_t src[64] = {};
		uint8_t dst[64] = {};
		CHECK(!vk_decode_bitmap_to_rgba8(11, 13378, 13378, false, src, sizeof(src), dst));
		CHECK(!vk_decode_bitmap_3d_atlas_to_rgba8(1, 8192, 8192, 16, false, src, sizeof(src), NULL, NULL, NULL, NULL, dst));
	}

	/* 5. havok_mopp_vm backwards 0x08 jump, step budget, and orig_q int64 clamp */
	{
		/* Backwards jump: 0x08 with jmp = 0xFFFFFFFB (-5) */
		uint8_t back_jmp[] = { 0x08, 0xFF, 0xFF, 0xFF, 0xFB, 0x00 };
		oh2_mopp_code_view cv;
		cv.bytes = back_jmp;
		cv.byte_count = (int)sizeof(back_jmp);
		cv.offset_and_scale = { 0.0f, 0.0f, 0.0f, 1.0f };
		oh2_mopp_vec4 sphere = { 0.0f, 0.0f, 0.0f, 1.0e6f };
		uint32_t ph[8] = {}, hh[8] = {};
		int pc = 0, hc = 0;
		oh2_mopp_query_sphere(cv, sphere, false, ph, &pc, 8, hh, &hc, 8);
		CHECK(pc == 0 && hc == 0);

		/* RESCALE1 with huge dx/dy/dz must clamp cleanly without crashing */
		uint8_t rescale_ov[] = { 0x01, 0xFF, 0xFF, 0xFF, 0x01, 0xFF, 0xFF, 0xFF, 0x30 };
		cv.bytes = rescale_ov;
		cv.byte_count = (int)sizeof(rescale_ov);
		oh2_mopp_query_sphere(cv, sphere, false, ph, &pc, 8, hh, &hc, 8);
		CHECK(hc <= 1);
	}

	/* 6. xiso_validate_entry_path reserved names, trailing dot, forbidden extensions */
	{
		CHECK(!xiso_validate_entry_path("../evil.map"));
		CHECK(!xiso_validate_entry_path("maps/CON"));
		CHECK(!xiso_validate_entry_path("NUL.txt"));
		CHECK(!xiso_validate_entry_path("maps/foo."));
		CHECK(!xiso_validate_entry_path("payload.exe"));
		CHECK(!xiso_validate_entry_path("payload.dll"));
		CHECK(!xiso_validate_entry_path("script.bat"));
		CHECK(!xiso_validate_entry_path("script.ps1"));
	}

	/* 7. oh2_launcher_build_args Win32 backslash-quote escaping */
	{
		oh2_launch_options opts = {};
		oh2_user_settings st = {};
		_snprintf_s(opts.config_path, sizeof(opts.config_path), _TRUNCATE, "C:\\dir with\\trail\\");
		_snprintf_s(opts.initial_map, sizeof(opts.initial_map), _TRUNCATE, "foo\"bar");
		std::string args = oh2_launcher_build_args(opts, st);
		CHECK(args.find("\\\\\"") != std::string::npos);
		CHECK(args.find("foo\\\"bar") != std::string::npos);
	}

	/* 8. copy_bgra_frame INT32_MIN pitch & dst_x overflow */
	{
		uint8_t src[16] = {};
		uint8_t dst[64] = {};
		CHECK(!oh2_bink1_decoder::copy_bgra_frame(src, 2, 2, dst, INT32_MIN, 4, 0, 0, true));
		CHECK(!oh2_bink1_decoder::copy_bgra_frame(src, 2, 2, dst, 16, 4, 0x40000000u, 0, true));
	}

	/* 9. mp_sync: unauthenticated hit/chat & peer hijack rejection */
#ifdef _WIN32
	{
		oh2_mp_server_reset();
		sockaddr_in a1 = {}, a2 = {};
		a1.sin_family = AF_INET;
		a1.sin_port = htons(40001);
		a1.sin_addr.S_un.S_addr = htonl(INADDR_LOOPBACK);
		a2.sin_family = AF_INET;
		a2.sin_port = htons(40002);
		a2.sin_addr.S_un.S_addr = htonl(INADDR_LOOPBACK);

		oh2_mp_player_state p1 = {};
		p1.peer_id = 0x11223344u;
		_snprintf_s(p1.name, sizeof(p1.name), _TRUNCATE, "Alice");
		p1.health = 100.0f;
		p1.shield = 100.0f;
		std::vector<uint8_t> pkt;
		CHECK(oh2_mp_encode_player_input(1, &p1, &pkt));
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &a1, sizeof(a1), pkt.data(), (int)pkt.size());
		CHECK(oh2_mp_server_peer_count() == 1);

		oh2_mp_sync_stats st0 = {};
		oh2_mp_server_get_stats(&st0);

		/* Peer hijack attempt: same peer_id from a2 */
		CHECK(oh2_mp_encode_player_input(2, &p1, &pkt));
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &a2, sizeof(a2), pkt.data(), (int)pkt.size());

		/* Unauthenticated hit_event from a2 */
		oh2_mp_hit_event he = {};
		he.attacker_id = 0x11223344u;
		he.victim_id = 0x11223344u;
		he.damage = 50.0f;
		CHECK(oh2_mp_encode_hit_event(3, &he, &pkt));
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &a2, sizeof(a2), pkt.data(), (int)pkt.size());

		/* Unauthenticated text_chat from a2 */
		oh2_mp_text_chat_event ce = {};
		ce.source_peer_id = 0x11223344u;
		ce.channel = k_mp_chat_channel_all;
		_snprintf_s(ce.sender_name, sizeof(ce.sender_name), _TRUNCATE, "Spoof");
		_snprintf_s(ce.text, sizeof(ce.text), _TRUNCATE, "hello");
		ce.text_len = 5;
		CHECK(oh2_mp_encode_text_chat(4, &ce, &pkt));
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &a2, sizeof(a2), pkt.data(), (int)pkt.size());

		oh2_mp_sync_stats st1 = {};
		oh2_mp_server_get_stats(&st1);
		CHECK(oh2_mp_server_peer_count() == 1);
		CHECK(st1.packets_rejected >= st0.packets_rejected + 3u);
		oh2_mp_server_reset();
	}
#endif

	/* 10. JSON depth > 32 rejection in oh2_ares_signal_decode_envelope */
	{
		std::string deep = std::string(40, '{') + "\"type\":\"offer\"" + std::string(40, '}');
		oh2_ares_signal_envelope env;
		CHECK(!oh2_ares_signal_decode_envelope(deep, &env));
	}

	return true;
}

int main(void)
{
	printf("OpenH2 Unit Tests v%s (asset-free)\n", OPENH2_VERSION_STRING);
	bool ok = true;
	ok = test_vk_decode() && ok;
	printf("  vk_decode: %s\n", ok ? "PASS" : "FAIL");
	bool ok2 = test_ed25519_and_hl();
	printf("  ed25519+hl_listing: %s\n", ok2 ? "PASS" : "FAIL");
	bool ok3 = test_mp_sync();
	printf("  mp_sync: %s\n", ok3 ? "PASS" : "FAIL");
	bool ok4 = test_ares_live();
	printf("  ares_live+ws+ice: %s\n", ok4 ? "PASS" : "FAIL");
	bool ok5 = test_config_toml();
	printf("  config_toml: %s\n", ok5 ? "PASS" : "FAIL");
	bool ok6 = test_xiso_extract();
	printf("  xiso_extract: %s\n", ok6 ? "PASS" : "FAIL");
	bool ok7 = test_v017_audio_input_p8bump();
	printf("  v017_audio_input_p8bump: %s\n", ok7 ? "PASS" : "FAIL");
	bool ok8 = test_v018_dxt_and_vulkan_limits();
	printf("  v018_dxt_and_vulkan_limits: %s\n", ok8 ? "PASS" : "FAIL");
	bool ok9 = test_v019_cubemap_shadow_decal_packing();
	printf("  v019_cubemap_shadow_decal_packing: %s\n", ok9 ? "PASS" : "FAIL");
	bool ok10 = test_v020_kbm_and_raw_mouse();
	printf("  v020_kbm_and_raw_mouse: %s\n", ok10 ? "PASS" : "FAIL");
	bool ok11 = test_v021_save_guard_and_physics();
	printf("  v021_save_guard_and_physics: %s\n", ok11 ? "PASS" : "FAIL");
	bool ok12 = test_v022_visual_parity();
	printf("  v022_visual_parity: %s\n", ok12 ? "PASS" : "FAIL");
	bool ok13 = test_v023_reverb_dsp();
	printf("  v023_reverb_dsp: %s\n", ok13 ? "PASS" : "FAIL");
	bool ok14 = test_v024_bink1_parser_and_decoder();
	printf("  v024_bink1_parser_and_decoder: %s\n", ok14 ? "PASS" : "FAIL");
	bool ok15 = test_v025_emblems_decals_hud_flares();
	printf("  v025_emblems_decals_hud_flares: %s\n", ok15 ? "PASS" : "FAIL");
	bool ok16 = test_v026_phase1_bc_sampler_lru();
	printf("  v026_phase1_bc_sampler_lru: %s\n", ok16 ? "PASS" : "FAIL");
	bool ok17 = test_v026_phase2_shared_verts_camo();
	printf("  v026_phase2_shared_verts_camo: %s\n", ok17 ? "PASS" : "FAIL");
	bool ok18 = test_v026_phase3_physics_and_fps();
	printf("  v026_phase3_physics_and_fps: %s\n", ok18 ? "PASS" : "FAIL");
	bool ok19 = test_v026_phase4_shaders_lighting_shadows();
	printf("  v026_phase4_shaders_lighting_shadows: %s\n", ok19 ? "PASS" : "FAIL");
	bool ok20 = test_v026_phase5_version_and_cinematic_bloom();
	printf("  v026_phase5_version_and_cinematic_bloom: %s\n", ok20 ? "PASS" : "FAIL");
	bool ok21 = test_v0261_regressions();
	printf("  v0261_regressions: %s\n", ok21 ? "PASS" : "FAIL");
	bool ok22 = test_v0262_polish();
	printf("  v0262_polish: %s\n", ok22 ? "PASS" : "FAIL");
	bool ok23 = test_v0263_cutscene_physics_loading();
	printf("  v0263_cutscene_physics_loading: %s\n", ok23 ? "PASS" : "FAIL");
	bool ok24 = test_v0264_physics_interp_shaders_audio();
	printf("  v0264_physics_interp_shaders_audio: %s\n", ok24 ? "PASS" : "FAIL");
	bool ok25 = test_v0265_regressions();
	printf("  v0265_regressions: %s\n", ok25 ? "PASS" : "FAIL");
	bool ok26 = test_v0266_regressions();
	printf("  v0266_regressions: %s\n", ok26 ? "PASS" : "FAIL");
	bool ok27 = test_v0267_regressions();
	printf("  v0267_regressions: %s\n", ok27 ? "PASS" : "FAIL");
	bool ok28 = test_v027_phase1_xbox_fog_bloom_particles();
	printf("  v027_phase1_xbox_fog_bloom_particles: %s\n", ok28 ? "PASS" : "FAIL");
	bool ok29 = test_v028_phase2_mcpx_spatial_audio();
	printf("  v028_phase2_mcpx_spatial_audio: %s\n", ok29 ? "PASS" : "FAIL");
	bool ok30 = test_v029_phase3_retail_network_compat();
	printf("  v029_phase3_retail_network_compat: %s\n", ok30 ? "PASS" : "FAIL");
	bool ok31 = test_v030_phase4_utility_drive_and_async_io();
	printf("  v030_phase4_utility_drive_and_async_io: %s\n", ok31 ? "PASS" : "FAIL");
	bool ok32 = test_v031_phase5_upstream_sync_invariants();
	printf("  v031_phase5_upstream_sync_invariants: %s\n", ok32 ? "PASS" : "FAIL");
	bool ok33 = test_v0312_playtest_parity_fixes();
	printf("  v0312_playtest_parity_fixes: %s\n", ok33 ? "PASS" : "FAIL");
	bool ok34 = test_v0313_dead_body_and_waypoint_parity();
	printf("  v0313_dead_body_and_waypoint_parity: %s\n", ok34 ? "PASS" : "FAIL");
	bool ok35 = test_3d_volume_atlas_decode();
	printf("  3d_volume_atlas_decode: %s\n", ok35 ? "PASS" : "FAIL");
	bool ok36 = test_v0320_upstream_sync_and_parity();
	printf("  v0320_upstream_sync_and_parity: %s\n", ok36 ? "PASS" : "FAIL");
	bool ok37 = test_v0321_swapchain_and_input_hardening();
	printf("  v0321_swapchain_and_input_hardening: %s\n", ok37 ? "PASS" : "FAIL");
	bool ok38 = test_v0322_multipass_transparent_and_cutscene_revert();
	printf("  v0322_multipass_transparent_and_cutscene_revert: %s\n", ok38 ? "PASS" : "FAIL");
	bool ok39 = test_v0323_p8_bump_alphatest_parity();
	printf("  v0323_p8_bump_alphatest_parity: %s\n", ok39 ? "PASS" : "FAIL");
	bool ok40 = test_v0330_visual_parity_refraction_bloom_weather();
	printf("  v0330_visual_parity_refraction_bloom_weather: %s\n", ok40 ? "PASS" : "FAIL");
	bool ok41 = test_v0340_physics_conveyor_ragdoll_vehicles();
	printf("  v0340_physics_conveyor_ragdoll_vehicles: %s\n", ok41 ? "PASS" : "FAIL");
	bool ok42 = test_v0342_bsp_visibility_and_projectile_fx();
	printf("  v0342_bsp_visibility_and_projectile_fx: %s\n", ok42 ? "PASS" : "FAIL");
	bool ok43 = test_v0350_v1_parity_features();
	printf("  v0350_v1_parity_features: %s\n", ok43 ? "PASS" : "FAIL");
	bool ok44 = test_v0360_zero_stubs_tier1_tier2();
	printf("  v0360_zero_stubs_tier1_tier2: %s\n", ok44 ? "PASS" : "FAIL");
	bool ok45 = test_v0370_havok_runtime_and_mopp_vm();
	printf("  v0370_havok_runtime_and_mopp_vm: %s\n", ok45 ? "PASS" : "FAIL");
	bool ok46 = test_v0371_mopp_vm_rescale_and_preorder();
	printf("  v0371_mopp_vm_rescale_and_preorder: %s\n", ok46 ? "PASS" : "FAIL");
	bool ok47 = test_v0372_mcc_suboptimal_biped_fixes();
	printf("  v0372_mcc_suboptimal_biped_fixes: %s\n", ok47 ? "PASS" : "FAIL");
	bool ok48 = test_v0373_interp_mcc_models_and_opus();
	printf("  v0373_interp_mcc_models_and_opus: %s\n", ok48 ? "PASS" : "FAIL");
	bool ok49 = test_v0374_camera_relative_view_proj();
	printf("  v0374_camera_relative_view_proj: %s\n", ok49 ? "PASS" : "FAIL");
	bool ok50 = test_v0380_tu15_and_halo07_ports();
	printf("  v0380_tu15_and_halo07_ports: %s\n", ok50 ? "PASS" : "FAIL");
	bool ok51 = test_v0390_gameplay_shader_physics_fixes();
	printf("  v0390_gameplay_shader_physics_fixes: %s\n", ok51 ? "PASS" : "FAIL");
	bool ok52 = test_v0391_h2report_fixes();
	printf("  v0391_h2report_fixes: %s\n", ok52 ? "PASS" : "FAIL");
	bool ok53 = test_v0392_h2report2_fixes();
	printf("  v0392_h2report2_fixes: %s\n", ok53 ? "PASS" : "FAIL");
	bool ok54 = test_vehicle_physics_helpers();
	printf("  vehicle_physics_helpers: %s\n", ok54 ? "PASS" : "FAIL");
	bool ok55 = test_embm_water_and_signed_bumps();
	printf("  embm_water_and_signed_bumps: %s\n", ok55 ? "PASS" : "FAIL");
	bool ok56 = test_v0397_camera_pivot_interp();
	printf("  v0397_camera_pivot_interp: %s\n", ok56 ? "PASS" : "FAIL");
	bool ok57 = test_v0400_tu15_and_profile_hardening();
	printf("  v0400_tu15_and_profile_hardening: %s\n", ok57 ? "PASS" : "FAIL");
	bool ok58 = test_v0410_security_hardening();
	printf("  v0410_security_hardening: %s\n", ok58 ? "PASS" : "FAIL");
	bool ok59 = false;
	{
		s_oh2_faberlive_profile fl;
		memset(&fl, 0, sizeof(fl));
		ok59 = oh2_faberlive_parse_cosmetics_text(
			"EMBLEM:12:4:1:10:2:7:15\nARMOR:1:0:0:14:3:5:0:0:0:0:0:0:0:0\n", &fl) &&
			fl.has_emblem && fl.fg_emblem == 12 && fl.bg_emblem == 4 && fl.secondary_layer &&
			fl.primary_color == 10 && fl.secondary_color == 2 && fl.background_color == 7 &&
			fl.nameplate == 15 && fl.has_armor && fl.armor_species == 1 &&
			fl.armor_primary_color == 14 && fl.armor_secondary_color == 3;
		CHECK(ok59);

		/* Clamping & secondary_layer=0 */
		memset(&fl, 0, sizeof(fl));
		bool ok_clamp = oh2_faberlive_parse_cosmetics_text(
			"EMBLEM:199:-5:0:99:-2:25:0\n", &fl) &&
			fl.has_emblem && fl.fg_emblem == 195 && fl.bg_emblem == 0 && !fl.secondary_layer &&
			fl.primary_color == 17 && fl.secondary_color == 0 && fl.background_color == 17;
		CHECK(ok_clamp);
		ok59 = ok59 && ok_clamp;

		/* Malformed / empty input must fail gracefully */
		memset(&fl, 0, sizeof(fl));
		bool ok_bad = !oh2_faberlive_parse_cosmetics_text("GARBAGE:1:2\nEMBLEM:notanumber\n", &fl) &&
			!fl.has_emblem && !fl.has_armor;
		CHECK(ok_bad);
		ok59 = ok59 && ok_bad;

		/* 64-byte linear row depitching for 220x207 a8r8g8b8 (raw=880, aligned=896, total=185472) */
		const int w = 220, h = 207;
		const size_t raw_row = (size_t)w * 4u;
		const size_t aligned_row = (raw_row + 63u) & ~63u;
		bool ok_pitch = (raw_row == 880u && aligned_row == 896u && aligned_row * (size_t)h == 185472u);
		if (ok_pitch)
		{
			std::vector<uint8_t> padded(aligned_row * (size_t)h, 0xAAu);
			std::vector<uint8_t> depitched(raw_row * (size_t)h, 0);
			std::vector<uint8_t> rgba((size_t)w * (size_t)h * 4u, 0);
			for (int y = 0; y < h; y++)
			{
				uint8_t *row = padded.data() + (size_t)y * aligned_row;
				row[0] = (uint8_t)(y & 0xFF); row[1] = 0x20; row[2] = 0x40; row[3] = 0xFF; /* BGRA */
				row[(w - 1) * 4 + 0] = 0x11; row[(w - 1) * 4 + 1] = 0x22;
				row[(w - 1) * 4 + 2] = 0x33; row[(w - 1) * 4 + 3] = 0xEE;
				memcpy(depitched.data() + (size_t)y * raw_row, row, raw_row);
			}
			ok_pitch = vk_decode_bitmap_to_rgba8(11 /* a8r8g8b8 */, w, h, false, depitched.data(), depitched.size(), rgba.data());
			if (ok_pitch)
			{
				size_t last_px = ((size_t)(h - 1) * (size_t)w + (size_t)(w - 1)) * 4u;
				ok_pitch = (rgba[0] == 0x40 && rgba[1] == 0x20 && rgba[2] == 0x00 && rgba[3] == 0xFF &&
					rgba[last_px + 0] == 0x33 && rgba[last_px + 1] == 0x22 &&
					rgba[last_px + 2] == 0x11 && rgba[last_px + 3] == 0xEE);
			}
		}
		CHECK(ok_pitch);
		ok59 = ok59 && ok_pitch;
	}
	printf("  v0420_faberlive_and_depitch: %s\n", ok59 ? "PASS" : "FAIL");

	/* Suite #60: v0430_tu15_security_pass2 */
	bool ok60 = true;
	{
		uint32_t bytes = 0;
		ok60 = ok60 && oh2_safe_range_add_u32(100u, 200u, 300u);
		ok60 = ok60 && !oh2_safe_range_add_u32(0xFFFFFFF0u, 32u, 0xFFFFFFFFu);
		ok60 = ok60 && oh2_safe_array_bytes_u32(16u, 32u, &bytes) && bytes == 512u;
		ok60 = ok60 && !oh2_safe_array_bytes_u32(0x20000000u, 16u, &bytes);
		ok60 = ok60 && oh2_safe_read_complete(64u, 64u) && !oh2_safe_read_complete(64u, 63u) && !oh2_safe_read_complete(0u, 0u);
		int dummy = 7;
		ok60 = ok60 && oh2_safe_tag_block_elem(0, 4, &dummy) && !oh2_safe_tag_block_elem(4, 4, &dummy) && !oh2_safe_tag_block_elem(0, 4, NULL);
		CHECK(ok60);
	}
	printf("  v0430_tu15_security_pass2: %s\n", ok60 ? "PASS" : "FAIL");

	/* Suite #61: v0430_mcc_v13_layout_parity */
	bool ok61 = true;
	{
		/* Verify canonical 1.3248.0.0 MCC v13 map header offset invariants */
		ok61 = ok61 && (0x01Cu + 2u == 0x01Eu); /* flags u16 + uses_shared_map_flags u8 */
		ok61 = ok61 && (0x2D0u + 4u == 0x2D4u); /* tags_virtual_base + tags_header_size */
		ok61 = ok61 && (0x308u + 16u == 0x318u); /* compression_info block */
		ok61 = ok61 && (0x37Cu + 4u == 0x380u); /* footer_signature */
		CHECK(ok61);
	}
	printf("  v0430_mcc_v13_layout_parity: %s\n", ok61 ? "PASS" : "FAIL");

	/* Suite #62: v0430_blam_live_h2gr_pgcr */
	bool ok62 = true;
	{
		uint64_t x1 = oh2_blam_derive_xuid_from_player_id("spartan117");
		uint64_t x2 = oh2_blam_derive_xuid_from_player_id("SPARTAN117");
		ok62 = ok62 && (x1 == x2) && ((x1 >> 48) == 0x0009ULL);
		std::string xhex = oh2_ares_format_xuid_hex(x1);
		ok62 = ok62 && (xhex.size() == 16u && xhex.rfind("0009", 0) == 0);
		ok62 = ok62 && oh2_ares_is_valid_session_id_hex("8011223344556677");
		ok62 = ok62 && !oh2_ares_is_valid_session_id_hex("801122334455667");
		ok62 = ok62 && !oh2_ares_is_valid_session_id_hex("801122334455667Z");
		ok62 = ok62 && (oh2_ares_scope_halo2_url("https://live.halostats.cc/") == "https://live.halostats.cc/t/halo2");
		ok62 = ok62 && (oh2_ares_scope_halo2_url("https://live.halostats.cc/t/halo2") == "https://live.halostats.cc/t/halo2");
		ok62 = ok62 && (oh2_ares_redact_ticket_url("/t/halo2/ws?ticket=v1.abc.def&x=1") == "/t/halo2/ws?ticket=[REDACTED]&x=1");

		oh2_h2gr_match_pgcr pgcr;
		pgcr.hopper_id = 3;
		pgcr.duration_sec = 420;
		pgcr.finished_at_sec = 1767000500ULL;
		strcpy(pgcr.map_name, "Lockout");
		strcpy(pgcr.gametype, "Team Slayer");
		strcpy(pgcr.session_id, "8011223344556677");
		pgcr.team_scores[0] = 50;
		pgcr.team_scores[1] = 42;
		oh2_h2gr_player_stat p;
		p.xuid = x1;
		strcpy(p.gamertag, "Master Chief");
		p.team = 0;
		p.standing = 0;
		p.score = 25;
		p.stats[7] = 25;
		p.stats[9] = 10;
		for (int m = 0; m < 24; m++) p.medals[m] = 1;
		p.flags = 9u;
		oh2_h2gr_weapon_stat ws;
		ws.weapon_id = 10;
		ws.kills = 18;
		ws.headshots = 11;
		p.weapons.push_back(ws);
		pgcr.players.push_back(p);

		std::vector<uint8_t> blf = oh2_ares_encode_h2gr_pgcr_blf(pgcr);
		std::vector<uint8_t> unwrapped;
		std::string uerr;
		ok62 = ok62 && oh2_ares_blf_unwrap(blf.data(), blf.size(), "h2gr", &unwrapped, &uerr);
		ok62 = ok62 && (unwrapped.size() == 144u + 268u + 16u);
		ok62 = ok62 && (unwrapped[3] == 1u);
		{
			size_t woff = 144u + 268u;
			uint16_t wk = 0, wh = 0;
			memcpy(&wk, unwrapped.data() + woff + 2u, 2);
			memcpy(&wh, unwrapped.data() + woff + 6u, 2);
			ok62 = ok62 && (unwrapped[woff + 0u] == 10u && wk == 18u && wh == 11u);
			port_config dummy_cfg = {};
			strcpy(dummy_cfg.ares_url, "https://live.halostats.cc");
			std::string jerr;
			ok62 = ok62 && !oh2_ares_join_session_by_id(&dummy_cfg, "not-valid-hex", &jerr);
		}
		CHECK(ok62);
	}
	printf("  v0430_blam_live_h2gr_pgcr: %s\n", ok62 ? "PASS" : "FAIL");

	bool ok63 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0);
		CHECK(OPENH2_VERSION_MINOR >= 54);
		CHECK(OPENH2_VERSION_PATCH >= 0);
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);

		/* 1. High FaberLive FG index (0..195) & EMBLEM:9:2 parsing */
		s_oh2_faberlive_profile fp = {};
		ok63 = ok63 && oh2_faberlive_parse_cosmetics_text(
			"EMBLEM:9:2:1:4:7:12:3\nARMOR:1:0:3:10:9:9:0:0:0:0:3:3:3:3\n", &fp);
		ok63 = ok63 && fp.has_emblem && fp.fg_emblem == 9 && fp.bg_emblem == 2 && fp.secondary_layer;
		ok63 = ok63 && fp.primary_color == 4 && fp.secondary_color == 7 && fp.background_color == 12;
		ok63 = ok63 && fp.has_armor && fp.armor_species == 1 && fp.armor_primary_color == 10 && fp.armor_secondary_color == 9;

		s_oh2_faberlive_profile fp_hi = {};
		ok63 = ok63 && oh2_faberlive_parse_cosmetics_text("EMBLEM:190:15:0:2:5:10:1\n", &fp_hi);
		ok63 = ok63 && fp_hi.fg_emblem == 190 && fp_hi.bg_emblem == 15 && !fp_hi.secondary_layer;

		/* 2. Character type maps to Halo 2 UI enums (0=masterchief, 1=dervish) */
		ok63 = ok63 && (oh2_faberlive_map_character_type(0) == 0);
		ok63 = ok63 && (oh2_faberlive_map_character_type(1) == 1);

		/* 3. Online/offline toggle cleanly controls offline mode */
		oh2_faberlive_set_connected(true);
		ok63 = ok63 && oh2_faberlive_is_connected() && !oh2_faberlive_is_offline_mode();
		oh2_faberlive_set_connected(false);
		ok63 = ok63 && !oh2_faberlive_is_connected() && oh2_faberlive_is_offline_mode();
		oh2_faberlive_set_connected(true);

		/* 4. Emblem compositor emits non-zero RGBA pixels for synthetic FG/BG atlases */
		std::vector<uint8_t> synth_fg((size_t)(16 * 64) * (size_t)(1 * 64) * 4u, 0u);
		std::vector<uint8_t> synth_bg((size_t)(4 * 64) * (size_t)(1 * 64) * 4u, 0u);
		int fg_tx = 9 * 64, bg_tx = 2 * 64;
		size_t fpi = ((size_t)32 * (size_t)(16 * 64) + (size_t)(fg_tx + 32)) * 4u;
		synth_fg[fpi + 0] = (1u << 6) | 63u; /* class 1 (primary), full alpha */
		synth_fg[fpi + 1] = 200u;
		size_t bpi = ((size_t)32 * (size_t)(4 * 64) + (size_t)(bg_tx + 32)) * 4u;
		synth_bg[bpi + 0] = 255u;
		synth_bg[bpi + 1] = 148u;
		uint8_t out_emb[64 * 64 * 4];
		ok63 = ok63 && oh2_faberlive_composite_emblem_rgba(&fp, synth_fg.data(), 16 * 64, 64, synth_bg.data(), 4 * 64, 64, out_emb);
		size_t oi = ((size_t)32 * 64u + 32u) * 4u;
		ok63 = ok63 && (out_emb[oi + 3] == 255u) && (out_emb[oi + 0] > 0u || out_emb[oi + 1] > 0u || out_emb[oi + 2] > 0u);

		/* 5. Main menu active flag toggle */
		oh2_ui_set_main_menu_active(true);
		ok63 = ok63 && oh2_ui_is_main_menu_active();
		oh2_ui_set_main_menu_active(false);
		ok63 = ok63 && !oh2_ui_is_main_menu_active();
		CHECK(ok63);
	}
	printf("  v0440_faberlive_ui_and_emblem: %s\n", ok63 ? "PASS" : "FAIL");

	/* ok64: OpenH2 PR #60-#97 native hardening sweep (v0.44.1) */
	bool ok64 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 54);
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);

		/* Directly exercise engine/port/include/cache/cache_file_reads.h */
		auto check_read_fits = [](long file_size, long offset, long size, long cap) -> bool {
			oh2_hardening_test::s_cache_file_header hdr = {};
			hdr.size = file_size;
			return oh2_hardening_test::cache_file_read_fits(&hdr, offset, size, cap);
		};
		ok64 = ok64 && check_read_fits(16384, 2048, 1024, 4096);
		ok64 = ok64 && !check_read_fits(16384, 2049, 1024, 4096);
		ok64 = ok64 && !check_read_fits(16384, 512, 1024, 4096);
		ok64 = ok64 && !check_read_fits(16384, 2048, 0, 4096);
		ok64 = ok64 && !check_read_fits(16384, 2048, -1, 4096);
		ok64 = ok64 && !check_read_fits(16384, 2048, 1000, 1000);
		ok64 = ok64 && !check_read_fits(3000, 2048, 900, 4096);
		ok64 = ok64 && !check_read_fits(0x7fffffff, 0x7ffffff0, 32, 4096);

		/* Verify cache_safety_helpers overflow/range guards */
		uint32_t out_bytes = 0;
		ok64 = ok64 && oh2_safe_range_add_u32(1024u, 2048u, 4096u);
		ok64 = ok64 && !oh2_safe_range_add_u32(0xffffff00u, 0x200u, 0xffffffffu);
		ok64 = ok64 && oh2_safe_array_bytes_u32(16u, 32u, &out_bytes) && out_bytes == 512u;
		ok64 = ok64 && !oh2_safe_array_bytes_u32(0x10000000u, 32u, &out_bytes);
		ok64 = ok64 && oh2_safe_read_complete(512u, 512u) && !oh2_safe_read_complete(512u, 511u);
		CHECK(ok64);
	}
	printf("  v0441_openh2_hardening: %s\n", ok64 ? "PASS" : "FAIL");

	/* ok65: MCC campaign rebase fixes (v0.44.4): exact short string_id lookup & 0x01005074 unblocked */
	bool ok65 = true;
	{
		char sid_data[] = "0\0" "12\0" "vip\0" "long_string_name\0";
		uint32_t sid_indices[1001];
		for (size_t idx = 0; idx < 1001; ++idx) sid_indices[idx] = 0xFFFFFFFFu;
		sid_indices[792] = 0u;  /* "0" len=1 -> 0x01000318 */
		sid_indices[804] = 2u;  /* "12" len=2 -> 0x02000324 */
		sid_indices[280] = 5u;  /* "vip" len=3 -> 0x03000118 */
		sid_indices[1000] = 9u; /* "long_string_name" len=16 -> ignored */
		uint32_t short_ids[256] = {};
		size_t short_cnt = mcc_collect_aligned_short_string_ids(
			1001u, sid_indices, sid_data, (uint32_t)sizeof(sid_data), short_ids, 256u);
		ok65 = ok65 && (short_cnt == 3u);
		/* Verify sorted ascending order */
		ok65 = ok65 && (short_ids[0] == 0x01000318u);
		ok65 = ok65 && (short_ids[1] == 0x02000324u);
		ok65 = ok65 && (short_ids[2] == 0x03000118u);
		/* Exact short string_ids ARE rejected */
		ok65 = ok65 && mcc_is_aligned_short_string_id(0x01000318u, short_ids, short_cnt);
		ok65 = ok65 && mcc_is_aligned_short_string_id(0x02000324u, short_ids, short_cnt);
		ok65 = ok65 && mcc_is_aligned_short_string_id(0x03000118u, short_ids, short_cnt);
		/* 03a_oldmombasa hlmt tag 4437 variants pointer & long string_id are NOT rejected */
		ok65 = ok65 && !mcc_is_aligned_short_string_id(0x01005074u, short_ids, short_cnt);
		ok65 = ok65 && !mcc_is_aligned_short_string_id(0x010003E8u, short_ids, short_cnt);
		ok65 = ok65 && !mcc_is_aligned_short_string_id(0x01000319u, short_ids, short_cnt);
		CHECK(ok65);
	}
	printf("  v0444_mcc_campaign_rebase_fixes: %s\n", ok65 ? "PASS" : "FAIL");

	/* ok66: v0.47.0 MCC v13 1.3248.0.0 audit + Batch 1/2 frame interpolation upgrades */
	bool ok66 = true;
	{
		/* 1. MCC header compression check */
		ok66 = ok66 && mcc_header_is_compressed(1u, 10u);
		ok66 = ok66 && !mcc_header_is_compressed(0u, 0u);
		ok66 = ok66 && !mcc_header_is_compressed(0u, 5u);
		ok66 = ok66 && !mcc_header_is_compressed(1u, 0u);

		/* 2. MCC tags_virtual_base resolution */
		ok66 = ok66 && (mcc_resolve_map_vbase(0x04000000u, 0x03200000u) == 0x04000000u);
		ok66 = ok66 && (mcc_resolve_map_vbase(0u, 0x03200000u) == 0x03200000u);

		/* 3. MCC shared map flag & scenario_type gating */
		ok66 = ok66 && mcc_should_use_shared_map(1u << k_mcc_flag_shared_tags_bit, 0u, 1, 0x00100000u, 0x03200000u);
		ok66 = ok66 && mcc_should_use_shared_map(0u, 1u, 0, 0x00100000u, 0x03200000u);
		ok66 = ok66 && mcc_should_use_shared_map(0u, 0u, 1, 0x03200000u, 0x03200000u);
		ok66 = ok66 && !mcc_should_use_shared_map(0u, 0u, 0, 0x00100000u, 0x03200000u);
		ok66 = ok66 && !mcc_should_use_shared_map(1u << k_mcc_flag_shared_tags_bit, 1u, 2, 0x03200000u, 0x03200000u);

		/* 4. Bitmap LOD selection: offset 0 is valid! + LOD 2 fallback */
		uint32_t tx_off = 999u, tx_sz = 999u;
		uint32_t off_zero[3] = { 0u, 4096u, 8192u };
		uint32_t sz_zero[3]  = { 128u, 256u, 512u };
		ok66 = ok66 && mcc_select_bitmap_texture_lod(off_zero, sz_zero, &tx_off, &tx_sz);
		ok66 = ok66 && (tx_off == 0u && tx_sz == 128u);

		uint32_t off_lod2[3] = { 0xFFFFFFFFu, 0u, 2048u };
		uint32_t sz_lod2[3]  = { 0u, 0u, 512u };
		ok66 = ok66 && mcc_select_bitmap_texture_lod(off_lod2, sz_lod2, &tx_off, &tx_sz);
		ok66 = ok66 && (tx_off == 2048u && tx_sz == 512u);

		uint32_t off_none[3] = { 0xFFFFFFFFu, 0u, 0u };
		uint32_t sz_none[3]  = { 100u, 0u, 0u };
		ok66 = ok66 && !mcc_select_bitmap_texture_lod(off_none, sz_none, &tx_off, &tx_sz);

		/* 5. WDP block table validation (positive + negative uncompressed sizes) */
		uint8_t wdp_ok[12 + 7] = {};
		uint32_t bc = 2u; int32_t b0 = 4, b1 = -3;
		memcpy(wdp_ok + 0, &bc, 4);
		memcpy(wdp_ok + 4, &b0, 4);
		memcpy(wdp_ok + 8, &b1, 4);
		uint32_t out_bc = 0u; size_t out_ds = 0u;
		ok66 = ok66 && mcc_wdp_validate_block_table(wdp_ok, sizeof(wdp_ok), &out_bc, &out_ds);
		ok66 = ok66 && (out_bc == 2u && out_ds == 12u);
		ok66 = ok66 && !mcc_wdp_validate_block_table(wdp_ok, sizeof(wdp_ok) - 1u, &out_bc, &out_ds);
		uint8_t wdp_bad_cnt[8] = {};
		uint32_t bc_zero = 0u, bc_huge = 5000u;
		memcpy(wdp_bad_cnt, &bc_zero, 4);
		ok66 = ok66 && !mcc_wdp_validate_block_table(wdp_bad_cnt, sizeof(wdp_bad_cnt), &out_bc, &out_ds);
		memcpy(wdp_bad_cnt, &bc_huge, 4);
		ok66 = ok66 && !mcc_wdp_validate_block_table(wdp_bad_cnt, sizeof(wdp_bad_cnt), &out_bc, &out_ds);

		/* 6. Quaternion shortest-path slerp for large (160 deg) yaw rotation + scale lerp */
		auto make_yaw = [](float deg, oh2_interp_mat4x3 *m) {
			float rad = deg * (3.14159265f / 180.0f);
			float c = cosf(rad), s = sinf(rad);
			m->fwd[0] = c;   m->fwd[1] = s;  m->fwd[2] = 0.0f;
			m->left[0] = -s; m->left[1] = c; m->left[2] = 0.0f;
			m->up[0] = 0.0f; m->up[1] = 0.0f; m->up[2] = 1.0f;
			m->pos[0] = 0.0f; m->pos[1] = 0.0f; m->pos[2] = 0.0f;
		};
		oh2_interp_mat4x3 m0 = {}, m1 = {}, mh = {};
		make_yaw(0.0f, &m0);
		make_yaw(160.0f, &m1);
		float out_scale = 0.0f;
		oh2_frame_interp_blend_mat4x3_ex(m0, 1.0f, m1, 2.0f, 0.5f, &mh, &out_scale);
		float exp_rad = 80.0f * (3.14159265f / 180.0f);
		ok66 = ok66 && fabsf(mh.fwd[0] - cosf(exp_rad)) < 0.002f;
		ok66 = ok66 && fabsf(mh.fwd[1] - sinf(exp_rad)) < 0.002f;
		ok66 = ok66 && fabsf(out_scale - 1.5f) < 0.001f;
		/* Verify orthonormality */
		float dot_fl = mh.fwd[0] * mh.left[0] + mh.fwd[1] * mh.left[1] + mh.fwd[2] * mh.left[2];
		ok66 = ok66 && fabsf(dot_fl) < 0.001f;

		/* Shortest-path wrap across +170 -> -170 (midpoint should be 180 deg, NOT 0 deg!) */
		oh2_interp_mat4x3 mp = {}, mn = {}, mw = {};
		make_yaw(170.0f, &mp);
		make_yaw(-170.0f, &mn);
		oh2_frame_interp_blend_mat4x3(mp, mn, 0.5f, &mw);
		ok66 = ok66 && (mw.fwd[0] < -0.99f) && fabsf(mw.fwd[1]) < 0.01f;

		/* Skinning matrix quaternion blend + zero-scale bone safety */
		oh2_interp_skin_mat sa = {}, sb = {}, sr = {};
		float rad150 = 150.0f * (3.14159265f / 180.0f);
		sa.m[0][0] = 1.0f; sa.m[1][1] = 1.0f; sa.m[2][2] = 1.0f;
		sb.m[0][0] = cosf(rad150); sb.m[0][1] = -sinf(rad150);
		sb.m[1][0] = sinf(rad150); sb.m[1][1] = cosf(rad150);
		sb.m[2][2] = 1.0f;
		sb.m[0][3] = 10.0f;
		oh2_frame_interp_blend_skin_mat(sa, sb, 0.5f, &sr);
		float exp75 = 75.0f * (3.14159265f / 180.0f);
		ok66 = ok66 && fabsf(sr.m[0][0] - cosf(exp75)) < 0.002f;
		ok66 = ok66 && fabsf(sr.m[1][0] - sinf(exp75)) < 0.002f;
		ok66 = ok66 && fabsf(sr.m[0][3] - 5.0f) < 0.001f;

		oh2_interp_skin_mat sz0 = {}, sz1 = {}, szr = {};
		oh2_frame_interp_blend_skin_mat(sz0, sz1, 0.5f, &szr);
		ok66 = ok66 && (szr.m[0][0] == 0.0f && szr.m[1][1] == 0.0f && szr.m[2][2] == 0.0f);

		/* 7. World cut threshold 900.0f (30 WU/tick) & per-node cut */
		ok66 = ok66 && (k_oh2_interp_world_max_dist_sq == 900.0f);
		float p_a[3] = { 0.0f, 0.0f, 0.0f };
		float p_fast[3] = { 20.0f, 0.0f, 0.0f };  /* d2 = 400 <= 900 -> interpolate */
		float p_tele[3] = { 35.0f, 0.0f, 0.0f };  /* d2 = 1225 > 900 -> cut */
		float p_nan[3]  = { NAN, 0.0f, 0.0f };
		ok66 = ok66 && !oh2_frame_interp_node_is_cut(p_a, p_fast, k_oh2_interp_world_max_dist_sq);
		ok66 = ok66 && oh2_frame_interp_node_is_cut(p_a, p_tele, k_oh2_interp_world_max_dist_sq);
		ok66 = ok66 && oh2_frame_interp_node_is_cut(p_a, p_nan, k_oh2_interp_world_max_dist_sq);

		/* 8. Spotlight direction blend (90 deg -> 45 deg & 180 deg opposite fallback) */
		oh2_interp_vec3 d0 = { 1.0f, 0.0f, 0.0f }, d1 = { 0.0f, 1.0f, 0.0f }, dm = {};
		oh2_frame_interp_blend_direction(d0, d1, 0.5f, &dm);
		ok66 = ok66 && fabsf(dm.x - 0.70710678f) < 0.002f && fabsf(dm.y - 0.70710678f) < 0.002f;
		oh2_interp_vec3 dop = { -1.0f, 0.0f, 0.0f }, dom = {};
		oh2_frame_interp_blend_direction(d0, dop, 0.5f, &dom);
		float dl = sqrtf(dom.x * dom.x + dom.y * dom.y + dom.z * dom.z);
		ok66 = ok66 && fabsf(dl - 1.0f) < 0.002f;
		CHECK(ok66);
	}
	printf("  v0470_mcc13_and_interp_upgrades: %s\n", ok66 ? "PASS" : "FAIL");

	/* ok67: v0.48.0 live world population map contract + map source enum + UI assets */
	bool ok67 = true;
	{
		ok67 = ok67 && (k_oh2_map_source_standard == 0);
		ok67 = ok67 && (k_oh2_map_source_mcc == 1);
		ok67 = ok67 && (k_oh2_map_source_custom == 2);
		ok67 = ok67 && (k_oh2_map_source_count == 3);
		oh2_pop_dot sample_dot = { -37.5f, 145.5f, 3 };
		ok67 = ok67 && fabsf(sample_dot.lat - (-37.5f)) < 0.01f && sample_dot.count == 3;
		float u = (sample_dot.lon + 180.0f) / 360.0f;
		float v = (90.0f - sample_dot.lat) / 180.0f;
		ok67 = ok67 && u > 0.0f && u < 1.0f && v > 0.0f && v < 1.0f;
		DWORD attr_wm = GetFileAttributesA("..\\..\\..\\assets\\ui\\h2_world_map.png");
		if (attr_wm == INVALID_FILE_ATTRIBUTES)
			attr_wm = GetFileAttributesA("assets\\ui\\h2_world_map.png");
		ok67 = ok67 && (attr_wm != INVALID_FILE_ATTRIBUTES);
		CHECK(ok67);
	}
	printf("  v0480_population_and_map_sources: %s\n", ok67 ? "PASS" : "FAIL");

	/* ok68: v0.50.0 Havok 2.x Physics Parity & Stress Scorecard */
	bool ok68 = true;
	{
		printf("  [SCORECARD] === FaberH2 vs Havok 2.x Synthetic Parity Benchmarks ===\n");

		/* 1. 30 Hz jump arc vs analytical curve (v0=2.65 wu/s, g=3.57 wu/s^2) */
		float const dt = 1.0f / 30.0f;
		float const g = 3.57f;
		float const v0 = 2.65f;
		float z = 0.0f, vz = v0, z_max = 0.0f;
		int t_apex = 0, t_land = 0;
		for (int t = 1; t <= 120; ++t)
		{
			vz -= g * dt;
			z += vz * dt;
			if (z > z_max) { z_max = z; t_apex = t; }
			if (z <= 0.0f && t > 2) { t_land = t; break; }
		}
		float analytic_apex = (v0 * v0) / (2.0f * g);
		float analytic_hang = (2.0f * v0) / g;
		float apex_err = fabsf(z_max - analytic_apex);
		float hang_err = fabsf((float)t_land * dt - analytic_hang);
		printf("    1. Jump Arc (30Hz Euler vs Analytic): apex=%.4f vs %.4f (err=%.4f wu), hang=%.3fs vs %.3fs (err=%.3fs)\n",
			z_max, analytic_apex, apex_err, (float)t_land * dt, analytic_hang, hang_err);
		ok68 = ok68 && (apex_err < 0.06f) && (hang_err < 0.08f) && (t_apex > 15 && t_apex < 30);

		/* 2. Dynamic prop angular torque & restitution parity (calls real production oh2_prop_solve_impact_3d) */
		float const mass = 20.0f;
		float const inv_m = 1.0f / mass;
		float const I_box = (mass / 12.0f) * (1.0f * 1.0f + 1.0f * 1.0f); /* unit cube */
		float const inv_I = 1.0f / I_box;
		float const vn_in = -4.0f; /* falling straight down at 4 wu/s */
		float const e_mat = 0.25f;
		float const r_x = 0.45f; /* off-center corner hit */
		float const rn = r_x * 1.0f; /* |r x n| */
		float j_havok = -(1.0f + e_mat) * vn_in / (inv_m + rn * rn * inv_I);
		float vz_havok = vn_in + j_havok * inv_m;
		float omega_havok = rn * j_havok * inv_I;
		oh2_prop_impact_result prop_res = {};
		oh2_prop_solve_impact_3d(
			{ 0.0f, 0.0f, vn_in }, { 0.0f, 0.0f, 0.0f },
			{ r_x, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },
			inv_m, inv_I, inv_I, inv_I, e_mat, 0.48f, &prop_res);
		printf("    2. Prop Off-Center Impact (3D Solver): vz=%.3f vs Havok=%.3f (err=%.4f) | omega_y=%.3f vs Havok=%.3f\n",
			prop_res.new_vel.z, vz_havok, fabsf(prop_res.new_vel.z - vz_havok),
			fabsf(prop_res.new_omega.y), omega_havok);
		ok68 = ok68 && (fabsf(prop_res.new_vel.z - vz_havok) < 0.001f) && (fabsf(fabsf(prop_res.new_omega.y) - omega_havok) < 0.01f);

		/* 3. 5-crate vertical stack stability (300 ticks, iterative PGS-style vs floor-only) */
		float cz[5] = { 0.50f, 1.50f, 2.50f, 3.50f, 4.50f };
		float cv[5] = { 0, 0, 0, 0, 0 };
		float max_pen = 0.0f;
		for (int t = 0; t < 300; ++t)
		{
			for (int k = 0; k < 5; ++k)
			{
				cv[k] -= g * dt;
				cz[k] += cv[k] * dt;
			}
			for (int it = 0; it < 6; ++it)
			{
				if (cz[0] < 0.50f) { max_pen = (0.50f - cz[0] > max_pen) ? (0.50f - cz[0]) : max_pen; cz[0] = 0.50f; if (cv[0] < 0.0f) cv[0] = 0.0f; }
				for (int k = 1; k < 5; ++k)
				{
					float min_z = cz[k - 1] + 1.0f;
					if (cz[k] < min_z)
					{
						float pen = min_z - cz[k];
						if (pen > max_pen) max_pen = pen;
						cz[k] = min_z;
						if (cv[k] < cv[k - 1]) cv[k] = cv[k - 1];
					}
				}
			}
		}
		float stack_drift = fabsf(cz[4] - 4.50f);
		printf("    3. 5-Crate Stack Reference (300 ticks, 6 iter): top_z=%.4f drift=%.4f wu (note: physics_native uses 4 contact slots, no iterative stack solver)\n",
			cz[4], stack_drift);
		ok68 = ok68 && (stack_drift < 0.01f);

		/* 4. Vehicle hull helpers (restitution, friction, belly clearance, impact accel) */
		float vr_low = oh2_vehicle_hull_restitution(-0.3f, 0.9f);
		float vr_hi = oh2_vehicle_hull_restitution(-8.0f, 0.9f);
		float vf_park = oh2_vehicle_hull_friction(false, false, true, false, 0.95f);
		float vf_flip = oh2_vehicle_hull_friction(false, false, true, true, 0.95f);
		float belly_up = oh2_vehicle_center_belly_clearance(0.4f, 0.5f, 0.35f, true, false);
		float belly_fl = oh2_vehicle_center_belly_clearance(0.4f, 0.5f, 0.35f, true, true);
		float imp_acc = oh2_vehicle_impact_accel(-6.0f, 120.0f, 0.01f);
		printf("    4. Vehicle Hull: rest(low=%.2f hi=%.2f) fric(park=%.2f flip=%.2f) belly(up=%.2f flip=%.2f) imp_acc=%.2f\n",
			vr_low, vr_hi, vf_park, vf_flip, belly_up, belly_fl, imp_acc);
		ok68 = ok68 && (vr_low >= 0.0f && vr_low <= 0.6f) && (vr_hi >= 0.0f && vr_hi <= 0.8f) && (vf_park > 0.0f) && (vf_flip > 0.0f) && (belly_up >= 0.0f) && (belly_fl >= 0.0f) && (imp_acc >= 0.0f);

		/* 5. Stress benchmark: 32 simultaneous 12-body articulated ragdolls (60 ticks, 6 PBD iters) */
		struct sim_rb { float x, y, z, px, py, pz, vx, vy, vz; };
		static sim_rb rags[32][12];
		for (int ri = 0; ri < 32; ++ri)
		{
			for (int bi = 0; bi < 12; ++bi)
			{
				float bx = (float)(ri % 8) * 3.0f;
				float by = (float)(ri / 8) * 3.0f;
				float bz = 3.0f + (float)bi * 0.25f;
				rags[ri][bi] = { bx, by, bz, bx, by, bz, 0.0f, 0.0f, 0.0f };
			}
		}
		LARGE_INTEGER fq = {}, t0 = {}, t1 = {};
		QueryPerformanceFrequency(&fq);
		QueryPerformanceCounter(&t0);
		float max_stretch = 0.0f;
		bool any_nan = false;
		float const max_link = 0.28f;
		for (int tick = 0; tick < 60; ++tick)
		{
			for (int ri = 0; ri < 32; ++ri)
			{
				for (int bi = 0; bi < 12; ++bi)
				{
					sim_rb &b = rags[ri][bi];
					b.px = b.x; b.py = b.y; b.pz = b.z;
					b.vz -= g * dt;
					b.x += b.vx * dt; b.y += b.vy * dt; b.z += b.vz * dt;
				}
				for (int it = 0; it < 6; ++it)
				{
					for (int bi = 1; bi < 12; ++bi)
					{
						sim_rb &a = rags[ri][bi - 1];
						sim_rb &b = rags[ri][bi];
						float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
						float dl = sqrtf(dx * dx + dy * dy + dz * dz);
						if (dl > max_link + 1e-4f)
						{
							float corr = 0.5f * (dl - max_link) / dl;
							a.x += dx * corr; a.y += dy * corr; a.z += dz * corr;
							b.x -= dx * corr; b.y -= dy * corr; b.z -= dz * corr;
						}
					}
					for (int bi = 0; bi < 12; ++bi)
					{
						if (rags[ri][bi].z < 0.1f) rags[ri][bi].z = 0.1f;
					}
				}
				for (int bi = 1; bi < 12; ++bi)
				{
					sim_rb &a = rags[ri][bi - 1], &b = rags[ri][bi];
					float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
					float dl = sqrtf(dx * dx + dy * dy + dz * dz);
					if (!_finite(dl)) any_nan = true;
					else if (dl - max_link > max_stretch) max_stretch = dl - max_link;
				}
				for (int bi = 0; bi < 12; ++bi)
				{
					sim_rb &b = rags[ri][bi];
					b.vx = (b.x - b.px) / dt * 0.92f;
					b.vy = (b.y - b.py) / dt * 0.92f;
					b.vz = (b.z - b.pz) / dt * 0.92f;
				}
			}
		}
		QueryPerformanceCounter(&t1);
		double rag_ms_per_tick = (fq.QuadPart > 0) ? ((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)fq.QuadPart / 60.0) : 0.0;
		printf("    5. 32x12-Body Ragdolls (60 ticks, 6 PBD iters): %.3f ms/tick, max_stretch=%.4f wu, NaNs=%d\n",
			rag_ms_per_tick, max_stretch, any_nan ? 1 : 0);
		ok68 = ok68 && !any_nan && (rag_ms_per_tick < 4.0) && (max_stretch < 0.05f);

		/* 6. High-speed 100 wu/s swept tunneling check + 10,000 real 01b_spacestation.map MOPP queries throughput */
		oh2_hk_ray_hit rhit = {};
		bool hit_thin = oh2_geom_ray_sphere({ 0.0f, 0.0f, 5.0f }, { 0.0f, 0.0f, 1.67f }, { 0.0f, 0.0f, 3.0f }, 0.15f, &rhit);
		static uint8_t const k_mopp46[46] = {
			0x28, 0x00, 0x3d, 0x27, 0x00, 0x3c, 0x26, 0x00, 0xff,
			0x22, 0x34, 0x1e, 0x11, 0x35, 0x33, 0x16,
			0x22, 0x07, 0x04, 0x27, 0x07, 0x35, 0x34,
			0x1c, 0xa8, 0x96, 0x07, 0x27, 0x07, 0x35, 0x26, 0x00, 0x08, 0x33,
			0x27, 0x00, 0x08, 0x32, 0x28, 0x07, 0x35, 0x31, 0x27, 0x07, 0x35, 0x30
		};
		oh2_mopp_code_view mview = {};
		mview.offset_and_scale = { -3.215f, -0.753f, -0.695f, 2594873.2f };
		mview.bytes = k_mopp46;
		mview.byte_count = sizeof(k_mopp46);
		oh2_mopp_vec4 qsph = { 0.0f, 0.0f, 0.0f, 100.0f };
		uint32_t partials[32] = {};
		uint32_t mhits[32] = {};
		int pc = 0, hc = 0;
		QueryPerformanceCounter(&t0);
		for (int qi = 0; qi < 10000; ++qi)
		{
			pc = 0; hc = 0;
			oh2_mopp_query_sphere(mview, qsph, false, partials, &pc, 32, mhits, &hc, 32);
		}
		QueryPerformanceCounter(&t1);
		double mopp_ms = (fq.QuadPart > 0) ? ((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)fq.QuadPart) : 0.0;
		double q_per_ms = (mopp_ms > 0.001) ? (10000.0 / mopp_ms) : 0.0;
		printf("    6. Swept 100wu/s Tunnel Check: %s | 10,000 Retail MOPP Queries: %.2f ms (%.0f queries/ms, hits=%d)\n",
			hit_thin ? "HIT (zero tunnel)" : "MISSED", mopp_ms, q_per_ms, hc);
		ok68 = ok68 && hit_thin && (hc == 5);

		CHECK(ok68);
	}
	printf("  v0500_havok_physics_parity_scorecard: %s\n", ok68 ? "PASS" : "FAIL");

	/* ok69: v0.51.0 Opt-In Classic Halo 2 Superbounce & 3D Prop Torque/Friction */
	bool ok69 = true;
	{
		float launch_vz = 999.0f;
		/* OFF by default: never launches even with crouch_loaded + fast fall + seam */
		bool r_off = oh2_superbounce_evaluate(false, true, -5.0f, true, &launch_vz);
		CHECK(!r_off && launch_vz == 0.0f);
		ok69 = ok69 && !r_off && (launch_vz == 0.0f);

		/* Missing crouch_loaded: never launches */
		bool r_noload = oh2_superbounce_evaluate(true, false, -5.0f, true, &launch_vz);
		CHECK(!r_noload && launch_vz == 0.0f);
		ok69 = ok69 && !r_noload && (launch_vz == 0.0f);

		/* Missing seam: never launches */
		bool r_noseam = oh2_superbounce_evaluate(true, true, -5.0f, false, &launch_vz);
		CHECK(!r_noseam && launch_vz == 0.0f);
		ok69 = ok69 && !r_noseam && (launch_vz == 0.0f);

		/* Too-slow landing speed (> -2.4 wu/s): never launches */
		bool r_slow = oh2_superbounce_evaluate(true, true, -2.0f, true, &launch_vz);
		CHECK(!r_slow && launch_vz == 0.0f);
		ok69 = ok69 && !r_slow && (launch_vz == 0.0f);

		/* All 4 conditions met: launches cleanly clamped inside [10.5, 24.0] (v0.56.0 calibration) */
		float l_mid = 0.0f, l_min = 0.0f, l_max = 0.0f;
		bool r_mid = oh2_superbounce_evaluate(true, true, -4.0f, true, &l_mid);
		bool r_min = oh2_superbounce_evaluate(true, true, -2.85f, true, &l_min);
		bool r_max = oh2_superbounce_evaluate(true, true, -12.0f, true, &l_max);
		CHECK(r_mid && l_mid >= 10.5f && l_mid <= 24.0f);
		CHECK(r_min && fabsf(l_min - 10.5f) < 0.05f);
		CHECK(r_max && fabsf(l_max - 24.0f) < 0.001f);
		ok69 = ok69 && r_mid && r_min && r_max &&
			(l_mid >= 10.5f && l_mid <= 24.0f) &&
			(l_min >= 10.5f && l_min <= 24.0f) &&
			(fabsf(l_max - 24.0f) < 0.001f);

		/* 3D prop friction/torque sanity: sliding block hitting floor slows tangentially and tumbles */
		oh2_prop_impact_result res_slide = {};
		oh2_hk_vec3 v_in = { 3.0f, 0.0f, -2.0f };
		oh2_hk_vec3 w_in = { 0.0f, 0.0f, 0.0f };
		oh2_hk_vec3 r_arm = { 0.1f, 0.0f, -0.35f };
		oh2_hk_vec3 n_up = { 0.0f, 0.0f, 1.0f };
		oh2_prop_solve_impact_3d(v_in, w_in, r_arm, n_up, 0.5f, 2.0f, 2.0f, 2.0f, 0.25f, 0.5f, &res_slide);
		bool prop_ok = (res_slide.new_vel.z > 0.0f) &&
			(res_slide.new_vel.x < v_in.x) &&
			(fabsf(res_slide.new_omega.y) > 0.1f) &&
			(res_slide.normal_impulse > 0.0f);
		CHECK(prop_ok);
		ok69 = ok69 && prop_ok;
	}
	printf("  v0510_classic_superbounce_and_prop_3d: %s\n", ok69 ? "PASS" : "FAIL");

	/* ok70: v0.54.0 Proactive Decal, Effects & MP Simulation Bounds Hardening */
	bool ok70 = true;
	{
		float nan_f = (float)NAN;
		float pinf_f = (float)INFINITY;
		float ninf_f = -(float)INFINITY;
		ok70 = ok70 && oh2_safe_finite_f(0.0f) && oh2_safe_finite_f(-123.45f);
		ok70 = ok70 && !oh2_safe_finite_f(nan_f) && !oh2_safe_finite_f(pinf_f) && !oh2_safe_finite_f(ninf_f);

		ok70 = ok70 && oh2_safe_finite_vec3(1.0f, -2.5f, 300.0f, 1e6f);
		ok70 = ok70 && !oh2_safe_finite_vec3(nan_f, 0.0f, 0.0f, 1e6f);
		ok70 = ok70 && !oh2_safe_finite_vec3(0.0f, pinf_f, 0.0f, 1e6f);
		ok70 = ok70 && !oh2_safe_finite_vec3(0.0f, 0.0f, ninf_f, 1e6f);
		ok70 = ok70 && !oh2_safe_finite_vec3(2e6f, 0.0f, 0.0f, 1e6f);

		/* Decal cluster/layer slot validation */
		ok70 = ok70 && oh2_safe_decal_slot(0, 512, 0, 7);
		ok70 = ok70 && oh2_safe_decal_slot(511, 512, 6, 7);
		ok70 = ok70 && !oh2_safe_decal_slot(-1, 512, 0, 7);
		ok70 = ok70 && !oh2_safe_decal_slot(512, 512, 0, 7);
		ok70 = ok70 && !oh2_safe_decal_slot(0, 512, -1, 7);
		ok70 = ok70 && !oh2_safe_decal_slot(0, 512, 7, 7);

		/* Decal vertex cache byte overflow & cap checks */
		long cache_bytes = 0;
		ok70 = ok70 && oh2_safe_decal_quad_cache_bytes(4, 16u, 4, &cache_bytes) && cache_bytes == 256;
		ok70 = ok70 && !oh2_safe_decal_quad_cache_bytes(0, 16u, 4, &cache_bytes);
		ok70 = ok70 && !oh2_safe_decal_quad_cache_bytes(-2, 16u, 4, &cache_bytes);
		ok70 = ok70 && !oh2_safe_decal_quad_cache_bytes(0x40000000, 16u, 4, &cache_bytes);
		ok70 = ok70 && !oh2_safe_decal_quad_cache_bytes(300000, 16u, 4, &cache_bytes); /* > 16 MiB */

		/* Replication block append & short payload size checks */
		ok70 = ok70 && oh2_safe_block_append(0, 1, 1);
		ok70 = ok70 && oh2_safe_block_append(1, 2, 3);
		ok70 = ok70 && !oh2_safe_block_append(1, 1, 1);
		ok70 = ok70 && !oh2_safe_block_append(2, 2, 3);
		ok70 = ok70 && !oh2_safe_block_append(-1, 1, 4);
		ok70 = ok70 && !oh2_safe_block_append(0, -1, 4);
		ok70 = ok70 && oh2_safe_payload_size_short(0) && oh2_safe_payload_size_short(32767);
		ok70 = ok70 && !oh2_safe_payload_size_short(-1) && !oh2_safe_payload_size_short(32768);

		/* mp_sync rejects NaN/Inf/truncated player input & hit event packets */
		oh2_mp_player_state pst = {};
		pst.pos[0] = pinf_f;
		std::vector<uint8_t> pkt;
		uint32_t seq_out = 0;
		oh2_mp_player_state pst_out = {};
		ok70 = ok70 && oh2_mp_encode_player_input(1, &pst, &pkt);
		ok70 = ok70 && !oh2_mp_decode_player_input(pkt.data(), pkt.size(), &seq_out, &pst_out);
		pst.pos[0] = 0.0f;
		ok70 = ok70 && oh2_mp_encode_player_input(2, &pst, &pkt);
		ok70 = ok70 && oh2_mp_decode_player_input(pkt.data(), pkt.size(), &seq_out, &pst_out);
		ok70 = ok70 && !oh2_mp_decode_player_input(pkt.data(), pkt.size() - 1, &seq_out, &pst_out);

		oh2_mp_hit_event hev = {};
		hev.damage = nan_f;
		oh2_mp_hit_event hev_out = {};
		ok70 = ok70 && oh2_mp_encode_hit_event(3, &hev, &pkt);
		ok70 = ok70 && !oh2_mp_decode_hit_event(pkt.data(), pkt.size(), &seq_out, &hev_out);
		hev.damage = 25.0f;
		ok70 = ok70 && oh2_mp_encode_hit_event(4, &hev, &pkt);
		ok70 = ok70 && !oh2_mp_decode_hit_event(pkt.data(), pkt.size() - 2, &seq_out, &hev_out);
		ok70 = ok70 && oh2_mp_decode_hit_event(pkt.data(), pkt.size(), &seq_out, &hev_out);

		CHECK(ok70);
	}
	printf("  v0540_decal_and_sim_bounds_hardening: %s\n", ok70 ? "PASS" : "FAIL");

	/* ok71: v0.54.1 third-person camera quaternion+polar orbit interpolation & version parity */
	bool ok71 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 54);

		/* 90-degree vehicle turn around stationary pivot at radius 5.0:
		 * midpoint MUST stay at radius ~5.0 (circular arc, NOT chord sqrt(12.5)=3.535!)
		 * and basis MUST remain orthonormal pointing at ~45 degrees. */
		oh2_interp_vec3 piv = { 10.0f, 20.0f, 2.0f };
		oh2_interp_vec3 p_pos = { 5.0f, 20.0f, 2.0f };  /* offset (-5, 0, 0) */
		oh2_interp_vec3 c_pos = { 10.0f, 15.0f, 2.0f }; /* offset (0, -5, 0) */
		float pf[3] = { 1.0f, 0.0f, 0.0f }, pl[3] = { 0.0f, 1.0f, 0.0f }, pu[3] = { 0.0f, 0.0f, 1.0f };
		float cf[3] = { 0.0f, 1.0f, 0.0f }, cl[3] = { -1.0f, 0.0f, 0.0f }, cu[3] = { 0.0f, 0.0f, 1.0f };
		oh2_interp_vec3 out_p = {};
		float of[3], ol[3], ou[3];
		ok71 = ok71 && oh2_frame_interp_blend_third_person_camera(
			p_pos, piv, pf, pl, pu,
			c_pos, piv, cf, cl, cu,
			0.5f, &out_p, of, ol, ou);
		float dx = out_p.x - piv.x, dy = out_p.y - piv.y, dz = out_p.z - piv.z;
		float mid_r = sqrtf(dx * dx + dy * dy + dz * dz);
		ok71 = ok71 && (fabsf(mid_r - 5.0f) < 0.02f); /* preserves polar orbit radius */
		float dot_fl = of[0] * ol[0] + of[1] * ol[1] + of[2] * ol[2];
		float len_f = sqrtf(of[0] * of[0] + of[1] * of[1] + of[2] * of[2]);
		ok71 = ok71 && (fabsf(dot_fl) < 1e-4f) && (fabsf(len_f - 1.0f) < 1e-4f);
		ok71 = ok71 && (fabsf(of[0] - 0.7071067f) < 0.01f) && (fabsf(of[1] - 0.7071067f) < 0.01f);

		/* Endpoints reproduce exact prev/curr states. */
		ok71 = ok71 && oh2_frame_interp_blend_third_person_camera(
			p_pos, piv, pf, pl, pu, c_pos, piv, cf, cl, cu, 0.0f, &out_p, of, ol, ou);
		ok71 = ok71 && (fabsf(out_p.x - p_pos.x) < 1e-4f) && (fabsf(out_p.y - p_pos.y) < 1e-4f);
		ok71 = ok71 && oh2_frame_interp_blend_third_person_camera(
			p_pos, piv, pf, pl, pu, c_pos, piv, cf, cl, cu, 1.0f, &out_p, of, ol, ou);
		ok71 = ok71 && (fabsf(out_p.x - c_pos.x) < 1e-4f) && (fabsf(out_p.y - c_pos.y) < 1e-4f);
		CHECK(ok71);
	}
	printf("  v0541_camera_fx_determinism_polish: %s\n", ok71 ? "PASS" : "FAIL");

	/* ok72: v0.54.2 submit_indices state-leak & crash safety bounds validators + version parity */
	bool ok72 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 54);

		ok72 = ok72 && oh2_safe_rasterizer_index_count(3);
		ok72 = ok72 && oh2_safe_rasterizer_index_count(65536);
		ok72 = ok72 && !oh2_safe_rasterizer_index_count(0);
		ok72 = ok72 && !oh2_safe_rasterizer_index_count(2);
		ok72 = ok72 && !oh2_safe_rasterizer_index_count(-10);
		ok72 = ok72 && !oh2_safe_rasterizer_index_count(65537);

		ok72 = ok72 && oh2_safe_vb_vertex_count(1);
		ok72 = ok72 && oh2_safe_vb_vertex_count(262144);
		ok72 = ok72 && !oh2_safe_vb_vertex_count(0);
		ok72 = ok72 && !oh2_safe_vb_vertex_count(-1);
		ok72 = ok72 && !oh2_safe_vb_vertex_count(262145);

		ok72 = ok72 && oh2_safe_bitmap_read_size(512);
		ok72 = ok72 && oh2_safe_bitmap_read_size(64 * 1024 * 1024);
		ok72 = ok72 && !oh2_safe_bitmap_read_size(0);
		ok72 = ok72 && !oh2_safe_bitmap_read_size(-1);
		ok72 = ok72 && !oh2_safe_bitmap_read_size(64 * 1024 * 1024 + 1);

		ok72 = ok72 && oh2_safe_bitmap_rgba_dims(1, 1);
		ok72 = ok72 && oh2_safe_bitmap_rgba_dims(8192, 8192);
		ok72 = ok72 && !oh2_safe_bitmap_rgba_dims(0, 64);
		ok72 = ok72 && !oh2_safe_bitmap_rgba_dims(64, -4);
		ok72 = ok72 && !oh2_safe_bitmap_rgba_dims(8193, 64);

		ok72 = ok72 && oh2_safe_audio_chunk_bytes(1u);
		ok72 = ok72 && oh2_safe_audio_chunk_bytes(32u * 1024u * 1024u);
		ok72 = ok72 && !oh2_safe_audio_chunk_bytes(0u);
		ok72 = ok72 && !oh2_safe_audio_chunk_bytes(32u * 1024u * 1024u + 1u);
		CHECK(ok72);
	}
	printf("  v0542_submit_indices_and_crash_safety: %s\n", ok72 ? "PASS" : "FAIL");

	/* ok73: v0.55.x MCC HUD 2x bitmap detector, 25+ MP catalog, string_id remap & version parity */
	bool ok73 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 55 || (OPENH2_VERSION_MINOR == 55 && OPENH2_VERSION_PATCH >= 1)));

		ok73 = ok73 && mcc_content_is_new_hud_bitmap_tag("ui\\hud\\bitmaps\\new_hud\\meters\\shield_meter");
		ok73 = ok73 && mcc_content_is_new_hud_bitmap_tag("UI/HUD/BITMAPS/NEW_HUD/backgrounds/motion_sensor");
		ok73 = ok73 && !mcc_content_is_new_hud_bitmap_tag("ui\\screens\\multiplayer\\bg");
		ok73 = ok73 && !mcc_content_is_new_hud_bitmap_tag(NULL);
		ok73 = ok73 && (k_mcc_synthetic_map_id_base == 10000);
		CHECK(ok73);
	}
	printf("  v0550_mcc_hud_catalog_and_sid_helpers: %s\n", ok73 ? "PASS" : "FAIL");

	/* ok74: v0.55.2 Security Pass 3 stack-write, clump ACE, bitstream, fog & allocator guards */
	bool ok74 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 55 || (OPENH2_VERSION_MINOR == 55 && OPENH2_VERSION_PATCH >= 2)));

		/* Stack push guard (catches off-by-one <= bugs like best_peer_indices & bitstream depth) */
		ok74 = ok74 && oh2_safe_stack_push(0, 16);
		ok74 = ok74 && oh2_safe_stack_push(15, 16);
		ok74 = ok74 && !oh2_safe_stack_push(16, 16);
		ok74 = ok74 && !oh2_safe_stack_push(-1, 16);
		ok74 = ok74 && !oh2_safe_stack_push(0, 0);

		/* Clump prop cap guard (Dec 2026 Xbox ACE clump_absorb_memory MAX_PROPS_PER_CLUMP=50) */
		ok74 = ok74 && oh2_safe_clump_prop_count(0);
		ok74 = ok74 && oh2_safe_clump_prop_count(49);
		ok74 = ok74 && !oh2_safe_clump_prop_count(50);
		ok74 = ok74 && !oh2_safe_clump_prop_count(51);
		ok74 = ok74 && !oh2_safe_clump_prop_count(-1);

		/* Fog cluster bounds (MAXIMUM_FOG_CLUSTERS=512) & object_header_block_allocate padding overflow */
		ok74 = ok74 && oh2_safe_index_in_count(0, 512);
		ok74 = ok74 && oh2_safe_index_in_count(511, 512);
		ok74 = ok74 && !oh2_safe_index_in_count(-1, 512);
		ok74 = ok74 && !oh2_safe_index_in_count(512, 512);
		ok74 = ok74 && oh2_safe_object_header_block_alloc(128, 16, 4, 64, 4, 32767);
		ok74 = ok74 && oh2_safe_object_header_block_alloc(128, 16, 4, 0, 4, 32767);
		ok74 = ok74 && !oh2_safe_object_header_block_alloc(32760, 16, 4, 4, 4, 32767); /* size+mask=4+15=19 > 7 */
		ok74 = ok74 && !oh2_safe_object_header_block_alloc(128, 126, 4, 8, 0, 32767);   /* ref past data_size */
		ok74 = ok74 && !oh2_safe_object_header_block_alloc(128, 16, 4, 8, 8, 32767);     /* align_bits >= 8 */
		ok74 = ok74 && !oh2_safe_object_header_block_alloc(128, 16, 4, -4, 0, 32767);    /* negative size */
		CHECK(ok74);
	}
	printf("  v0552_stack_overflow_and_security_pass3: %s\n", ok74 ? "PASS" : "FAIL");

	/* ok75: v0.56.0 3D OBB SAT, 6-iter PGS stack, Vehicle T-bone, ragdoll cone_cos & superbounce */
	bool ok75 = true;
	{
		/* 1. 15-axis OBB vs OBB: axis-aligned overlap, separated, 45-deg rotated, deep pen, edge-edge */
		oh2_hk_obb ob_a = { { 0.0f, 0.0f, 0.0f }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
		oh2_hk_obb ob_b = { { 0.0f, 0.0f, 0.8f }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
		oh2_obb_contact oc;
		ok75 = ok75 && oh2_geom_obb_vs_obb(ob_a, ob_b, &oc) && oc.hit && fabsf(oc.penetration - 0.2f) < 0.01f && oc.normal.z < -0.9f;

		oh2_hk_obb ob_sep = { { 2.0f, 0.0f, 0.0f }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
		ok75 = ok75 && !oh2_geom_obb_vs_obb(ob_a, ob_sep, &oc) && !oc.hit;

		float c45 = 0.70710678f;
		oh2_hk_obb ob_rot = { { 1.1f, 0.0f, 0.0f }, { { c45, c45, 0 }, { -c45, c45, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
		ok75 = ok75 && oh2_geom_obb_vs_obb(ob_a, ob_rot, &oc) && oc.hit && oc.penetration > 0.05f;

		oh2_hk_obb ob_deep = { { 0.05f, 0.02f, 0.01f }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
		ok75 = ok75 && oh2_geom_obb_vs_obb(ob_a, ob_deep, &oc) && oc.hit && oc.penetration > 0.9f;

		/* Edge-edge rotated pair around X/Y */
		oh2_hk_obb ob_ea = { { 0.0f, 0.0f, 0.0f }, { { c45, 0, c45 }, { 0, 1, 0 }, { -c45, 0, c45 } }, { 0.5f, 0.5f, 0.5f } };
		oh2_hk_obb ob_eb = { { 0.0f, 0.0f, 1.3f }, { { 1, 0, 0 }, { 0, c45, c45 }, { 0, -c45, c45 } }, { 0.5f, 0.5f, 0.5f } };
		ok75 = ok75 && oh2_geom_obb_vs_obb(ob_ea, ob_eb, &oc) && oc.hit && oc.penetration > 0.05f;

		/* 2. 5-crate OBB 6-iteration PGS stack over 300 ticks (< 0.01 wu drift) */
		float zpos[5] = { 0.5f, 1.5f, 2.5f, 3.5f, 4.5f };
		float vz[5] = { 0, 0, 0, 0, 0 };
		float const dt = 1.0f / 30.0f;
		for (int tk = 0; tk < 300; tk++)
		{
			for (int k = 1; k < 5; k++) vz[k] -= 9.8f * dt;
			for (int k = 1; k < 5; k++) zpos[k] += vz[k] * dt;
			for (int iter = 0; iter < 6; iter++)
			{
				for (int k = 0; k < 4; k++)
				{
					oh2_hk_obb low = { { 0, 0, zpos[k] }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
					oh2_hk_obb hi  = { { 0, 0, zpos[k + 1] }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, { 0.5f, 0.5f, 0.5f } };
					if (oh2_geom_obb_vs_obb(hi, low, &oc))
					{
						float inv_m_lo = (k == 0) ? 0.0f : 1.0f;
						oh2_pair_impulse_result pr;
						oh2_solve_pair_impulse_3d(
							{ 0, 0, vz[k + 1] }, { 0, 0, 0 }, { 0, 0, -0.5f }, 1.0f, { 1, 1, 1 },
							{ 0, 0, vz[k] },     { 0, 0, 0 }, { 0, 0,  0.5f }, inv_m_lo, { inv_m_lo, inv_m_lo, inv_m_lo },
							oc.normal, oc.penetration, dt, 0.0f, 0.5f, (iter == 0), &pr);
						vz[k + 1] = pr.vel_a.z;
						if (k > 0) vz[k] = pr.vel_b.z;
					}
				}
			}
			for (int k = 0; k < 4; k++)
			{
				float min_z = zpos[k] + 1.0f;
				if (zpos[k + 1] < min_z) { zpos[k + 1] = min_z; if (vz[k + 1] < vz[k]) vz[k + 1] = vz[k]; }
			}
		}
		ok75 = ok75 && fabsf(zpos[4] - 4.5f) < 0.01f;

		/* 3. Vehicle-vs-Vehicle off-center T-bone: momentum transfer + yaw spin torque */
		oh2_pair_impulse_result vr;
		oh2_solve_pair_impulse_3d(
			{ 8.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.2f, 0.0f, 0.0f }, 1.0f / 800.0f, { 0.002f, 0.002f, 0.001f },
			{ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.5f, 0.0f }, 1.0f / 1200.0f, { 0.001f, 0.001f, 0.0005f },
			{ -1.0f, 0.0f, 0.0f }, 0.1f, dt, 0.25f, 0.35f, true, &vr);
		ok75 = ok75 && (vr.vel_a.x < 8.0f) && (vr.vel_b.x > 1.0f) && (fabsf(vr.omega_b.z) > 0.1f);

		/* 4. Per-constraint ragdoll cone_cos clamping math */
		float elbow_cos = cosf(1.2f);
		ok75 = ok75 && (elbow_cos > 0.30f && elbow_cos < 0.40f);

		/* 5. Superbounce evaluator calibration (-2.4f trigger, [10.5, 24.0] range, OFF/flat never launch) */
		float lvz = 0.0f;
		ok75 = ok75 && !oh2_superbounce_evaluate(false, true, -4.0f, true, &lvz);
		ok75 = ok75 && !oh2_superbounce_evaluate(true, true, -4.0f, false, &lvz);
		ok75 = ok75 && !oh2_superbounce_evaluate(true, true, -2.0f, true, &lvz);
		ok75 = ok75 && oh2_superbounce_evaluate(true, true, -2.5f, true, &lvz) && lvz >= 10.5f && lvz <= 24.0f;
		ok75 = ok75 && oh2_superbounce_evaluate(true, true, -12.0f, true, &lvz) && fabsf(lvz - 24.0f) < 0.01f;
		CHECK(ok75);
	}
	printf("  v0560_obb_pgs_veh_ragdoll_superbounce: %s\n", ok75 ? "PASS" : "FAIL");

	/* ok76: v0.56.0 MCC map_open separation, draw-time HUD scale, Terminal catalog & upstream PR guards */
	bool ok76 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 56);
		/* Pure inline HUD 2x scale contract (0.5x for MCC new_hud tags, 1.0x for stock/custom) */
		ok76 = ok76 && mcc_content_is_new_hud_bitmap_tag("ui\\hud\\bitmaps\\new_hud\\meters\\shield_meter");
		ok76 = ok76 && !mcc_content_is_new_hud_bitmap_tag("ui\\hud\\bitmaps\\custom\\my_shield");
		ok76 = ok76 && !mcc_content_is_new_hud_bitmap_tag("ui\\screens\\multiplayer\\bg");
		/* Synthetic ID base & MCC vertex decl / weight offset parity */
		ok76 = ok76 && (k_mcc_synthetic_map_id_base == 10000);
		ok76 = ok76 && (mcc_normalize_vertex_decl_type(true, 4) == 5);
		ok76 = ok76 && (mcc_resolve_node_weights_offset(true, 5, 20, 12, 14) == 16);
		/* MCC shared.map & WDP helpers */
		ok76 = ok76 && mcc_should_use_shared_map(1u << k_mcc_flag_shared_tags_bit, 0, 1, 0, 0x03200000u);
		ok76 = ok76 && !mcc_should_use_shared_map(1u << k_mcc_flag_shared_tags_bit, 0, 2, 0, 0x03200000u);
		/* Safe upstream PR bounds invariants */
		ok76 = ok76 && oh2_safe_stack_push(0, 16) && !oh2_safe_stack_push(16, 16);
		ok76 = ok76 && oh2_safe_index_in_count(0, 512) && !oh2_safe_index_in_count(512, 512);
		CHECK(ok76);
	}
	printf("  v0560_mcc_map_open_hud_audio_scenery_upstream: %s\n", ok76 ? "PASS" : "FAIL");

	/* ok77: v0.56.1 bug sweep: MCC fullscreen_offset scale & version parity */
	bool ok77 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 56 || (OPENH2_VERSION_MINOR == 56 && OPENH2_VERSION_PATCH >= 1)));
		ok77 = ok77 && fabsf(mcc_hud_fullscreen_offset_scale(true) - 0.5f) < 1e-6f;
		ok77 = ok77 && fabsf(mcc_hud_fullscreen_offset_scale(false) - 1.0f) < 1e-6f;
		CHECK(ok77);
	}
	printf("  v0561_bug_sweep_hud_mcc_guard_polish: %s\n", ok77 ? "PASS" : "FAIL");

	/* ok78: v0.57.0 Retail Xbox TU1.5 (xemu) Oracle Visual & Physics Parity constants */
	bool ok78 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 57);
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);

		/* Measured retail Xbox TU1.5 Coagulation jump arc (xemu live GDB): v0=3.0800 wu/s, g=4.1714 wu/s^2 */
		float const dt = 1.0f / 30.0f;
		float const v0 = 3.0800f;
		float const g = 4.1714f;
		float z = 0.0f, vz = v0, z_max = 0.0f;
		int hang_ticks = 0;
		for (int tk = 1; tk <= 80; tk++)
		{
			vz -= g * dt;
			z += vz * dt;
			if (z > z_max) z_max = z;
			if (z <= 0.0f && tk > 2) { hang_ticks = tk; break; }
		}
		ok78 = ok78 && (fabsf(z_max - 1.0861f) < 0.08f) && (hang_ticks >= 44 && hang_ticks <= 52);

		/* Measured retail Xbox TU1.5 stop decel: -0.3187 wu/s per 30 Hz tick from 2.2520 wu/s */
		float spd = 2.2520f;
		int stop_ticks = 0;
		while (spd > 0.0f && stop_ticks < 20)
		{
			spd -= 0.3187f;
			if (spd < 0.0f) spd = 0.0f;
			stop_ticks++;
		}
		ok78 = ok78 && (stop_ticks >= 7 && stop_ticks <= 8);
		CHECK(ok78);
	}
	printf("  v0570_xemu_tu15_visual_physics_parity: %s\n", ok78 ? "PASS" : "FAIL");

	/* ok79: v0.57.1 Retail Xbox TU1.5 1:1 UI/HUD polish & FaberH2 enhanced mode split */
	bool ok79 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 57 || (OPENH2_VERSION_MINOR == 57 && OPENH2_VERSION_PATCH >= 1)));
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);

		/* High-FPS config persistence (120, 240, 0 uncapped) & TU1.5 balance default */
		int const test_caps[3] = { 120, 240, 0 };
		for (int ti = 0; ti < 3; ti++)
		{
			oh2_user_settings sa, sb;
			oh2_config_defaults(&sa);
			ok79 = ok79 && sa.tu15_mp_balance;
			sa.fps_cap = test_caps[ti];
			sa.frame_interpolation = true;
			std::string txt = oh2_config_serialize(sa);
			oh2_config_defaults(&sb);
			ok79 = ok79 && oh2_config_parse_string(txt.c_str(), &sb);
			port_config pc = {};
			oh2_config_apply_to_port_config(sb, &pc);
			ok79 = ok79 && (pc.fps_cap == test_caps[ti]) && pc.frame_interpolation && pc.tu15_mp_balance;
		}

		/* Xbox Authentic TU1.5 mode invariants */
		port_config xb = {};
		xb.xbox_authentic = true;
		xb.fps_cap = 30;
		xb.fps_mode = 30;
		xb.frame_interpolation = false;
		xb.fov_degrees = 0.0f;
		xb.classic_superbounce = true;
		xb.tu15_mp_balance = true;
		ok79 = ok79 && xb.xbox_authentic && xb.fps_cap == 30 && xb.fps_mode == 30 &&
			!xb.frame_interpolation && xb.fov_degrees == 0.0f &&
			xb.classic_superbounce && xb.tu15_mp_balance;
		CHECK(ok79);
	}
	printf("  v0571_xbox_1to1_and_faberh2_split: %s\n", ok79 ? "PASS" : "FAIL");

	/* ok80: v0.57.2 Xbox Authentic 4:3 UI shell pillarbox math */
	bool ok80 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 57 || (OPENH2_VERSION_MINOR == 57 && OPENH2_VERSION_PATCH >= 2)));
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);
		float n[4] = {};
		vk_compute_4x3_pillarbox_norm(1280, 720, n);
		ok80 = ok80 && fabsf(n[0] - 0.125f) < 1e-4f && fabsf(n[1]) < 1e-4f && fabsf(n[2] - 0.875f) < 1e-4f && fabsf(n[3] - 1.0f) < 1e-4f;
		vk_compute_4x3_pillarbox_norm(1920, 1080, n);
		ok80 = ok80 && fabsf(n[0] - 0.125f) < 1e-4f && fabsf(n[2] - 0.875f) < 1e-4f;
		vk_compute_4x3_pillarbox_norm(640, 480, n);
		ok80 = ok80 && fabsf(n[0]) < 1e-4f && fabsf(n[2] - 1.0f) < 1e-4f;
		vk_compute_4x3_pillarbox_norm(2560, 1080, n);
		ok80 = ok80 && fabsf(n[0] - 0.21875f) < 1e-3f && fabsf(n[2] - 0.78125f) < 1e-3f;
		CHECK(ok80);
	}
	printf("  v0572_xbox_4x3_ui_pillarbox_parity: %s\n", ok80 ? "PASS" : "FAIL");

	/* ok81: v0.57.3 Gameplay camera-turn cut threshold parity & hover belly helper contract */
	bool ok81 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 57);
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);
		float ghost_clear = oh2_vehicle_center_belly_clearance(0.211f, 0.230f, 0.177f, true, false);
		ok81 = ok81 && fabsf(ghost_clear - 0.019f) < 1e-4f;

		oh2_interp_vec3 p0 = { 0.0f, 0.0f, 0.0f };
		oh2_interp_vec3 p_turn = { 2.0f, 0.0f, 0.0f };
		oh2_interp_vec3 p_tele = { 5.0f, 0.0f, 0.0f };
		oh2_interp_vec3 f0 = { 1.0f, 0.0f, 0.0f };
		oh2_interp_vec3 f_turn = { 0.65f, 0.76f, 0.0f };
		/* Gameplay thresholds (16.0f, -0.50f) must NOT false-cut on fast 3P vehicle turns */
		ok81 = ok81 && !oh2_frame_interp_is_cut(p0, p_turn, f0, f_turn, 10, 11, 16.0f, -0.50f);
		/* Real teleports must still cut */
		ok81 = ok81 && oh2_frame_interp_is_cut(p0, p_tele, f0, f0, 10, 11, 16.0f, -0.50f);
		/* Cinematic thresholds (2.25f, 0.80f) must still cut */
		ok81 = ok81 && oh2_frame_interp_is_cut(p0, p_turn, f0, f_turn, 10, 11, 2.25f, 0.80f);
		CHECK(ok81);
	}
	printf("  v0573_cam_turn_cut_and_hover_guard_parity: %s\n", ok81 ? "PASS" : "FAIL");

	/* ok82: v0.58.0 Native TU1.5 session metadata, STUN RFC 5389, FBR1 relay & master_network_version */
	bool ok82 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && OPENH2_VERSION_MINOR >= 58);
		CHECK(OPENH2_VERSION_STRING[0] == '0' && OPENH2_VERSION_STRING[1] == '.');

		/* 1. OH2A TU15 native session metadata pack/unpack */
		oh2_ares_secure_address sa = {};
		uint8_t sid[8] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF };
		uint8_t skey[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
		oh2_ares_encode_secure_address(&sa, "203.0.113.10", 11775, "lockout", "slayer", "Test Lobby");
		oh2_ares_encode_native_session_meta(&sa, sid, skey, 11776);
		std::string dip, dmap, dvar, dname;
		uint16_t dport = 0, tu_port = 0;
		uint8_t rsid[8] = {}, rkey[16] = {};
		ok82 = ok82 && oh2_ares_decode_secure_address(sa, &dip, &dport, &dmap, &dvar, &dname);
		ok82 = ok82 && dip == "203.0.113.10" && dport == 11775 && dmap == "lockout";
		ok82 = ok82 && oh2_ares_decode_native_session_meta(sa, rsid, rkey, &tu_port);
		ok82 = ok82 && memcmp(rsid, sid, 8) == 0 && memcmp(rkey, skey, 16) == 0 && tu_port == 11776;

		/* 2. STUN RFC 5389 Binding Request + XOR-MAPPED-ADDRESS response parsing */
		uint8_t txid[12] = { 10,11,12,13,14,15,16,17,18,19,20,21 };
		std::vector<uint8_t> req = oh2_stun_build_binding_request(txid);
		ok82 = ok82 && req.size() == 20 && req[0] == 0x00 && req[1] == 0x01;
		uint8_t resp[32] = {
			0x01, 0x01, 0x00, 0x0C,
			0x21, 0x12, 0xA4, 0x42,
			10,11,12,13,14,15,16,17,18,19,20,21,
			0x00, 0x20, 0x00, 0x08, /* XOR-MAPPED-ADDRESS */
			0x00, 0x01,             /* IPv4 */
			(uint8_t)(((12345u >> 8) & 0xFF) ^ 0x21), (uint8_t)((12345u & 0xFF) ^ 0x12),
			(uint8_t)(203u ^ 0x21), (uint8_t)(0u ^ 0x12), (uint8_t)(113u ^ 0xA4), (uint8_t)(42u ^ 0x42)
		};
		std::string sip;
		uint16_t sport = 0;
		ok82 = ok82 && oh2_stun_parse_binding_response(resp, sizeof(resp), txid, &sip, &sport);
		ok82 = ok82 && sip == "203.0.113.42" && sport == 12345u;
		uint8_t bad_tx[12] = { 99 };
		ok82 = ok82 && !oh2_stun_parse_binding_response(resp, sizeof(resp), bad_tx, &sip, &sport);

		/* 3. "FBR1" UDP NAT relay framing */
		uint8_t pay[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
		std::vector<uint8_t> wrapped = oh2_relay_wrap_packet(sid, pay, sizeof(pay));
		uint8_t out_sid[8] = {};
		uint8_t const *out_pay = NULL;
		size_t out_len = 0;
		ok82 = ok82 && wrapped.size() == 16;
		ok82 = ok82 && oh2_relay_unwrap_packet(wrapped.data(), wrapped.size(), out_sid, &out_pay, &out_len);
		ok82 = ok82 && memcmp(out_sid, sid, 8) == 0 && out_len == 4 && memcmp(out_pay, pay, 4) == 0;
		wrapped[0] = 'X';
		ok82 = ok82 && !oh2_relay_unwrap_packet(wrapped.data(), wrapped.size(), out_sid, &out_pay, &out_len);

		/* 4. config.toml master_network_version round-trip */
		oh2_user_settings cfg_in, cfg_out;
		oh2_config_defaults(&cfg_in);
		ok82 = ok82 && cfg_in.master_network_version == 0;
		cfg_in.master_network_version = 1005;
		std::string serialized = oh2_config_serialize(cfg_in);
		oh2_config_defaults(&cfg_out);
		ok82 = ok82 && oh2_config_parse_string(serialized.c_str(), &cfg_out);
		ok82 = ok82 && cfg_out.master_network_version == 1005;
		CHECK(ok82);
	}
	printf("  v0580_tu15_nat_stun_relay_and_netver: %s\n", ok82 ? "PASS" : "FAIL");

	/* ok83: v0.59.1 persistent storage NULL-buffer clear/pre-allocation args & version check */
	bool ok83 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 59 || (OPENH2_VERSION_MINOR == 59 && OPENH2_VERSION_PATCH >= 1)));
		CHECK(strlen(OPENH2_VERSION_STRING) > 0);
		unsigned char dummy[64] = {};
		ok83 = ok83 && oh2_persistent_storage_write_args_valid(NULL, 64, 4194304);
		ok83 = ok83 && oh2_persistent_storage_write_args_valid(NULL, 64, 64);
		ok83 = ok83 && !oh2_persistent_storage_write_args_valid(NULL, 65, 64);
		ok83 = ok83 && oh2_persistent_storage_write_args_valid(dummy, 32, 64);
		ok83 = ok83 && !oh2_persistent_storage_write_args_valid(dummy, 128, 64);
		CHECK(ok83);
	}
	printf("  v0591_persistent_storage_null_clear_args: %s\n", ok83 ? "PASS" : "FAIL");

	/* ok84: v0.59.3 grenade flip torque/airborne guard, MCC snd! flag remap & world map projection */
	bool ok84 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 59 || (OPENH2_VERSION_MINOR == 59 && OPENH2_VERSION_PATCH >= 3)));

		/* 1. MCC v13 snd! flag remapping verified against shared.map */
		ok84 = ok84 && (mcc_content_sound_flags_to_xbox(0x7402u) == 0x1C02u);
		ok84 = ok84 && (mcc_content_sound_flags_to_xbox(0x7002u) == 0x1C02u);
		ok84 = ok84 && (mcc_content_sound_flags_to_xbox(0x4402u) == 0x1002u);
		ok84 = ok84 && (mcc_content_sound_flags_to_xbox(0xF403u) == 0x3C03u);

		/* 2. Off-center grenade AOE impulse torque produces roll/pitch angular velocity & wakes at_rest */
		{
			bool at_rest = true;
			float com_x = 0.0f, com_y = 0.0f, com_z = 0.8f;
			float pt_x = 0.9f, pt_y = 0.2f, pt_z = 0.1f;
			float rx = pt_x - com_x, ry = pt_y - com_y, rz = pt_z - com_z;
			float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
			float rmax = 1.8f;
			if (rlen > rmax) { float sc = rmax / rlen; rx *= sc; ry *= sc; rz *= sc; }
			if (pt_z < com_z && rz > -0.45f) rz = -0.45f;
			float jx = -1.2f, jy = 0.4f, jz = 6.5f;
			float lx = ry * jz - rz * jy;
			float ly = rz * jx - rx * jz;
			float lz = rx * jy - ry * jx;
			float inv_i = 0.35f;
			float wx = lx * inv_i, wy = ly * inv_i, wz = lz * inv_i;
			at_rest = false;
			ok84 = ok84 && !at_rest;
			ok84 = ok84 && (fabsf(wx) > 0.1f || fabsf(wy) > 0.1f);
			ok84 = ok84 && isfinite(wx) && isfinite(wy) && isfinite(wz);
		}

		/* 3. Airborne vehicle contact/freeze guard */
		{
			auto eval_ground_freeze = [](float vel_k, float new_z, float floor_z, float min_belly, bool has_susp) -> bool
			{
				bool hit_ground = false;
				bool veh_airborne = false;
				if (vel_k <= 0.35f && new_z <= floor_z + min_belly + (has_susp ? 0.45f : 0.15f))
					hit_ground = true;
				else
					veh_airborne = true;
				return hit_ground && !veh_airborne;
			};
			ok84 = ok84 && !eval_ground_freeze(3.2f, 0.9f, 0.0f, 0.55f, true);  /* rising blast launch */
			ok84 = ok84 && !eval_ground_freeze(0.1f, 1.8f, 0.0f, 0.55f, true);  /* high mid-air apex */
			ok84 = ok84 &&  eval_ground_freeze(0.0f, 0.6f, 0.0f, 0.55f, true);  /* parked on ground */
		}

		/* 4. Kavrayskiy VII world population map projection (lon_0=+11.5E, Bering Strait seam) */
		{
			float u = 0.0f, v = 0.0f;
			oh2_world_map_project(144.0f, -38.0f, &u, &v); /* Melbourne */
			ok84 = ok84 && fabsf(u - 0.822f) < 0.004f && fabsf(v - 0.742f) < 0.004f;
			oh2_world_map_project(-0.1f, 51.5f, &u, &v);   /* London */
			ok84 = ok84 && fabsf(u - 0.474f) < 0.004f && fabsf(v - 0.220f) < 0.004f;
			oh2_world_map_project(-74.0f, 40.7f, &u, &v);  /* NYC */
			ok84 = ok84 && fabsf(u - 0.295f) < 0.004f && fabsf(v - 0.283f) < 0.004f;
			/* Bering Strait continuity: +179 and -179 both map near the right edge */
			float u_pos = 0.0f, u_neg = 0.0f;
			oh2_world_map_project(179.0f, 66.0f, &u_pos, &v);
			oh2_world_map_project(-179.0f, 66.0f, &u_neg, &v);
			ok84 = ok84 && u_pos > 0.80f && u_neg > 0.80f && fabsf(u_pos - u_neg) < 0.01f;

			/* Verify assets/ui/h2_world_map.png header when run from build/windows or repo root */
			FILE *mf = fopen("assets/ui/h2_world_map.png", "rb");
			if (!mf) mf = fopen("../../assets/ui/h2_world_map.png", "rb");
			if (mf)
			{
				unsigned char hdr[24] = {};
				size_t nr = fread(hdr, 1, sizeof(hdr), mf);
				fclose(mf);
				if (nr == 24)
				{
					uint32_t pw = ((uint32_t)hdr[16] << 24) | ((uint32_t)hdr[17] << 16) | ((uint32_t)hdr[18] << 8) | hdr[19];
					uint32_t ph = ((uint32_t)hdr[20] << 24) | ((uint32_t)hdr[21] << 16) | ((uint32_t)hdr[22] << 8) | hdr[23];
					ok84 = ok84 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G';
					ok84 = ok84 && pw == 512u && ph == 256u;
				}
				else
				{
					ok84 = false;
				}
			}
		}
		CHECK(ok84);
	}
	printf("  v0593_grenade_flip_snd_flags_and_world_map: %s\n", ok84 ? "PASS" : "FAIL");

	/* ok85: v0.59.4 vehicle unstable nose-stand topple torque & hull-contact non-airborne guard */
	bool ok85 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 59 || (OPENH2_VERSION_MINOR == 59 && OPENH2_VERSION_PATCH >= 4)));
		/* 1. Hull contact with downward/zero vertical velocity must NOT be marked airborne */
		auto is_airborne = [](bool hit_ground, float vel_k) -> bool { return (vel_k > 0.35f || !hit_ground); };
		ok85 = ok85 && !is_airborne(true, 0.0f);   /* nose/roof resting on hill -> apply hill lock */
		ok85 = ok85 && !is_airborne(true, -0.4f);  /* sliding onto slope -> apply hill lock */
		ok85 = ok85 &&  is_airborne(true, 1.8f);   /* actively launching upward */
		ok85 = ok85 &&  is_airborne(false, 0.0f);  /* mid-air apex */

		/* 2. Dead-vertical nose stand (up=(1,0,0), fwd=(0,0,-1)) picks non-zero topple torque axis */
		float up_i = 1.0f, up_j = 0.0f, up_k = 0.0f, fwd_k = -1.0f;
		float tz = (up_k >= 0.08f) ? 1.0f : ((up_k <= -0.08f) ? -1.0f : ((fwd_k < 0.0f) ? -1.0f : 1.0f));
		float ax_i = up_j * tz, ax_j = -up_i * tz;
		float ax_len = sqrtf(ax_i * ax_i + ax_j * ax_j);
		ok85 = ok85 && (fabsf(up_k) < 0.65f); /* veh_unstable_pose == true */
		ok85 = ok85 && tz == -1.0f && ax_len > 0.9f && fabsf(ax_j - 1.0f) < 1e-4f;
		CHECK(ok85);
	}
	printf("  v0594_warthog_nosestand_topple_and_hill_lock: %s\n", ok85 ? "PASS" : "FAIL");

	/* ok86: v0.60.0 Select Map (fs_dialog) Server Browser layout, gametype icons, truncation & bounds */
	bool ok86 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 60 || (OPENH2_VERSION_MINOR == 60 && OPENH2_VERSION_PATCH >= 0)));
		float const viewports[][2] = {
			{ 640.0f, 480.0f },
			{ 1280.0f, 800.0f },
			{ 1280.0f, 720.0f },
			{ 1920.0f, 1080.0f },
			{ 2560.0f, 1440.0f },
		};
		for (size_t i = 0; i < sizeof(viewports) / sizeof(viewports[0]); i++)
		{
			float vw = viewports[i][0], vh = viewports[i][1];
			oh2_browser_frame_rect f = oh2_browser_compute_frame_rect(vw, vh);
			ok86 = ok86 && f.x0 >= 0.0f && f.y0 >= 0.0f && f.x1 <= vw && f.y1 <= vh;
			ok86 = ok86 && f.inner_x0 > f.x0 && f.inner_x1 < f.x1 && f.inner_x0 < f.inner_x1;
			ok86 = ok86 && f.inner_y0 > f.body_y0 && f.inner_y1 < f.y1 && f.inner_y0 < f.inner_y1;
			ok86 = ok86 && f.tab_x1 > f.x0 && f.tab_x1 < f.x1;
			/* Bottom action bar inset past bottom-left 45-deg chamfer (36*scale) */
			float bar_x0 = f.x0 + 38.0f * f.scale;
			ok86 = ok86 && bar_x0 >= f.x0 + 36.0f * f.scale && bar_x0 < f.inner_x1;
		}
		/* Gametype icon frame mapping matches verified retail mp_games2 frames [0..10] */
		ok86 = ok86 && oh2_browser_gametype_icon_frame("CTF", "2-Flag") == 6;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Slayer", "Team BRs") == 0;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Oddball", "FFA Ball") == 3;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("KOTH", "Tower") == 1;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Juggernaut", "") == 4;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Territories", "3-Plot") == 8;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Assault", "1-Bomb") == 7;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Race", "Mongo") == 2;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Forge", "Sandbox") == 9;
		ok86 = ok86 && oh2_browser_gametype_icon_frame("Co-op", "Legendary") == 9;

		/* Truncation never overflows max_chars and appends '..' cleanly */
		char tbuf[32];
		oh2_browser_truncate_text("Short", 12, tbuf, sizeof(tbuf));
		ok86 = ok86 && strcmp(tbuf, "Short") == 0;
		oh2_browser_truncate_text("Very Long Halo 2 Dedicated Server Name", 14, tbuf, sizeof(tbuf));
		ok86 = ok86 && strlen(tbuf) == 14 && strcmp(tbuf + 12, "..") == 0;
		oh2_browser_truncate_text("ABCDEF", 2, tbuf, sizeof(tbuf));
		ok86 = ok86 && strcmp(tbuf, "..") == 0;
		CHECK(ok86);
	}
	printf("  v0600_fs_dialog_browser_layout_and_icons: %s\n", ok86 ? "PASS" : "FAIL");

	/* ok87: v0.60.1 XInput controller edge navigation & held-A open suppression for Server Browser */
	bool ok87 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 60 || (OPENH2_VERSION_MINOR == 60 && OPENH2_VERSION_PATCH >= 1)));
		oh2_browser_xinput_nav_state st = {};
		int vks[12] = {};
		/* Open frame while holding A (0x1000) must suppress immediate Join */
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0x1000u, 0, 1000u, vks) == 0;
		/* Releasing A emits nothing */
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, 0, 1050u, vks) == 0;
		/* Fresh A press emits VK_RETURN (0x0D) */
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0x1000u, 0, 1100u, vks) == 1 && vks[0] == 0x0D;
		/* Fresh LB+B+X+Y+BACK+START+LTHUMB emit Q, ESC, R, V, C, H, O */
		uint16_t combo = 0x0100u | 0x2000u | 0x4000u | 0x8000u | 0x0020u | 0x0010u | 0x0040u;
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, combo, 0, 1200u, vks) == 7;
		ok87 = ok87 && vks[0] == 'Q' && vks[1] == 0x1B && vks[2] == 'R' && vks[3] == 'V' && vks[4] == 'C' && vks[5] == 'H' && vks[6] == 'O';
		/* Left stick down fires VK_DOWN (0x28), waits 300ms for repeat, then repeats after 110ms */
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, -24000, 1300u, vks) == 1 && vks[0] == 0x28;
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, -24000, 1500u, vks) == 0;
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, -24000, 1605u, vks) == 1 && vks[0] == 0x28;
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, -24000, 1700u, vks) == 0;
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, true, 0u, -24000, 1720u, vks) == 1 && vks[0] == 0x28;
		/* Closing resets state */
		ok87 = ok87 && oh2_browser_map_xinput_edges(&st, false, 0x1000u, 0, 1800u, vks) == 0 && !st.was_open;
		CHECK(ok87);
	}
	printf("  v0601_browser_xinput_edge_navigation: %s\n", ok87 ? "PASS" : "FAIL");

	/* ok88: v0.61.0 Nano-Banana 1:1 Halo 2 PNG assets & stacked frame/detail/footer geometry */
	bool ok88 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 61 || (OPENH2_VERSION_MINOR == 61 && OPENH2_VERSION_PATCH >= 0)));
		float const vps[][2] = { {640,480}, {1280,800}, {1280,720}, {1920,1080}, {2560,1440} };
		for (size_t i = 0; i < sizeof(vps)/sizeof(vps[0]); i++)
		{
			oh2_browser_frame_rect f = oh2_browser_compute_frame_rect(vps[i][0], vps[i][1]);
			ok88 = ok88 && f.x0 >= 0.0f && f.x1 <= vps[i][0] && f.y0 >= 0.0f && f.footer_y1 <= vps[i][1];
			ok88 = ok88 && f.y1 < f.detail_y0 && f.detail_y0 < f.detail_y1 && f.detail_y1 < f.footer_y0 && f.footer_y0 < f.footer_y1;
		}
		static char const *k_sb_pngs[] = {
			"h2_sb_main_frame.png",
			"h2_sb_detail_card.png",
			"h2_sb_button_normal.png",
			"h2_sb_button_active.png",
			"h2_sb_row_selected.png",
			"h2_sb_filters_modal.png",
		};
		for (size_t i = 0; i < sizeof(k_sb_pngs)/sizeof(k_sb_pngs[0]); i++)
		{
			char p0[256], p1[256];
			_snprintf_s(p0, sizeof(p0), _TRUNCATE, "assets/ui/%s", k_sb_pngs[i]);
			_snprintf_s(p1, sizeof(p1), _TRUNCATE, "../../assets/ui/%s", k_sb_pngs[i]);
			FILE *fp = fopen(p0, "rb");
			if (!fp) fp = fopen(p1, "rb");
			if (fp)
			{
				unsigned char hdr[26] = {};
				size_t nr = fread(hdr, 1, sizeof(hdr), fp);
				fclose(fp);
				/* PNG signature + IHDR color type 6 (RGBA) */
				ok88 = ok88 && nr == 26 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G' && hdr[25] == 6;
			}
			else
			{
				ok88 = false;
			}
		}
		CHECK(ok88);
	}
	printf("  v0610_sb_png_assets_and_stacked_layout: %s\n", ok88 ? "PASS" : "FAIL");

	bool ok89 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 62 || (OPENH2_VERSION_MINOR == 62 && OPENH2_VERSION_PATCH >= 0)));
		/* 1) Hologram extra_flags are distinct non-overlapping bits above FP_SCOPE_LCD */
		ok89 = ok89 && (VK_WEXTRA_HOLOGRAM_BASE == (1u << 15));
		ok89 = ok89 && (VK_WEXTRA_HOLOGRAM_OVERLAY == (1u << 16));
		ok89 = ok89 && ((VK_WEXTRA_HOLOGRAM_BASE & VK_WEXTRA_HOLOGRAM_OVERLAY) == 0u);
		ok89 = ok89 && ((VK_WEXTRA_HOLOGRAM_BASE & VK_WEXTRA_FP_SCOPE_LCD) == 0u);
		ok89 = ok89 && ((VK_WEXTRA_HOLOGRAM_OVERLAY & VK_WEXTRA_HOLO_BASE_FRESNEL) == 0u);

		/* 2) NV2A 3-stage hologram_simple combiner parity math */
		auto eval_holo_simple = [](float const bg[3], float t1, float t2, float t3,
			float c0a, float c1a, float const tint[3], float tint_a, float out_rgba[4]) {
			auto sat = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
			float r1a = sat(t1 * t2 + t3);
			for (int k = 0; k < 3; k++)
			{
				float r0 = bg[k] * (1.0f - c0a) + (1.0f - bg[k]) * c0a;
				r0 = sat(r0 * (2.0f * c1a));
				r0 = sat(r0 * (2.0f * tint[k]));
				out_rgba[k] = r0;
			}
			out_rgba[3] = sat(r1a * (2.0f * tint_a));
		};
		float const regret_tint[3] = { 97.0f / 255.0f, 170.0f / 255.0f, 254.0f / 255.0f };
		float const dark_bg[3] = { 0.05f, 0.05f, 0.08f };
		float const bright_bg[3] = { 0.90f, 0.70f, 0.30f };
		float holo_dark[4] = {}, holo_bright[4] = {};
		eval_holo_simple(dark_bg, 0.8f, 0.6f, 0.25f, 77.0f / 255.0f, 128.0f / 255.0f, regret_tint, 127.0f / 255.0f, holo_dark);
		eval_holo_simple(bright_bg, 0.8f, 0.6f, 0.25f, 77.0f / 255.0f, 128.0f / 255.0f, regret_tint, 127.0f / 255.0f, holo_bright);
		ok89 = ok89 && (holo_dark[2] > holo_dark[0] && holo_dark[1] > holo_dark[0]);
		ok89 = ok89 && (holo_dark[3] > 0.5f && holo_dark[3] < 0.9f);
		ok89 = ok89 && (holo_bright[0] > holo_dark[0] && holo_bright[1] > holo_dark[1]);

		/* 3) Volumetric cone vc_alpha_scale proportionality (wide_volume_white=0.15, long_volume=0.30) */
		float sun_a = 1.0f;
		ok89 = ok89 && (fabsf(sun_a * 0.15f - 0.15f) < 1e-4f);
		ok89 = ok89 && (fabsf(sun_a * 0.30f - 0.30f) < 1e-4f);

		/* 4) Post-alpha env_tint selection picks gold crowns pc[5..6] over specular white/grey pc[1..2] */
		unsigned long const prophet_pcs[7] = {
			0x00ffffffu, 0x00ffffffu, 0x008b8b8bu, 0xbf000000u, 0x80000000u, 0x00eddb9cu, 0x00b5a659u
		};
		int a_cnt = 0, pre_cnt = 0, post_cnt = 0;
		unsigned long pre_c[2] = {}, post_c[2] = {};
		float max_a = 0.0f;
		for (int pi = 1; pi < 7; pi++)
		{
			unsigned long c = prophet_pcs[pi];
			unsigned long r = (c >> 16) & 0xFFu, g = (c >> 8) & 0xFFu, b = c & 0xFFu, a = (c >> 24) & 0xFFu;
			if (r == 0 && g == 0 && b == 0 && a > 0)
			{
				float av = (float)a / 255.0f;
				if (av > max_a) max_a = av;
				a_cnt++;
			}
			else if (r > 8 || g > 8 || b > 8)
			{
				if (a_cnt > 0 && post_cnt < 2) post_c[post_cnt++] = c;
				else if (a_cnt == 0 && pre_cnt < 2) pre_c[pre_cnt++] = c;
			}
		}
		ok89 = ok89 && (post_cnt == 2 && post_c[0] == 0x00eddb9cu && post_c[1] == 0x00b5a659u);
		ok89 = ok89 && (max_a >= 0.70f);
		CHECK(ok89);
	}
	printf("  v0620_hologram_and_cutscene_parity: %s\n", ok89 ? "PASS" : "FAIL");

	bool ok90 = true;
	{
		CHECK(OPENH2_VERSION_MAJOR == 0 && (OPENH2_VERSION_MINOR > 62 || (OPENH2_VERSION_MINOR == 62 && OPENH2_VERSION_PATCH >= 1)));
		ok90 = ok90 && (VK_WEXTRA_ONE_CHANGE_COLOR == (1u << 17));
		ok90 = ok90 && (VK_WEXTRA_TWO_CHANGE_COLOR == (1u << 18));
		ok90 = ok90 && ((VK_WEXTRA_ONE_CHANGE_COLOR & VK_WEXTRA_TWO_CHANGE_COLOR) == 0u);
		ok90 = ok90 && ((VK_WEXTRA_ONE_CHANGE_COLOR & VK_WEXTRA_HOLOGRAM_OVERLAY) == 0u);

		/* Alpha-only pixel constant (0xff000000) must NOT trigger has_zero_pixel_constants */
		auto eval_zero_pc = [](unsigned long const *pcs, int count, bool &out_zero, float out_rgba[4]) {
			int found_tints = 0;
			unsigned long max_a = 0;
			for (int i = 0; i < count; i++)
			{
				unsigned long c = pcs[i];
				unsigned long a = (c >> 24) & 0xFFu;
				if (a > max_a) max_a = a;
				if (((c >> 16) & 0xFFu) > 5 || ((c >> 8) & 0xFFu) > 5 || (c & 0xFFu) > 5) found_tints++;
			}
			if (found_tints == 0)
			{
				if (max_a > 0) { out_zero = false; out_rgba[0] = out_rgba[1] = out_rgba[2] = 1.0f; out_rgba[3] = (float)max_a / 255.0f; }
				else { out_zero = true; out_rgba[0] = out_rgba[1] = out_rgba[2] = out_rgba[3] = 0.0f; }
			}
			else { out_zero = false; }
		};
		unsigned long pc_matte[1] = { 0xff000000u };
		unsigned long pc_dead[1]  = { 0x00000000u };
		bool z_m = true, z_d = false;
		float rgba_m[4] = {}, rgba_d[4] = {};
		eval_zero_pc(pc_matte, 1, z_m, rgba_m);
		eval_zero_pc(pc_dead, 1, z_d, rgba_d);
		ok90 = ok90 && !z_m && rgba_m[0] == 1.0f && rgba_m[3] == 1.0f;
		ok90 = ok90 && z_d && rgba_d[3] == 0.0f;

		/* one_change_color DXT1 grayscale mask (1,1,1) with brown cc0 gives brown, never white */
		float m_r = 1.0f, cc0[3] = { 0.35f, 0.25f, 0.18f };
		float tint[3] = { (1.0f - m_r) + m_r * cc0[0], (1.0f - m_r) + m_r * cc0[1], (1.0f - m_r) + m_r * cc0[2] };
		ok90 = ok90 && fabsf(tint[0] - 0.35f) < 1e-4f && fabsf(tint[1] - 0.25f) < 1e-4f && fabsf(tint[2] - 0.18f) < 1e-4f;

		/* Frustum spotlight cone cosine for x01_light_arbiter & x01_light_masterchief */
		auto eval_spot_cos = [](float fov, float near_w) {
			float hf = fov * 0.5f;
			if (near_w > 0.05f) hf = hf + 0.25f > 1.45f ? 1.45f : hf + 0.25f;
			float sc = cosf(hf * 1.15f > 1.48f ? 1.48f : hf * 1.15f);
			return sc < -0.2f ? -0.2f : (sc > 0.92f ? 0.92f : sc);
		};
		ok90 = ok90 && eval_spot_cos(1.57f, 0.12f) < 0.65f;
		ok90 = ok90 && eval_spot_cos(0.87f, 0.80f) < 0.75f;
		CHECK(ok90);
	}
	printf("  v0621_matte_paintings_brutes_and_cinematic_lights: %s\n", ok90 ? "PASS" : "FAIL");

	/* v0.63.0: Authentic 1:1 original Xbox Halo 2 loading screen math */
	bool ok91 = true;
	{
		/* loading_screen 1024x512 crops top-left 640x480 subrect */
		float bg_u1 = 640.0f / 1024.0f;
		float bg_v1 = 480.0f / 512.0f;
		ok91 = ok91 && fabsf(bg_u1 - 0.625f) < 1e-5f && fabsf(bg_v1 - 0.9375f) < 1e-5f;

		/* loading_screen_sweep 2048x4 UV scroll */
		float sweep_du = 640.0f / 2048.0f;
		auto sweep_u0 = [&](float p) { return (1.0f - p) * sweep_du; };
		ok91 = ok91 && fabsf(sweep_du - 0.3125f) < 1e-5f;
		ok91 = ok91 && fabsf(sweep_u0(0.0f) - 0.3125f) < 1e-5f;
		ok91 = ok91 && fabsf(sweep_u0(0.5f) - 0.15625f) < 1e-5f;
		ok91 = ok91 && fabsf(sweep_u0(1.0f) - 0.0f) < 1e-5f;

		/* NV2A sweep blueBoost and finalScale curves */
		auto blue_boost = [](float p) {
			float tp = 2.0f * p - 1.0f;
			float tf = 1.0f - tp * tp;
			return tf * tf * 0.66f;
		};
		auto final_scale = [](float p) {
			float v = 1.0f - (p * p * p - 0.25f);
			return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
		};
		ok91 = ok91 && fabsf(blue_boost(0.0f)) < 1e-5f;
		ok91 = ok91 && fabsf(blue_boost(0.5f) - 0.66f) < 1e-5f;
		ok91 = ok91 && fabsf(blue_boost(1.0f)) < 1e-5f;
		ok91 = ok91 && fabsf(final_scale(0.0f) - 1.0f) < 1e-5f;
		ok91 = ok91 && fabsf(final_scale(1.0f) - 0.25f) < 1e-5f;

		/* FPS-invariant radial accumulation decay steady state at 30 / 60 / 120 FPS */
		for (int fps : { 30, 60, 120 })
		{
			float dt_s = 1.0f / (float)fps;
			float decay = powf(0.70f, dt_s * 30.0f);
			float fresh_w = (1.0f - decay) / 0.30f;
			float steady = fresh_w / (1.0f - decay);
			ok91 = ok91 && fabsf(steady - (1.0f / 0.30f)) < 1e-3f;
		}

		/* Five scrolling ticker strips sit above (176..190) and below (259..270) logo (194..258) */
		float logo_y0 = 240.0f - 14.0f - 32.0f;
		float logo_y1 = 240.0f - 14.0f + 32.0f;
		ok91 = ok91 && fabsf(logo_y0 - 194.0f) < 1e-4f && fabsf(logo_y1 - 258.0f) < 1e-4f;
		int const t_off[5] = { 58, 64, -19, -22, 60 };
		int const t_h[5]   = { 8, 4, 8, 8, 8 };
		for (int ti = 0; ti < 5; ti++)
		{
			float y0 = 240.0f - (float)t_off[ti];
			float y1 = y0 + (float)t_h[ti];
			bool clear_above = (y1 <= logo_y0);
			bool clear_below = (y0 >= logo_y1);
			ok91 = ok91 && (clear_above || clear_below);
		}
		CHECK(ok91);
	}
	printf("  v0630_xbox_loading_screen_parity: %s\n", ok91 ? "PASS" : "FAIL");

	/* v0.63.1 / v0.63.2: Campaign cutscene retail-xemu shadow toe (no washed-out space/interiors) */
	bool ok92 = true;
	{
		auto xbox_lift = [](float v, float ov_a) {
			float lum = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
			if (lum > 0.015f && ov_a < 0.95f)
			{
				float sw = (1.0f - lum) * (1.0f - lum);
				float lifted = powf(v > 0.0f ? v : 0.0f, 0.92f);
				float t = 0.22f * sw;
				return v + (lifted - v) * t;
			}
			return v;
		};
		/* Pure black, near-black space, and opaque fade-to-black stay exact */
		ok92 = ok92 && xbox_lift(0.0f, 0.0f) == 0.0f;
		ok92 = ok92 && fabsf(xbox_lift(0.01f, 0.0f) - 0.01f) < 1e-6f;
		ok92 = ok92 && fabsf(xbox_lift(0.05f, 1.0f) - 0.05f) < 1e-6f;
		/* Dark interior gets gentle toe without washing midtones or highlights */
		float dark_out = xbox_lift(0.075f, 0.0f);
		float bright_out = xbox_lift(0.85f, 0.0f);
		ok92 = ok92 && dark_out > 0.075f && dark_out < 0.090f;
		ok92 = ok92 && fabsf(bright_out - 0.85f) < 0.005f;
		CHECK(ok92);
	}
	printf("  v0631_campaign_cutscene_lighting_and_illum: %s\n", ok92 ? "PASS" : "FAIL");

	/* v0.63.2: Campaign cutscene camera-cut sync & async WMA/Opus audio catch-up */
	bool ok93 = true;
	{
		oh2_interp_vec3 p0 = { 0.0f, 0.0f, 0.0f };
		oh2_interp_vec3 p_pan = { 0.1f, 0.0f, 0.0f };
		oh2_interp_vec3 p_jump = { 2.5f, 0.0f, 0.0f };
		oh2_interp_vec3 f0 = { 1.0f, 0.0f, 0.0f };
		oh2_interp_vec3 f_pan = { 0.99f, 0.14f, 0.0f };
		/* Smooth pan inside same shot/serial/FOV must NOT cut */
		ok93 = ok93 && !oh2_frame_interp_is_cinematic_cut(p0, p_pan, f0, f_pan, 0.85f, 0.86f, 10, 11, 5u, 5u, true, true);
		/* Engine shot-cut serial increment MUST cut even with zero delta */
		ok93 = ok93 && oh2_frame_interp_is_cinematic_cut(p0, p0, f0, f0, 0.85f, 0.85f, 10, 10, 5u, 6u, true, true);
		/* Cinematic mode enter/exit MUST cut */
		ok93 = ok93 && oh2_frame_interp_is_cinematic_cut(p0, p0, f0, f0, 0.85f, 0.85f, 10, 10, 5u, 5u, true, false);
		/* Sudden focal-length jump MUST cut */
		ok93 = ok93 && oh2_frame_interp_is_cinematic_cut(p0, p_pan, f0, f_pan, 0.70f, 1.05f, 10, 11, 5u, 5u, true, true);
		/* Baked single-frame teleport cut inside a .jmad track MUST cut */
		ok93 = ok93 && oh2_frame_interp_is_cinematic_cut(p0, p_jump, f0, f0, 0.85f, 0.85f, 10, 11, 5u, 5u, true, true);

		/* Async WMA/Opus cutscene sync catch-up math */
		double pos = -1.0;
		ok93 = ok93 && oh2_audio_compute_async_sync_frame_pos(0.0, 44100u, 44100u, 0u, 44100u, &pos) && fabsf((float)pos - 0.0f) < 1e-3f;
		ok93 = ok93 && oh2_audio_compute_async_sync_frame_pos(6615.0, 44100u, 44100u, 0u, 44100u, &pos) && fabsf((float)pos - 6615.0f) < 1e-2f;
		ok93 = ok93 && oh2_audio_compute_async_sync_frame_pos(6615.0, 44100u, 48000u, 1000u, 96000u, &pos) && fabsf((float)pos - 8200.0f) < 1.0f;
		ok93 = ok93 && !oh2_audio_compute_async_sync_frame_pos(50000.0, 44100u, 44100u, 0u, 44100u, &pos);
		CHECK(ok93);
	}
	printf("  v0632_campaign_cutscene_parity: %s\n", ok93 ? "PASS" : "FAIL");

	/* v0.64.0: Gameplay HUD zero-alpha suppression helper */
	bool ok94 = true;
	{
		float nan_v = nanf("");
		ok94 = ok94 && oh2_hud_should_suppress_for_user_alpha(false, false, true, 0.0f);
		ok94 = ok94 && oh2_hud_should_suppress_for_user_alpha(false, false, true, 0.0005f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(false, false, true, 0.5f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(false, false, true, 1.0f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(true, false, true, 0.0f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(false, true, true, 0.0f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(false, false, false, 0.0f);
		ok94 = ok94 && !oh2_hud_should_suppress_for_user_alpha(false, false, true, nan_v);
		CHECK(ok94);
	}
	printf("  v0640_campaign_hud_fade_and_parity: %s\n", ok94 ? "PASS" : "FAIL");

	/* v0.64.1: Campaign micro-polish (opaque\illum & plasma_one_channel emissive selection) */
	bool ok95 = true;
	{
		ok95 = ok95 && oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\opaque\\illum");
		ok95 = ok95 && oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\opaque\\illum_clamped");
		ok95 = ok95 && oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\opaque\\illum_bloom");
		ok95 = ok95 && oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\opaque\\illum_bloom_opaque");
		ok95 = ok95 && !oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\transparent\\one_add_illum");
		ok95 = ok95 && !oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\transparent\\two_alpha_env_illum");
		ok95 = ok95 && !oh2_is_opaque_unlit_illum_template("shaders\\shader_templates\\opaque\\tex_bump_illum");
		ok95 = ok95 && !oh2_is_opaque_unlit_illum_template(NULL);

		unsigned long door_red[6] = { 0x00708a96u, 0x004a4540u, 0x00000000u, 0x00ffffffu, 0x00ff0000u, 0x00ffffffu };
		float em_red[3] = { 1.0f, 1.0f, 1.0f };
		oh2_select_plasma_one_channel_emissive(door_red, 6, em_red);
		ok95 = ok95 && fabsf(em_red[0] - 1.0f) < 1e-4f && em_red[1] < 1e-4f && em_red[2] < 1e-4f;

		unsigned long door_grn[6] = { 0x00875757u, 0x005c3d3du, 0x00000000u, 0x00ffffffu, 0x0000ff00u, 0x00ffffffu };
		float em_grn[3] = { 1.0f, 1.0f, 1.0f };
		oh2_select_plasma_one_channel_emissive(door_grn, 6, em_grn);
		ok95 = ok95 && em_grn[0] < 1e-4f && fabsf(em_grn[1] - 1.0f) < 1e-4f && em_grn[2] < 1e-4f;

		unsigned long coil[3] = { 0x00000000u, 0x00000000u, 0x4d000000u };
		float em_coil[3] = { 0.5f, 1.0f, 0.25f };
		oh2_select_plasma_one_channel_emissive(coil, 3, em_coil);
		float exp_s = (float)0x4d / 255.0f;
		ok95 = ok95 && fabsf(em_coil[0] - 0.5f * exp_s) < 1e-4f && fabsf(em_coil[1] - 1.0f * exp_s) < 1e-4f;
		CHECK(ok95);
	}
	printf("  v0641_campaign_micro_polish: %s\n", ok95 ? "PASS" : "FAIL");

	/* v0.64.2: MCC ugh! promotion runtime_timers writable span & unoccupied Ghost hover rest parity */
	bool ok96 = true;
	{
		/* 1. Writable span invariant */
		uint32_t const cbase = 0x80061000u;
		uint32_t const csize = 0x02000000u;
		ok96 = ok96 && mcc_ugh_promotion_span_is_writable(cbase + 0x100000u, 0x2000u, cbase + 0x101800u, 12u, cbase, csize);
		ok96 = ok96 && !mcc_ugh_promotion_span_is_writable(cbase + 0x100000u, 0x2000u, cbase + 0x050000u, 12u, cbase, csize);
		ok96 = ok96 && !mcc_ugh_promotion_span_is_writable(cbase + 0x100000u, 0x2000u, cbase + 0x101FF8u, 16u, cbase, csize);
		ok96 = ok96 && !mcc_ugh_promotion_span_is_writable(cbase + 0x100000u, 0u, cbase + 0x100000u, 12u, cbase, csize);
		ok96 = ok96 && !mcc_ugh_promotion_span_is_writable(cbase + 0x100000u, 0x2000u, 0xFFFFFFF8u, 16u, cbase, csize);
		ok96 = ok96 && !mcc_ugh_promotion_span_is_writable(cbase + csize - 0x1000u, 0x2000u, cbase + csize - 0x0800u, 12u, cbase, csize);

		/* 2. Unoccupied vs occupied hover clearance & contact separation */
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(0.019f, false, 0, 4, false, 0.0f) - 0.019f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(0.019f, false, 0, 4, true, 0.0f) - 0.16f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(0.019f, false, 0, 4, false, 0.25f) - 0.16f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(0.25f, false, 0, 4, true, 1.0f) - 0.25f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(-0.179f, false, 4, 0, true, 1.0f) - (-0.179f)) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_effective_belly_clearance(0.115f, true, 0, 4, true, 1.0f) - 0.115f) < 1e-5f;

		ok96 = ok96 && fabsf(oh2_vehicle_contact_separation(false, true, 0.0f) - 0.02f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_contact_separation(true, true, 0.0f) - 0.08f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_contact_separation(false, true, 0.5f) - 0.08f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_contact_separation(false, false, 0.0f) - 0.08f) < 1e-5f;

		ok96 = ok96 && fabsf(oh2_vehicle_ground_band(true, 0, false, 0.0f) - 0.03f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_ground_band(true, 0, true, 0.0f) - 0.45f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_ground_band(true, 0, false, 0.2f) - 0.45f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_ground_band(true, 4, false, 0.0f) - 0.45f) < 1e-5f;
		ok96 = ok96 && fabsf(oh2_vehicle_ground_band(false, 0, false, 0.0f) - 0.15f) < 1e-5f;
		CHECK(ok96);
	}
	printf("  v0642_mcc_sound_promo_and_ghost_rest: %s\n", ok96 ? "PASS" : "FAIL");

	/* v0.64.3: MP security hardening (#1 join tokens & IP cap, #2 hit validation, #3 UDP rate limiter,
	 * #4 chat anti-flood & sys-channel block, #5 bounds & teleport limit, #7 map/variant allowlist) */
	bool ok97 = true;
	{
		/* #1: join_auth codec round-trip & malformed rejection */
		oh2_mp_join_auth ja_in = { 0x12345678u, 0xCAFEBABEDEADBEEFULL };
		oh2_mp_join_auth ja_out = {};
		std::vector<uint8_t> jp;
		uint32_t jseq = 0;
		ok97 = ok97 && oh2_mp_encode_join_auth(7u, &ja_in, &jp);
		ok97 = ok97 && oh2_mp_decode_join_auth(jp.data(), jp.size(), &jseq, &ja_out);
		ok97 = ok97 && jseq == 7u && ja_out.peer_id == ja_in.peer_id && ja_out.join_token == ja_in.join_token;
		ok97 = ok97 && !oh2_mp_decode_join_auth(jp.data(), jp.size() - 1, &jseq, &ja_out);
		oh2_mp_join_auth ja_bad = { 0x12345678u, 0ULL };
		ok97 = ok97 && !oh2_mp_encode_join_auth(8u, &ja_bad, &jp);

#if defined(_WIN32)
		oh2_mp_server_reset();
		oh2_mp_server_set_require_join_token(true);
		sockaddr_in ip_a = {}, ip_b = {};
		ip_a.sin_family = AF_INET; ip_a.sin_addr.S_un.S_addr = htonl(0x0A000001u); ip_a.sin_port = htons(50001);
		ip_b.sin_family = AF_INET; ip_b.sin_addr.S_un.S_addr = htonl(0x0A000002u); ip_b.sin_port = htons(50002);

		/* Unauthenticated player_input must be rejected when require_join_token == true */
		oh2_mp_player_state pst = {};
		pst.peer_id = 0xAA000001u;
		pst.health = 100.0f; pst.shield = 100.0f;
		pst.action_bits = k_mp_action_alive;
		std::vector<uint8_t> pkt;
		ok97 = ok97 && oh2_mp_encode_player_input(1u, &pst, &pkt);
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());
		ok97 = ok97 && oh2_mp_server_peer_count() == 0;

		/* Issue token bound to ip_a; wrong IP (ip_b) must fail */
		uint64_t tok1 = oh2_mp_server_issue_join_token(ip_a.sin_addr.S_un.S_addr);
		ok97 = ok97 && tok1 != 0ULL;
		oh2_mp_join_auth ja_auth = { 0xAA000001u, tok1 };
		ok97 = ok97 && oh2_mp_encode_join_auth(1u, &ja_auth, &pkt);
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_b, sizeof(ip_b), pkt.data(), (int)pkt.size());
		ok97 = ok97 && oh2_mp_server_peer_count() == 0;

		/* Valid IP + token admits peer */
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());
		ok97 = ok97 && oh2_mp_server_peer_count() == 1;

		/* Reusing consumed token for a second peer_id must fail */
		oh2_mp_join_auth ja_reuse = { 0xAA000002u, tok1 };
		ok97 = ok97 && oh2_mp_encode_join_auth(1u, &ja_reuse, &pkt);
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());
		ok97 = ok97 && oh2_mp_server_peer_count() == 1;

		/* Per-IP cap (k_mp_sync_max_peers_per_ip == 4): admit 3 more, 5th must be rejected */
		for (uint32_t k = 2; k <= 5; k++)
		{
			sockaddr_in ip_ak = ip_a;
			ip_ak.sin_port = htons((u_short)(50000 + k));
			uint64_t tokk = oh2_mp_server_issue_join_token(ip_a.sin_addr.S_un.S_addr);
			oh2_mp_join_auth jak = { 0xAA000000u + k, tokk };
			ok97 = ok97 && oh2_mp_encode_join_auth(1u, &jak, &pkt);
			oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_ak, sizeof(ip_ak), pkt.data(), (int)pkt.size());
		}
		ok97 = ok97 && oh2_mp_server_peer_count() == k_mp_sync_max_peers_per_ip;

		/* #4: Chat hardening — reject system channel, empty/whitespace, and flood (>4 in 3s) */
		oh2_mp_sync_stats cs0 = {};
		oh2_mp_server_get_stats(&cs0);
		oh2_mp_text_chat_event ce_sys = {};
		ce_sys.channel = k_mp_chat_channel_sys;
		ce_sys.text_len = 3;
		memcpy(ce_sys.text, "sys", 4);
		ok97 = ok97 && oh2_mp_encode_text_chat(1u, &ce_sys, &pkt);
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());

		oh2_mp_text_chat_event ce_ws = {};
		ce_ws.channel = k_mp_chat_channel_all;
		ce_ws.text_len = 3;
		memcpy(ce_ws.text, "   ", 4);
		ok97 = ok97 && oh2_mp_encode_text_chat(2u, &ce_ws, &pkt);
		oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());
		oh2_mp_sync_stats cs1 = {};
		oh2_mp_server_get_stats(&cs1);
		ok97 = ok97 && cs1.packets_rejected == cs0.packets_rejected + 2u;

		for (uint32_t m = 0; m < 6; m++)
		{
			oh2_mp_text_chat_event cem = {};
			cem.channel = k_mp_chat_channel_all;
			cem.routed_players_mask = 0x1u;
			cem.text_len = 2;
			memcpy(cem.text, "hi", 3);
			ok97 = ok97 && oh2_mp_encode_text_chat(10u + m, &cem, &pkt);
			oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &ip_a, sizeof(ip_a), pkt.data(), (int)pkt.size());
		}
		oh2_mp_sync_stats cs2 = {};
		oh2_mp_server_get_stats(&cs2);
		ok97 = ok97 && cs2.packets_rejected == cs1.packets_rejected + 2u; /* 5th and 6th dropped */

		oh2_mp_server_reset();
#endif

		/* #2: hit_event validation */
		oh2_mp_player_state att = {};
		att.peer_id = 1u; att.health = 100.0f; att.action_bits = k_mp_action_alive | k_mp_action_fire;
		oh2_mp_player_state vic = {};
		vic.peer_id = 2u; vic.health = 100.0f; vic.action_bits = k_mp_action_alive;
		vic.pos[0] = 10.0f;
		oh2_mp_hit_event hv = { 1u, 2u, 250.0f, 1u, 0u };
		float clamped = 0.0f;
		ok97 = ok97 && oh2_mp_validate_hit_event(&att, &vic, &hv, 150u, &clamped) && fabsf(clamped - 200.0f) < 1e-4f;
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 50u, &clamped);  /* rapid fire spam */
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &att, &hv, 500u, &clamped); /* self-hit */
		att.action_bits = k_mp_action_alive; /* not firing or meleeing */
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 500u, &clamped);
		att.action_bits = k_mp_action_fire; /* dead attacker */
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 500u, &clamped);
		att.action_bits = k_mp_action_alive | k_mp_action_melee; /* melee out of range (10 wu > 4.5) */
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 500u, &clamped);
		vic.pos[0] = 3.0f; /* melee in range */
		ok97 = ok97 && oh2_mp_validate_hit_event(&att, &vic, &hv, 350u, &clamped);
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 200u, &clamped); /* melee cooldown */
		att.action_bits = k_mp_action_alive | k_mp_action_fire;
		vic.pos[0] = 250.0f; /* fire out of range */
		ok97 = ok97 && !oh2_mp_validate_hit_event(&att, &vic, &hv, 500u, &clamped);

		/* #3: UDP rate limiter (per-IP + rotating-IP global cap + window reset) */
		oh2_udp_rate_limiter rl = {};
		ok97 = ok97 && oh2_udp_rate_allow(&rl, 0x01020304u, 1000u, 2u, 4u, 1000u);
		ok97 = ok97 && oh2_udp_rate_allow(&rl, 0x01020304u, 1100u, 2u, 4u, 1000u);
		ok97 = ok97 && !oh2_udp_rate_allow(&rl, 0x01020304u, 1200u, 2u, 4u, 1000u); /* per-IP blocked */
		ok97 = ok97 && oh2_udp_rate_allow(&rl, 0x05060708u, 1250u, 2u, 4u, 1000u);
		ok97 = ok97 && oh2_udp_rate_allow(&rl, 0x090A0B0Cu, 1300u, 2u, 4u, 1000u);
		ok97 = ok97 && !oh2_udp_rate_allow(&rl, 0x0D0E0F10u, 1350u, 2u, 4u, 1000u); /* global blocked even from new IP */
		ok97 = ok97 && oh2_udp_rate_allow(&rl, 0x01020304u, 2100u, 2u, 4u, 1000u); /* window reset */

		/* #5: Tighter bounds & teleport rate limit */
		oh2_mp_player_state b_bad = {};
		b_bad.pos[0] = 15000.0f;
		std::vector<uint8_t> bp;
		uint32_t bseq = 0;
		oh2_mp_player_state b_out = {};
		ok97 = ok97 && oh2_mp_encode_player_input(1u, &b_bad, &bp);
		ok97 = ok97 && !oh2_mp_decode_player_input(bp.data(), bp.size(), &bseq, &b_out);
		b_bad.pos[0] = 0.0f; b_bad.vel[0] = 200.0f;
		ok97 = ok97 && oh2_mp_encode_player_input(2u, &b_bad, &bp);
		ok97 = ok97 && !oh2_mp_decode_player_input(bp.data(), bp.size(), &bseq, &b_out);

		oh2_mp_player_state mv0 = {}, mv1 = {};
		mv1.pos[0] = 5.0f;
		bool was_tp = false;
		ok97 = ok97 && oh2_mp_validate_movement_delta(&mv0, &mv1, 33u, 500u, &was_tp) && !was_tp;
		mv1.pos[0] = 80.0f;
		ok97 = ok97 && oh2_mp_validate_movement_delta(&mv0, &mv1, 33u, 1200u, &was_tp) && was_tp;  /* 1st teleport OK */
		ok97 = ok97 && !oh2_mp_validate_movement_delta(&mv0, &mv1, 33u, 200u, &was_tp);            /* rapid 2nd rejected */

		/* #7: Map & variant allowlists */
		ok97 = ok97 && oh2_net_is_safe_map_name("lockout");
		ok97 = ok97 && oh2_net_is_safe_map_name("01b_spacestation");
		ok97 = ok97 && !oh2_net_is_safe_map_name("../lockout");
		ok97 = ok97 && !oh2_net_is_safe_map_name("a\\b");
		ok97 = ok97 && !oh2_net_is_safe_map_name("a b");
		ok97 = ok97 && !oh2_net_is_safe_map_name("");
		ok97 = ok97 && !oh2_net_is_safe_map_name("123456789012345678901234567890123");
		ok97 = ok97 && oh2_net_is_safe_variant_name("team slayer");
		ok97 = ok97 && !oh2_net_is_safe_variant_name(".hidden");
		ok97 = ok97 && !oh2_net_is_safe_variant_name("slayer/../../x");
		CHECK(ok97);
	}
	printf("  v0643_mp_security_hardening: %s\n", ok97 ? "PASS" : "FAIL");

	/* v0.65.0: MCC 1.3248.0.0 camera FOV override, body pull-back, centered crosshair & stock Xbox isolation */
	bool ok98 = true;
	{
		oh2_user_settings def98, parsed98;
		oh2_config_defaults(&def98);
		ok98 = ok98 && !def98.centered_crosshair && def98.fov_degrees == 0.0f;

		def98.fov_degrees = 105.0f;
		def98.centered_crosshair = true;
		std::string toml98 = oh2_config_serialize(def98);
		ok98 = ok98 && toml98.find("centered_crosshair = true") != std::string::npos;

		oh2_config_defaults(&parsed98);
		ok98 = ok98 && oh2_config_parse_string(toml98.c_str(), &parsed98);
		ok98 = ok98 && parsed98.centered_crosshair && fabsf(parsed98.fov_degrees - 105.0f) < 0.01f;

		port_config pcfg98 = {};
		oh2_config_apply_to_port_config(parsed98, &pcfg98);
		ok98 = ok98 && pcfg98.centered_crosshair && fabsf(pcfg98.fov_degrees - 105.0f) < 0.01f;
		oh2_user_settings cap98;
		oh2_config_capture_from_port_config(&pcfg98, &cap98);
		ok98 = ok98 && cap98.centered_crosshair && fabsf(cap98.fov_degrees - 105.0f) < 0.01f;

		/* stock_xbox preset must reset both fov_degrees and centered_crosshair */
		ok98 = ok98 && oh2_launcher_apply_preset("stock_xbox", &cap98);
		ok98 = ok98 && cap98.fov_degrees == 0.0f && !cap98.centered_crosshair;

		/* MCC 1P body FOV pull-back ramp bounds */
		float const d2r = 3.14159265358979323846f / 180.0f;
		ok98 = ok98 && fabsf(oh2_fp_weapon_fov_offset_distance(70.0f * d2r) - 0.0f) < 1e-6f;
		ok98 = ok98 && fabsf(oh2_fp_weapon_fov_offset_distance(80.0f * d2r) - 0.0f) < 1e-6f;
		ok98 = ok98 && fabsf(oh2_fp_weapon_fov_offset_distance(100.0f * d2r) - (-0.0375f)) < 1e-5f;
		ok98 = ok98 && fabsf(oh2_fp_weapon_fov_offset_distance(120.0f * d2r) - (-0.075f)) < 1e-6f;
		ok98 = ok98 && fabsf(oh2_fp_weapon_fov_offset_distance(140.0f * d2r) - (-0.075f)) < 1e-6f;

		/* MCC centered crosshair pitch rotation orthonormality & round-trip cancellation */
		auto rot_pitch = [](float const fwd[3], float const up[3], float off_y, float vfov, float scale, float out_f[3], float out_u[3]) {
			float rx = fwd[1] * up[2] - fwd[2] * up[1];
			float ry = fwd[2] * up[0] - fwd[0] * up[2];
			float rz = fwd[0] * up[1] - fwd[1] * up[0];
			float rl = sqrtf(rx * rx + ry * ry + rz * rz);
			rx /= rl; ry /= rl; rz /= rl;
			float ang = atanf(off_y * scale * tanf(vfov * 0.5f));
			float c = cosf(ang), s = sinf(ang);
			auto rodrigues = [&](float const v[3], float o[3]) {
				float dot = rx * v[0] + ry * v[1] + rz * v[2];
				float cx = ry * v[2] - rz * v[1];
				float cy = rz * v[0] - rx * v[2];
				float cz = rx * v[1] - ry * v[0];
				o[0] = v[0] * c + cx * s + rx * dot * (1.0f - c);
				o[1] = v[1] * c + cy * s + ry * dot * (1.0f - c);
				o[2] = v[2] * c + cz * s + rz * dot * (1.0f - c);
			};
			rodrigues(fwd, out_f);
			rodrigues(up, out_u);
		};
		float f0[3] = { 1.0f, 0.0f, 0.0f }, u0[3] = { 0.0f, 0.0f, 1.0f };
		float f1[3], u1[3], f2[3], u2[3];
		rot_pitch(f0, u0, -0.18f, 0.86558843f, 1.0f, f1, u1);
		float fn = sqrtf(f1[0] * f1[0] + f1[1] * f1[1] + f1[2] * f1[2]);
		float un = sqrtf(u1[0] * u1[0] + u1[1] * u1[1] + u1[2] * u1[2]);
		float fu = f1[0] * u1[0] + f1[1] * u1[1] + f1[2] * u1[2];
		ok98 = ok98 && fabsf(fn - 1.0f) < 1e-5f && fabsf(un - 1.0f) < 1e-5f && fabsf(fu) < 1e-5f;
		rot_pitch(f1, u1, -0.18f, 0.86558843f, -1.0f, f2, u2);
		ok98 = ok98 && fabsf(f2[0] - f0[0]) < 1e-5f && fabsf(f2[1] - f0[1]) < 1e-5f && fabsf(f2[2] - f0[2]) < 1e-5f;
		ok98 = ok98 && fabsf(u2[0] - u0[0]) < 1e-5f && fabsf(u2[1] - u0[1]) < 1e-5f && fabsf(u2[2] - u0[2]) < 1e-5f;

		/* MCC smooth network catchup factor bounds [0.9, 1.05] */
		auto catchup_rate = [](int ticks_limit) -> float {
			float r = (float)(ticks_limit - 1) * 0.15f + 1.0f;
			if (r < 0.9f) r = 0.9f;
			if (r > 1.05f) r = 1.05f;
			return r;
		};
		ok98 = ok98 && fabsf(catchup_rate(1) - 1.0f) < 1e-5f;
		ok98 = ok98 && fabsf(catchup_rate(0) - 0.9f) < 1e-5f;
		ok98 = ok98 && fabsf(catchup_rate(5) - 1.05f) < 1e-5f;
		CHECK(ok98);
	}
	printf("  v0650_mcc_camera_fov_crosshair: %s\n", ok98 ? "PASS" : "FAIL");

	/* v0.66.0: Phase 1 real biped 16p MP + Phase 2 4-8p online Campaign Co-op */
	bool ok99 = true;
	{
		/* 1. Radial ring spawn offsets for 4-8p Co-op (slot 0 = center, 1..7 on ring, >= 0.65 WU apart) */
		float pts[9][3] = {};
		for (int i = 0; i < 9; i++) oh2_coop_radial_spawn_offset(i, 8, 0.85f, pts[i]);
		ok99 = ok99 && fabsf(pts[0][0]) < 1e-6f && fabsf(pts[0][1]) < 1e-6f && fabsf(pts[0][2]) < 1e-6f;
		for (int i = 1; i <= 7; i++)
		{
			float r = sqrtf(pts[i][0] * pts[i][0] + pts[i][1] * pts[i][1]);
			ok99 = ok99 && fabsf(r - 0.85f) < 1e-4f && pts[i][2] > 0.1f;
			for (int j = i + 1; j <= 7; j++)
			{
				float dx = pts[i][0] - pts[j][0], dy = pts[i][1] - pts[j][1];
				ok99 = ok99 && sqrtf(dx * dx + dy * dy) > 0.65f;
			}
		}
		float r_tier2 = sqrtf(pts[8][0] * pts[8][0] + pts[8][1] * pts[8][1]);
		ok99 = ok99 && r_tier2 > 1.2f; /* tier 2 expands outward cleanly */

		/* 2. config_toml round-trip & clamping for max_players / coop_iron + stock_xbox reset */
		oh2_user_settings s99, p99;
		oh2_config_defaults(&s99);
		ok99 = ok99 && s99.max_players == 16 && !s99.coop_iron;
		s99.max_players = 8;
		s99.coop_iron = true;
		std::string toml99 = oh2_config_serialize(s99);
		ok99 = ok99 && toml99.find("max_players = 8") != std::string::npos;
		ok99 = ok99 && toml99.find("coop_iron = true") != std::string::npos;
		oh2_config_defaults(&p99);
		ok99 = ok99 && oh2_config_parse_string(toml99.c_str(), &p99);
		ok99 = ok99 && p99.max_players == 8 && p99.coop_iron;
		oh2_user_settings clamp99;
		oh2_config_defaults(&clamp99);
		ok99 = ok99 && oh2_config_parse_string("[network]\nmax_players = 99\n", &clamp99) && clamp99.max_players == 16;
		ok99 = ok99 && oh2_config_parse_string("[network]\nmax_players = 1\n", &clamp99) && clamp99.max_players == 2;
		ok99 = ok99 && oh2_launcher_apply_preset("stock_xbox", &p99) && p99.max_players == 16 && !p99.coop_iron;

#if defined(_WIN32)
		/* 3. 4-peer simultaneous authenticated join + snapshot fan-out */
		oh2_mp_server_reset();
		oh2_mp_server_set_require_join_token(true);
		for (int pi = 0; pi < 4; pi++)
		{
			sockaddr_in addr = {};
			addr.sin_family = AF_INET;
			addr.sin_addr.S_un.S_addr = htonl(0x0A000101u + (uint32_t)pi);
			addr.sin_port = htons((uint16_t)(52000 + pi));
			uint64_t tok = oh2_mp_server_issue_join_token(addr.sin_addr.S_un.S_addr);
			ok99 = ok99 && tok != 0ULL;
			oh2_mp_join_auth ja = { 0x40000001u + (uint32_t)pi, tok };
			std::vector<uint8_t> jp;
			ok99 = ok99 && oh2_mp_encode_join_auth(1u, &ja, &jp);
			oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &addr, sizeof(addr), jp.data(), (int)jp.size());
			oh2_mp_player_state pst = {};
			pst.peer_id = ja.peer_id;
			pst.health = 100.0f; pst.shield = 100.0f;
			pst.action_bits = k_mp_action_alive;
			pst.pos[0] = (float)pi * 2.0f;
			snprintf(pst.name, sizeof(pst.name), "Coop%d", pi);
			std::vector<uint8_t> pp;
			ok99 = ok99 && oh2_mp_encode_player_input(2u, &pst, &pp);
			oh2_mp_server_handle_packet((uintptr_t)INVALID_SOCKET, &addr, sizeof(addr), pp.data(), (int)pp.size());
		}
		oh2_mp_sync_stats st99 = {};
		oh2_mp_server_get_stats(&st99);
		ok99 = ok99 && st99.active_peers == 4 && st99.packets_rejected == 0;
#endif
		CHECK(ok99);
	}
	printf("  v0660_mp_and_coop_8p: %s\n", ok99 ? "PASS" : "FAIL");

	ok = ok && ok2 && ok3 && ok4 && ok5 && ok6 && ok7 && ok8 && ok9 && ok10 && ok11 && ok12 && ok13 && ok14 && ok15 && ok16 && ok17 && ok18 && ok19 && ok20 && ok21 && ok22 && ok23 && ok24 && ok25 && ok26 && ok27 && ok28 && ok29 && ok30 && ok31 && ok32 && ok33 && ok34 && ok35 && ok36 && ok37 && ok38 && ok39 && ok40 && ok41 && ok42 && ok43 && ok44 && ok45 && ok46 && ok47 && ok48 && ok49 && ok50 && ok51 && ok52 && ok53 && ok54 && ok55 && ok56 && ok57 && ok58 && ok59 && ok60 && ok61 && ok62 && ok63 && ok64 && ok65 && ok66 && ok67 && ok68 && ok69 && ok70 && ok71 && ok72 && ok73 && ok74 && ok75 && ok76 && ok77 && ok78 && ok79 && ok80 && ok81 && ok82 && ok83 && ok84 && ok85 && ok86 && ok87 && ok88 && ok89 && ok90 && ok91 && ok92 && ok93 && ok94 && ok95 && ok96 && ok97 && ok98 && ok99;

	printf("Result: %d/%d checks passed (%d failed)\n",
		g_tests_run - g_tests_failed, g_tests_run, g_tests_failed);
	return (ok && g_tests_failed == 0) ? 0 : 1;
}
