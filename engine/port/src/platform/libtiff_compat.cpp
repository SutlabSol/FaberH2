#include "bitmaps/tiff_file.h"
#include <stddef.h>

/* Phase 3A: 1992 libtiff has been retired in native builds.
 * Safe stubs satisfy TU 1.5 callers (main_screenshot.cpp, rasterizer_text.cpp).
 */

bool tiff_get_bounds(s_file_reference const *, unsigned long *width, unsigned long *height)
{
	if (width) *width = 0;
	if (height) *height = 0;
	return false;
}

char const *tiff_export(s_file_reference const *, bitmap_data *)
{
	return "tiff export disabled";
}

char const *tiff_import(s_file_reference const *, bitmap_data **bitmap_reference, rectangle2d const *, short)
{
	if (bitmap_reference) *bitmap_reference = NULL;
	return "tiff export disabled";
}

char const *tiff_export_raw(s_file_reference const *, bitmap_data *)
{
	return "tiff export disabled";
}

char const *tiff_export_begin_tiled(s_file_reference const *, long, long, long, long, void **handle)
{
	if (handle) *handle = NULL;
	return "tiff export disabled";
}

char const *tiff_export_add_tile(void *, bitmap_data *, long, long)
{
	return "tiff export disabled";
}

char const *tiff_export_end_tiled(void *)
{
	return "tiff export disabled";
}
