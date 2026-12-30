#include "config_toml.h"
#include "port/port_runtime.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

namespace {

std::string trim_ws(std::string const &s)
{
	size_t a = 0;
	while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
	size_t b = s.size();
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
	return s.substr(a, b - a);
}

std::string strip_comment(std::string const &line)
{
	bool in_quote = false;
	for (size_t i = 0; i < line.size(); i++)
	{
		char c = line[i];
		if (c == '\\' && in_quote && i + 1 < line.size()) { i++; continue; }
		if (c == '"') in_quote = !in_quote;
		else if (c == '#' && !in_quote) return line.substr(0, i);
	}
	return line;
}

std::string unquote_toml(std::string const &raw)
{
	if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
	{
		std::string out;
		out.reserve(raw.size() - 2);
		for (size_t i = 1; i + 1 < raw.size(); i++)
		{
			if (raw[i] == '\\' && i + 2 < raw.size())
			{
				char n = raw[++i];
				if (n == 'n') out.push_back('\n');
				else if (n == 'r') out.push_back('\r');
				else if (n == 't') out.push_back('\t');
				else out.push_back(n);
			}
			else
			{
				out.push_back(raw[i]);
			}
		}
		return out;
	}
	return raw;
}

std::string escape_toml(char const *s)
{
	if (!s) return "";
	std::string out;
	for (size_t i = 0; s[i]; i++)
	{
		char c = s[i];
		if (c == '\\' || c == '"') { out.push_back('\\'); out.push_back(c); }
		else if (c == '\n') out += "\\n";
		else if (c == '\r') out += "\\r";
		else if (c == '\t') out += "\\t";
		else out.push_back(c);
	}
	return out;
}

bool parse_bool(std::string const &v, bool *out)
{
	if (v == "true" || v == "1" || v == "yes") { *out = true; return true; }
	if (v == "false" || v == "0" || v == "no") { *out = false; return true; }
	return false;
}

float clamp_f(float v, float lo, float hi)
{
	if (!(v == v)) return lo;
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

void copy_str(char *dst, size_t dst_sz, std::string const &src)
{
	if (!dst || dst_sz == 0) return;
	size_t n = src.size() < dst_sz - 1 ? src.size() : dst_sz - 1;
	if (n > 0) memcpy(dst, src.data(), n);
	dst[n] = '\0';
}

void clamp_settings(oh2_user_settings *s)
{
	if (!s) return;
	if (s->width < 320 || s->width > 7680) s->width = 1280;
	if (s->height < 240 || s->height > 4320) s->height = 720;
	if (s->fov_degrees != 0.0f) s->fov_degrees = clamp_f(s->fov_degrees, 55.0f, 120.0f);
	if (s->fps_cap <= 0) s->fps_cap = 0;
	else if (s->fps_cap < 30) s->fps_cap = 30;
	else if (s->fps_cap > 500) s->fps_cap = 500;
	s->fps_mode = (s->fps_cap == 60 || (s->fps_cap != 30 && s->frame_interpolation)) ? 60 : 30;
	s->mouse_sensitivity = clamp_f(s->mouse_sensitivity, 0.1f, 5.0f);
	s->master_volume = clamp_f(s->master_volume, 0.0f, 1.0f);
	if (!s->player_name[0]) copy_str(s->player_name, sizeof(s->player_name), "Spartan");
	if (strcmp(s->network_compat_mode, "profile") != 0)
		copy_str(s->network_compat_mode, sizeof(s->network_compat_mode), "retail");
	if (s->max_players < 2) s->max_players = 2;
	else if (s->max_players > 16) s->max_players = 16;
	for (int i = 0; i < k_oh2_controller_slot_count; i++)
	{
		oh2_controller_bindings_clamp(&s->controller_bindings[i]);
	}
}

} // namespace

void oh2_config_defaults(oh2_user_settings *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	out->width = 1280;
	out->height = 720;
	out->fullscreen = false;
	out->vsync = true;
	out->fps_cap = 30;
	out->frame_interpolation = false;
	out->fps_mode = 30;
	out->fov_degrees = 0.0f;
	out->centered_crosshair = false;
	out->mouse_sensitivity = 1.0f;
	out->invert_y = false;
	out->raw_mouse_aim = true;
	out->master_volume = 1.0f;
	out->mute = false;
	copy_str(out->player_name, sizeof(out->player_name), "Spartan");
	copy_str(out->network_compat_mode, sizeof(out->network_compat_mode), "retail");
	out->listen_port = 0;
	out->max_players = 16;
	out->coop_iron = false;
	out->master_network_version = 0;
	out->live_population_share = true;
	out->utility_drive_cache = true;
	out->tu15_mp_balance = true;
	out->classic_superbounce = false;
	out->debug_console = false;
	oh2_kbm_bindings_defaults(&out->kbm_bindings);
	for (int i = 0; i < k_oh2_controller_slot_count; i++)
	{
		oh2_controller_bindings_defaults(&out->controller_bindings[i]);
	}
}

bool oh2_config_parse_string(char const *toml_text, oh2_user_settings *io_settings)
{
	if (!toml_text || !io_settings) return false;
	bool saw_fps_cap = false;
	bool saw_interp = false;
	std::string section;
	char const *p = toml_text;
	while (*p)
	{
		char const *eol = p;
		while (*eol && *eol != '\n') eol++;
		std::string line(p, (size_t)(eol - p));
		p = (*eol == '\n') ? (eol + 1) : eol;

		line = trim_ws(strip_comment(line));
		if (line.empty()) continue;

		if (line.front() == '[' && line.back() == ']' && line.size() >= 3)
		{
			section = trim_ws(line.substr(1, line.size() - 2));
			continue;
		}

		size_t eq = line.find('=');
		if (eq == std::string::npos) continue; /* skip malformed line safely */
		std::string key = trim_ws(line.substr(0, eq));
		std::string val_raw = trim_ws(line.substr(eq + 1));
		if (key.empty() || val_raw.empty()) continue;
		std::string val = unquote_toml(val_raw);

		if (section == "video")
		{
			if (key == "width") io_settings->width = atoi(val.c_str());
			else if (key == "height") io_settings->height = atoi(val.c_str());
			else if (key == "fullscreen") parse_bool(val, &io_settings->fullscreen);
			else if (key == "vsync") parse_bool(val, &io_settings->vsync);
			else if (key == "fps_cap") { io_settings->fps_cap = atoi(val.c_str()); saw_fps_cap = true; }
			else if (key == "frame_interpolation") { parse_bool(val, &io_settings->frame_interpolation); saw_interp = true; }
			else if (key == "fps_mode")
			{
				int fm = atoi(val.c_str());
				io_settings->fps_mode = (fm == 60) ? 60 : 30;
				if (!saw_fps_cap) io_settings->fps_cap = io_settings->fps_mode;
				if (!saw_interp && fm == 60) io_settings->frame_interpolation = true;
			}
			else if (key == "fov_degrees") io_settings->fov_degrees = (float)atof(val.c_str());
			else if (key == "centered_crosshair") parse_bool(val, &io_settings->centered_crosshair);
		}
		else if (section == "input")
		{
			if (key == "mouse_sensitivity") io_settings->mouse_sensitivity = (float)atof(val.c_str());
			else if (key == "invert_y") parse_bool(val, &io_settings->invert_y);
			else if (key == "raw_mouse_aim") parse_bool(val, &io_settings->raw_mouse_aim);
		}
		else if (section == "audio")
		{
			if (key == "master_volume") io_settings->master_volume = (float)atof(val.c_str());
			else if (key == "mute") parse_bool(val, &io_settings->mute);
		}
		else if (section == "network")
		{
			if (key == "master_url") copy_str(io_settings->master_url, sizeof(io_settings->master_url), val);
			else if (key == "master_key") copy_str(io_settings->master_key, sizeof(io_settings->master_key), val);
			else if (key == "ares_url") copy_str(io_settings->ares_url, sizeof(io_settings->ares_url), val);
			else if (key == "ares_peer_id") copy_str(io_settings->ares_peer_id, sizeof(io_settings->ares_peer_id), val);
			else if (key == "player_name") copy_str(io_settings->player_name, sizeof(io_settings->player_name), val);
			else if (key == "network_compat_mode")
			{
				if (val == "profile") copy_str(io_settings->network_compat_mode, sizeof(io_settings->network_compat_mode), "profile");
				else copy_str(io_settings->network_compat_mode, sizeof(io_settings->network_compat_mode), "retail");
			}
			else if (key == "listen_port")
			{
				int prt = atoi(val.c_str());
				if (prt >= 0 && prt <= 65535) io_settings->listen_port = (uint16_t)prt;
			}
			else if (key == "max_players")
			{
				io_settings->max_players = atoi(val.c_str());
			}
			else if (key == "coop_iron")
			{
				parse_bool(val, &io_settings->coop_iron);
			}
			else if (key == "master_network_version")
			{
				int mv = atoi(val.c_str());
				if (mv >= 0 && mv <= 65535) io_settings->master_network_version = (uint16_t)mv;
			}
			else if (key == "live_population_share") parse_bool(val, &io_settings->live_population_share);
		}
		else if (section == "content")
		{
			if (key == "mcc_dir") copy_str(io_settings->mcc_dir, sizeof(io_settings->mcc_dir), val);
			else if (key == "vista_dir") copy_str(io_settings->vista_dir, sizeof(io_settings->vista_dir), val);
			else if (key == "iso_path") copy_str(io_settings->iso_path, sizeof(io_settings->iso_path), val);
			else if (key == "game_dir") copy_str(io_settings->game_dir, sizeof(io_settings->game_dir), val);
			else if (key == "ffmpeg_path") copy_str(io_settings->ffmpeg_path, sizeof(io_settings->ffmpeg_path), val);
			else if (key == "utility_drive_cache") parse_bool(val, &io_settings->utility_drive_cache);
			else if (key == "tu15_mp_balance") parse_bool(val, &io_settings->tu15_mp_balance);
		}
		else if (section == "physics")
		{
			if (key == "classic_superbounce") parse_bool(val, &io_settings->classic_superbounce);
		}
		else if (section == "debug")
		{
			if (key == "debug_console") parse_bool(val, &io_settings->debug_console);
		}
		else if (section == "bindings.kbm")
		{
			int act = oh2_bind_action_from_key(key.c_str());
			if (act >= 0 && act < k_oh2_bind_action_count)
			{
				oh2_parse_binding_pair(val.c_str(),
					&io_settings->kbm_bindings.primary[act],
					&io_settings->kbm_bindings.secondary[act]);
			}
		}
		else if (section.compare(0, 20, "bindings.controller_") == 0 && section.size() == 21)
		{
			int cidx = section[20] - '0';
			if (cidx >= 0 && cidx < k_oh2_controller_slot_count)
			{
				oh2_controller_bindings &cb = io_settings->controller_bindings[cidx];
				if (key == "swap_sticks") parse_bool(val, &cb.swap_sticks);
				else if (key == "swap_triggers") parse_bool(val, &cb.swap_triggers);
				else if (key == "invert_y_override") parse_bool(val, &cb.invert_y_override);
				else if (key == "stick_deadzone") cb.stick_deadzone = atoi(val.c_str());
				else if (key.compare(0, 4, "map_") == 0)
				{
					int phys = oh2_pad_btn_from_name(key.c_str() + 4);
					int logi = oh2_pad_btn_from_name(val.c_str());
					if (phys >= 0 && logi >= 0) cb.button_map[phys] = (uint8_t)logi;
				}
			}
		}
	}
	clamp_settings(io_settings);
	return true;
}

std::string oh2_config_serialize(oh2_user_settings const &in)
{
	oh2_user_settings s = in;
	clamp_settings(&s);
	char buf[4096];
	snprintf(buf, sizeof(buf),
		"# FaberH2 Native Configuration (fork of OpenCommunityEdition/halo2; defaults preserve stock Xbox behavior)\n\n"
		"[video]\n"
		"width = %d\n"
		"height = %d\n"
		"fullscreen = %s\n"
		"vsync = %s\n"
		"fps_cap = %d\n"
		"frame_interpolation = %s\n"
		"fps_mode = %d\n"
		"fov_degrees = %.1f\n"
		"centered_crosshair = %s\n\n"
		"[input]\n"
		"mouse_sensitivity = %.2f\n"
		"invert_y = %s\n"
		"raw_mouse_aim = %s\n\n"
		"[audio]\n"
		"master_volume = %.2f\n"
		"mute = %s\n\n"
		"[network]\n"
		"master_url = \"%s\"\n"
		"master_key = \"%s\"\n"
		"ares_url = \"%s\"\n"
		"ares_peer_id = \"%s\"\n"
		"player_name = \"%s\"\n"
		"network_compat_mode = \"%s\"\n"
		"listen_port = %u\n"
		"max_players = %d\n"
		"coop_iron = %s\n"
		"master_network_version = %u\n"
		"live_population_share = %s\n\n"
		"[content]\n"
		"mcc_dir = \"%s\"\n"
		"vista_dir = \"%s\"\n"
		"iso_path = \"%s\"\n"
		"game_dir = \"%s\"\n"
		"ffmpeg_path = \"%s\"\n"
		"utility_drive_cache = %s\n"
		"tu15_mp_balance = %s\n\n"
		"[physics]\n"
		"classic_superbounce = %s\n\n"
		"[debug]\n"
		"debug_console = %s\n",
		s.width, s.height,
		s.fullscreen ? "true" : "false",
		s.vsync ? "true" : "false",
		s.fps_cap,
		s.frame_interpolation ? "true" : "false",
		s.fps_mode,
		s.fov_degrees,
		s.centered_crosshair ? "true" : "false",
		s.mouse_sensitivity,
		s.invert_y ? "true" : "false",
		s.raw_mouse_aim ? "true" : "false",
		s.master_volume,
		s.mute ? "true" : "false",
		escape_toml(s.master_url).c_str(),
		escape_toml(s.master_key).c_str(),
		escape_toml(s.ares_url).c_str(),
		escape_toml(s.ares_peer_id).c_str(),
		escape_toml(s.player_name).c_str(),
		escape_toml(s.network_compat_mode).c_str(),
		(unsigned)s.listen_port,
		s.max_players,
		s.coop_iron ? "true" : "false",
		(unsigned)s.master_network_version,
		s.live_population_share ? "true" : "false",
		escape_toml(s.mcc_dir).c_str(),
		escape_toml(s.vista_dir).c_str(),
		escape_toml(s.iso_path).c_str(),
		escape_toml(s.game_dir).c_str(),
		escape_toml(s.ffmpeg_path).c_str(),
		s.utility_drive_cache ? "true" : "false",
		s.tu15_mp_balance ? "true" : "false",
		s.classic_superbounce ? "true" : "false",
		s.debug_console ? "true" : "false");

	std::string out(buf);
	out += "\n[bindings.kbm]\n";
	for (int i = 0; i < k_oh2_bind_action_count; i++)
	{
		char pair[96];
		oh2_format_binding_pair(s.kbm_bindings.primary[i], s.kbm_bindings.secondary[i], pair, sizeof(pair));
		char line[160];
		snprintf(line, sizeof(line), "%s = \"%s\"\n", oh2_bind_action_key(i), pair);
		out += line;
	}

	for (int c = 0; c < k_oh2_controller_slot_count; c++)
	{
		oh2_controller_bindings const &cb = s.controller_bindings[c];
		if (oh2_controller_bindings_is_default(cb)) continue;
		char hdr[64];
		snprintf(hdr, sizeof(hdr), "\n[bindings.controller_%d]\n", c);
		out += hdr;
		char line[128];
		snprintf(line, sizeof(line),
			"swap_sticks = %s\nswap_triggers = %s\ninvert_y_override = %s\nstick_deadzone = %d\n",
			cb.swap_sticks ? "true" : "false",
			cb.swap_triggers ? "true" : "false",
			cb.invert_y_override ? "true" : "false",
			cb.stick_deadzone);
		out += line;
		for (int b = 0; b < k_oh2_pad_btn_count; b++)
		{
			if (cb.button_map[b] != (uint8_t)b)
			{
				snprintf(line, sizeof(line), "map_%s = \"%s\"\n",
					oh2_pad_btn_name(b), oh2_pad_btn_name((int)cb.button_map[b]));
				out += line;
			}
		}
	}
	return out;
}

bool oh2_config_load_file(char const *path, oh2_user_settings *io_settings)
{
	if (!path || !path[0] || !io_settings) return false;
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz < 0 || sz > 256 * 1024) { fclose(f); return false; }
	std::string buf((size_t)sz, '\0');
	if (sz > 0)
	{
		size_t got = fread(&buf[0], 1, (size_t)sz, f);
		buf.resize(got);
	}
	fclose(f);
	return oh2_config_parse_string(buf.c_str(), io_settings);
}

