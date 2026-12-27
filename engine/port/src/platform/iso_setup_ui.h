#ifndef __OPENH2_ISO_SETUP_UI_H__
#define __OPENH2_ISO_SETUP_UI_H__
#pragma once

#include <stddef.h>

/* Extracts an Xbox Halo 2 ISO into dest_dir.
 * When show_window is true, displays a responsive Win32 progress dialog with Cancel button.
 * When show_window is false (headless/CLI), logs progress milestones to stdout.
 */
bool oh2_extract_iso_with_ui(
	char const *iso_path,
	char const *dest_dir,
	bool show_window,
	char *out_error,
	size_t out_error_size);

/* First-launch interactive setup flow when no extracted Xbox game_data exists:
 * Prompts the user to locate their Halo 2 (Xbox) ISO via GetOpenFileNameA, extracts it
 * into default_dest_dir with live progress UI, and outputs the extracted game_dir.
 * If user cancels and MCC is installed, optionally offers MCC fallback (populates out_mcc_dir).
 * Returns true if either out_game_dir or out_mcc_dir was populated; false if user cancelled/exited.
 */
bool oh2_run_first_launch_iso_setup(
	char const *default_dest_dir,
	char *out_game_dir,
	size_t out_game_dir_size,
	char *out_mcc_dir,
	size_t out_mcc_dir_size);

#endif // __OPENH2_ISO_SETUP_UI_H__
