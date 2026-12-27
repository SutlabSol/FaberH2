#ifndef __PORT_XISO_READER_H__
#define __PORT_XISO_READER_H__
#pragma once

#include <stddef.h>
#include <stdint.h>

struct xiso_entry
{
	char path[260];
	uint32_t sector;
	uint32_t size;
	bool is_directory;
};

bool xiso_mount(char const *iso_path);
void xiso_unmount(void);
bool xiso_is_mounted(void);
uint32_t xiso_get_mount_generation(void);
int  xiso_entry_count(void);
bool xiso_find(char const *path, xiso_entry *out_entry);
bool xiso_read_at(xiso_entry const *entry, uint64_t offset, void *buffer, size_t size, size_t *out_bytes_read);
bool xiso_get_entry_by_index(int index, xiso_entry *out_entry);

struct xiso_extract_progress
{
	uint64_t bytes_done;
	uint64_t bytes_total;
	int files_done;
	int files_total;
	char current_file[260];
};

/* Return false from callback to cancel extraction cleanly. */
typedef bool (*xiso_extract_progress_fn)(xiso_extract_progress const *progress, void *user_data);

/* Validates that an XISO entry path is relative and free of traversal / illegal Windows chars. */
bool xiso_validate_entry_path(char const *entry_path);

/* Returns true if dir contains a complete extracted Xbox Halo 2 dataset
 * (valid 'head' v8 maps\mainmenu.map and maps\shared.map, and no .openh2_extracting marker).
 */
bool xiso_validate_halo2_game_dir(char const *dir);

/* Mounts iso_path read-only, validates it is a Halo 2 Xbox ISO (when require_halo2_maps=true),
 * extracts all entries into dest_dir in 4 MB chunks with progress/cancellation support,
 * writes .openh2_extracted only upon 100% completion, and ALWAYS unmounts the ISO before returning.
 */
bool xiso_extract_all_ex(
	char const *iso_path,
	char const *dest_dir,
	bool require_halo2_maps,
	xiso_extract_progress_fn progress_cb,
	void *user_data,
	char *out_error,
	size_t out_error_size);

bool xiso_extract_all(
	char const *iso_path,
	char const *dest_dir,
	xiso_extract_progress_fn progress_cb,
	void *user_data,
	char *out_error,
	size_t out_error_size);

#endif // __PORT_XISO_READER_H__