bool oh2_config_save_file(char const *path, oh2_user_settings const &s)
{
	if (!path || !path[0]) return false;
	std::string text = oh2_config_serialize(s);
	FILE *f = fopen(path, "wb");
	if (!f) return false;
	size_t wrote = fwrite(text.data(), 1, text.size(), f);
	fclose(f);
	return wrote == text.size();
}

void oh2_config_apply_to_port_config(oh2_user_settings const &s, port_config *cfg)
{
	if (!cfg) return;
	cfg->window_width = (s.width >= 320 && s.width <= 7680) ? s.width : 1280;
	cfg->window_height = (s.height >= 240 && s.height <= 4320) ? s.height : 720;
	cfg->fullscreen = s.fullscreen;
	cfg->vsync = s.vsync;
	cfg->fps_cap = (s.fps_cap <= 0) ? 0 : (s.fps_cap < 30 ? 30 : (s.fps_cap > 500 ? 500 : s.fps_cap));
	cfg->frame_interpolation = s.frame_interpolation;
	cfg->fov_degrees = s.fov_degrees;
	cfg->centered_crosshair = s.centered_crosshair;
	cfg->fps_mode = (cfg->fps_cap == 60 || (cfg->fps_cap != 30 && cfg->frame_interpolation)) ? 60 : 30;
	cfg->mouse_sensitivity = s.mouse_sensitivity;
	cfg->invert_y = s.invert_y;
	cfg->raw_mouse_aim = s.raw_mouse_aim;
	cfg->master_volume = s.master_volume;
	cfg->audio_mute = s.mute;
	cfg->debug_console = s.debug_console;
	if (!cfg->master_url[0] && s.master_url[0]) copy_str(cfg->master_url, sizeof(cfg->master_url), s.master_url);
	if (!cfg->master_key[0] && s.master_key[0]) copy_str(cfg->master_key, sizeof(cfg->master_key), s.master_key);
	if (!cfg->ares_url[0] && s.ares_url[0]) copy_str(cfg->ares_url, sizeof(cfg->ares_url), s.ares_url);
	if (!cfg->ares_peer_id[0] && s.ares_peer_id[0]) copy_str(cfg->ares_peer_id, sizeof(cfg->ares_peer_id), s.ares_peer_id);
	if (!cfg->player_name[0] && s.player_name[0]) copy_str(cfg->player_name, sizeof(cfg->player_name), s.player_name);
	cfg->network_compat_mode = (strcmp(s.network_compat_mode, "profile") == 0) ? 1 : 0;
	if (cfg->listen_port == 0 && s.listen_port != 0) cfg->listen_port = s.listen_port;
	cfg->max_players = (s.max_players >= 2 && s.max_players <= 16) ? s.max_players : 16;
	cfg->coop_iron = s.coop_iron;
	if (cfg->master_network_version == 0 && s.master_network_version != 0) cfg->master_network_version = s.master_network_version;
	cfg->live_population_share = s.live_population_share;
	if (!cfg->mcc_dir[0] && s.mcc_dir[0]) copy_str(cfg->mcc_dir, sizeof(cfg->mcc_dir), s.mcc_dir);
	if (!cfg->vista_dir[0] && s.vista_dir[0]) copy_str(cfg->vista_dir, sizeof(cfg->vista_dir), s.vista_dir);
	if (!cfg->iso_path[0] && s.iso_path[0]) copy_str(cfg->iso_path, sizeof(cfg->iso_path), s.iso_path);
	if (!cfg->game_dir[0] && s.game_dir[0]) copy_str(cfg->game_dir, sizeof(cfg->game_dir), s.game_dir);
	if (!cfg->ffmpeg_path[0] && s.ffmpeg_path[0]) copy_str(cfg->ffmpeg_path, sizeof(cfg->ffmpeg_path), s.ffmpeg_path);
	cfg->utility_drive_cache = s.utility_drive_cache;
	cfg->tu15_mp_balance = s.tu15_mp_balance;
	cfg->classic_superbounce = s.classic_superbounce;
	cfg->kbm_bindings = s.kbm_bindings;
	for (int i = 0; i < k_oh2_controller_slot_count; i++)
	{
		cfg->controller_bindings[i] = s.controller_bindings[i];
	}
}

