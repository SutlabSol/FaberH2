#include "launcher_logic.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static bool file_exists_local(std::string const &path)
{
#ifdef _WIN32
	DWORD attrs = GetFileAttributesA(path.c_str());
	return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
#else
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fclose(f);
	return true;
#endif
}

static bool dir_exists_local(std::string const &path)
{
#ifdef _WIN32
	DWORD attrs = GetFileAttributesA(path.c_str());
	return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
	(void)path;
	return false;
#endif
}

static std::string quote_arg(char const *s)
{
	std::string out("\"");
	if (s)
	{
		size_t bs = 0;
		for (size_t i = 0; s[i]; i++)
		{
			char c = s[i];
			if (c == '\r' || c == '\n') continue;
			if (c == '\\')
			{
				bs++;
			}
			else if (c == '"')
			{
				out.append(bs * 2 + 1, '\\');
				out.push_back('"');
				bs = 0;
			}
			else
			{
				if (bs > 0) out.append(bs, '\\');
				out.push_back(c);
				bs = 0;
			}
		}
		if (bs > 0) out.append(bs * 2, '\\');
	}
	out.push_back('"');
	return out;
}

std::string oh2_launcher_build_args(oh2_launch_options const &opts, oh2_user_settings const &settings)
{
	std::string args;
	if (opts.config_path[0])
	{
		args += "--config " + quote_arg(opts.config_path);
	}
	if (settings.game_dir[0])
	{
		if (!args.empty()) args += " ";
		args += "--game-dir " + quote_arg(settings.game_dir);
	}
	else if (settings.mcc_dir[0])
	{
		if (!args.empty()) args += " ";
		args += "--mcc-dir " + quote_arg(settings.mcc_dir);
	}
	else if (settings.vista_dir[0])
	{
		if (!args.empty()) args += " ";
		args += "--vista-dir " + quote_arg(settings.vista_dir);
	}
	if (opts.initial_map[0] && strcmp(opts.initial_map, "mainmenu") != 0)
	{
		if (!args.empty()) args += " ";
		args += "--map " + quote_arg(opts.initial_map);
		bool is_sp = (opts.initial_map[0] >= '0' && opts.initial_map[0] <= '9' &&
		              opts.initial_map[1] >= '0' && opts.initial_map[1] <= '9');
		if (is_sp)
		{
			int d = opts.difficulty;
			if (d < 0 || d > 3) d = 1;
			char dbuf[16];
			snprintf(dbuf, sizeof(dbuf), " --difficulty %d", d);
			args += dbuf;
		}
		else if (opts.variant[0])
		{
			args += " --variant " + quote_arg(opts.variant);
		}
	}
	return args;
}

oh2_content_status oh2_launcher_probe_content(oh2_user_settings const &settings)
{
	oh2_content_status st = {};
	if (settings.game_dir[0])
	{
		std::string base(settings.game_dir);
		st.has_xbox_game_dir =
			file_exists_local(base + "\\maps\\mainmenu.map") &&
			file_exists_local(base + "\\maps\\shared.map");
	}
	if (settings.mcc_dir[0])
	{
		std::string base(settings.mcc_dir);
		st.has_mcc_dir =
			dir_exists_local(base) &&
			(dir_exists_local(base + "\\h2_maps_win64_dx11") ||
			 file_exists_local(base + "\\maps\\mainmenu.map"));
	}
	if (settings.vista_dir[0])
	{
		std::string base(settings.vista_dir);
		st.has_vista_dir =
			dir_exists_local(base) &&
			(file_exists_local(base + "\\maps\\mainmenu.map") ||
			 file_exists_local(base + "\\halo2.exe"));
	}
	return st;
}

void oh2_launcher_default_paths(
	char const *exe_dir,
	char *out_config_path, size_t out_config_sz,
	char *out_default_game_dir, size_t out_game_dir_sz)
{
	char const *base = (exe_dir && exe_dir[0]) ? exe_dir : ".";
	if (out_config_path && out_config_sz > 0)
	{
		snprintf(out_config_path, out_config_sz, "%s\\openh2_user_data\\config.toml", base);
	}
	if (out_default_game_dir && out_game_dir_sz > 0)
	{
		snprintf(out_default_game_dir, out_game_dir_sz, "%s\\game_data", base);
	}
}

bool oh2_launcher_apply_preset(char const *preset_name, oh2_user_settings *io_settings)
{
	if (!preset_name || !io_settings) return false;
	if (strcmp(preset_name, "stock_xbox") == 0)
	{
		/* Preserve user content paths & player name while resetting all desktop options to stock Xbox. */
		char game_dir[512], mcc_dir[512], vista_dir[512], player[64];
		memcpy(game_dir, io_settings->game_dir, sizeof(game_dir));
		memcpy(mcc_dir, io_settings->mcc_dir, sizeof(mcc_dir));
		memcpy(vista_dir, io_settings->vista_dir, sizeof(vista_dir));
		memcpy(player, io_settings->player_name, sizeof(player));
		oh2_config_defaults(io_settings);
		memcpy(io_settings->game_dir, game_dir, sizeof(game_dir));
		memcpy(io_settings->mcc_dir, mcc_dir, sizeof(mcc_dir));
		memcpy(io_settings->vista_dir, vista_dir, sizeof(vista_dir));
		memcpy(io_settings->player_name, player, sizeof(player));
		return true;
	}
	return false;
}
