#ifndef __OPENH2_LAUNCHER_LOGIC_H__
#define __OPENH2_LAUNCHER_LOGIC_H__
#pragma once

#include <string>
#include "../config/config_toml.h"

struct oh2_launch_options
{
	char config_path[512];
	char exe_dir[512];
	char initial_map[64];  /* empty = stock mainmenu */
	int difficulty;        /* 0=Easy, 1=Normal, 2=Heroic, 3=Legendary */
	char variant[64];      /* e.g. "slayer" */
};

struct oh2_content_status
{
	bool has_xbox_game_dir;
	bool has_mcc_dir;
	bool has_vista_dir;
};

/* Builds the exact command-line arguments passed to openh2.exe (zero tag injection). */
std::string oh2_launcher_build_args(oh2_launch_options const &opts, oh2_user_settings const &settings);

/* Detects whether each candidate content directory looks valid without modifying any files. */
oh2_content_status oh2_launcher_probe_content(oh2_user_settings const &settings);

/* Resolves default <exe_dir>\openh2_user_data\config.toml and <exe_dir>\game_data. */
void oh2_launcher_default_paths(
	char const *exe_dir,
	char *out_config_path, size_t out_config_sz,
	char *out_default_game_dir, size_t out_game_dir_sz);

/* Applies a named preset to settings ("stock_xbox" resets all enhancements to stock defaults). */
bool oh2_launcher_apply_preset(char const *preset_name, oh2_user_settings *io_settings);

#endif // __OPENH2_LAUNCHER_LOGIC_H__