void oh2_config_capture_from_port_config(port_config const *cfg, oh2_user_settings *out)
{
	if (!cfg || !out) return;
	oh2_config_defaults(out);
	out->width = (cfg->window_width >= 320) ? cfg->window_width : 1280;
	out->height = (cfg->window_height >= 240) ? cfg->window_height : 720;
	out->fullscreen = cfg->fullscreen;
	out->vsync = cfg->vsync;
	out->fps_cap = cfg->fps_cap;
	out->frame_interpolation = cfg->frame_interpolation;
	out->fov_degrees = cfg->fov_degrees;
	out->centered_crosshair = cfg->centered_crosshair;
	out->fps_mode = (cfg->fps_cap == 60 || (cfg->fps_cap != 30 && cfg->frame_interpolation)) ? 60 : 30;
	out->mouse_sensitivity = cfg->mouse_sensitivity;
	out->invert_y = cfg->invert_y;
	out->raw_mouse_aim = cfg->raw_mouse_aim;
	out->master_volume = cfg->master_volume;
	out->mute = cfg->audio_mute;
	out->debug_console = cfg->debug_console;
	copy_str(out->master_url, sizeof(out->master_url), cfg->master_url);
	copy_str(out->master_key, sizeof(out->master_key), cfg->master_key);
	copy_str(out->ares_url, sizeof(out->ares_url), cfg->ares_url);
	copy_str(out->ares_peer_id, sizeof(out->ares_peer_id), cfg->ares_peer_id);
	copy_str(out->player_name, sizeof(out->player_name), cfg->player_name);
	copy_str(out->network_compat_mode, sizeof(out->network_compat_mode), cfg->network_compat_mode == 1 ? "profile" : "retail");
	out->listen_port = cfg->listen_port;
	out->max_players = (cfg->max_players >= 2 && cfg->max_players <= 16) ? cfg->max_players : 16;
	out->coop_iron = cfg->coop_iron;
	out->master_network_version = cfg->master_network_version;
	out->live_population_share = cfg->live_population_share;
	copy_str(out->mcc_dir, sizeof(out->mcc_dir), cfg->mcc_dir);
	copy_str(out->vista_dir, sizeof(out->vista_dir), cfg->vista_dir);
	copy_str(out->iso_path, sizeof(out->iso_path), cfg->iso_path);
	copy_str(out->game_dir, sizeof(out->game_dir), cfg->game_dir);
	copy_str(out->ffmpeg_path, sizeof(out->ffmpeg_path), cfg->ffmpeg_path);
	out->utility_drive_cache = cfg->utility_drive_cache;
	out->tu15_mp_balance = cfg->tu15_mp_balance;
	out->classic_superbounce = cfg->classic_superbounce;
	out->kbm_bindings = cfg->kbm_bindings;
	for (int i = 0; i < k_oh2_controller_slot_count; i++)
	{
		out->controller_bindings[i] = cfg->controller_bindings[i];
	}
	clamp_settings(out);
}
