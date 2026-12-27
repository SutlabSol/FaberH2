#ifndef __OPENH2_UTILITY_DRIVE_H__
#define __OPENH2_UTILITY_DRIVE_H__
#pragma once

#include <stdint.h>
#include <stdio.h>

/* Clean-room persistent Xbox utility drive (Z:\, N:\) map-cache slots.
 * Strictly isolated under --user-dir/cache/ (separate from saves/profiles).
 * Only flat sanitized cache slot names (cache000.map .. cache019.map) are accepted
 * so guest paths can never escape the cache directory or overwrite arbitrary host files.
 */

enum { k_oh2_utility_slot_count = 6 };

struct oh2_utility_slot
{
	char path[32];
	uint32_t capacity;
};

bool oh2_utility_drives_mount(char const *directory, oh2_utility_slot const (&slots)[k_oh2_utility_slot_count]);
void oh2_utility_drives_unmount(void);
bool oh2_utility_drives_is_mounted(void);
bool oh2_utility_validate_guest_path(char const *guest_path, char *out_flat_name, size_t out_flat_size);
FILE *oh2_utility_file_open(char const *guest_path, uint32_t *out_capacity, uint32_t *out_size);
bool oh2_utility_file_delete(char const *guest_path);
bool oh2_utility_file_resize(FILE *file, uint32_t size);
bool oh2_utility_file_flush(FILE *file);

#endif // __OPENH2_UTILITY_DRIVE_H__
