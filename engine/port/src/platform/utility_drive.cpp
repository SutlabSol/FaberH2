#include "utility_drive.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static char g_utility_root[512] = "";
static FILE *g_utility_lock = NULL;
static oh2_utility_slot g_utility_slots[k_oh2_utility_slot_count] = {};
static bool g_utility_mounted = false;

static bool ascii_ieq_n(char const *a, char const *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
	{
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
	}
	return true;
}

bool oh2_utility_validate_guest_path(char const *guest_path, char *out_flat_name, size_t out_flat_size)
{
	if (!guest_path || strlen(guest_path) != 15)
		return false;

	int drive = tolower((unsigned char)guest_path[0]);
	if (drive != 'z' && drive != 'n')
		return false;
	if (guest_path[1] != ':' || (guest_path[2] != '\\' && guest_path[2] != '/'))
		return false;
	if (!ascii_ieq_n(guest_path + 3, "cache0", 6))
		return false;
	if (guest_path[9] != '0' && guest_path[9] != '1')
		return false;
	if (!isdigit((unsigned char)guest_path[10]))
		return false;
	if (!ascii_ieq_n(guest_path + 11, ".map", 4))
		return false;

	if (out_flat_name && out_flat_size > 0)
	{
		snprintf(out_flat_name, out_flat_size, "%c-cache0%c%c.map", drive, guest_path[9], guest_path[10]);
	}
	return true;
}

static bool join_root_path(char const *flat_name, char *out, size_t out_size)
{
	if (!g_utility_mounted || !g_utility_root[0] || !flat_name || !flat_name[0])
		return false;
	int n = snprintf(out, out_size, "%s/%s", g_utility_root, flat_name);
	return n > 0 && (size_t)n < out_size;
}

static FILE *open_private_regular_file(char const *path, bool create)
{
	if (!path || !path[0]) return NULL;
#ifdef _WIN32
	DWORD access = GENERIC_READ | GENERIC_WRITE | (create ? 0 : DELETE);
	HANDLE h = CreateFileA(
		path,
		access,
		0, /* exclusive share mode */
		NULL,
		create ? OPEN_ALWAYS : OPEN_EXISTING,
		FILE_FLAG_OPEN_REPARSE_POINT | FILE_ATTRIBUTE_NORMAL,
		NULL);
	if (h == INVALID_HANDLE_VALUE)
		return NULL;
	BY_HANDLE_FILE_INFORMATION info;
	memset(&info, 0, sizeof(info));
	if (!GetFileInformationByHandle(h, &info) ||
		info.nNumberOfLinks != 1 ||
		(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
	{
		CloseHandle(h);
		return NULL;
	}
	int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY);
	if (fd == -1)
	{
		CloseHandle(h);
		return NULL;
	}
	FILE *f = _fdopen(fd, "r+b");
	if (!f)
	{
		_close(fd);
		return NULL;
	}
#else
	int fd = open(path, O_RDWR | (create ? O_CREAT : 0) | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
	if (fd == -1) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || flock(fd, LOCK_EX | LOCK_NB) != 0)
	{
		close(fd);
		return NULL;
	}
	FILE *f = fdopen(fd, "r+b");
	if (!f)
	{
		close(fd);
		return NULL;
	}
#endif
	if (setvbuf(f, NULL, _IONBF, 0) != 0)
	{
		fclose(f);
		return NULL;
	}
	return f;
}

bool oh2_utility_drives_mount(char const *directory, oh2_utility_slot const (&slots)[k_oh2_utility_slot_count])
{
	if (g_utility_mounted || !directory || !directory[0])
		return false;

#ifdef _WIN32
	DWORD attrs = GetFileAttributesA(directory);
	if (attrs == INVALID_FILE_ATTRIBUTES ||
		(attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
		(attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
		return false;
#else
	struct stat st;
	if (lstat(directory, &st) != 0 || !S_ISDIR(st.st_mode))
		return false;
#endif

	char lock_path[640];
	int n = snprintf(lock_path, sizeof(lock_path), "%s/cache.lock", directory);
	if (n <= 0 || (size_t)n >= sizeof(lock_path))
		return false;

	FILE *lf = open_private_regular_file(lock_path, true);
	if (!lf)
		return false;

	snprintf(g_utility_root, sizeof(g_utility_root), "%s", directory);
	g_utility_lock = lf;
	memcpy(g_utility_slots, slots, sizeof(g_utility_slots));
	g_utility_mounted = true;
	return true;
}

void oh2_utility_drives_unmount(void)
{
	if (g_utility_lock)
	{
		fclose(g_utility_lock);
		g_utility_lock = NULL;
	}
	g_utility_root[0] = '\0';
	memset(g_utility_slots, 0, sizeof(g_utility_slots));
	g_utility_mounted = false;
}

bool oh2_utility_drives_is_mounted(void)
{
	return g_utility_mounted;
}

FILE *oh2_utility_file_open(char const *guest_path, uint32_t *out_capacity, uint32_t *out_size)
{
	if (out_capacity) *out_capacity = 0;
	if (out_size) *out_size = 0;
	if (!g_utility_mounted) return NULL;

	char flat[32];
	if (!oh2_utility_validate_guest_path(guest_path, flat, sizeof(flat)))
		return NULL;

	int match_idx = -1;
	int gd = tolower((unsigned char)guest_path[0]);
	for (int i = 0; i < k_oh2_utility_slot_count; i++)
	{
		char slot_flat[32];
		if (!oh2_utility_validate_guest_path(g_utility_slots[i].path, slot_flat, sizeof(slot_flat)))
			continue;
		if (tolower((unsigned char)g_utility_slots[i].path[0]) == gd && strcmp(slot_flat, flat) == 0)
		{
			match_idx = i;
			break;
		}
	}
	if (match_idx < 0)
		return NULL;

	char full[640];
	if (!join_root_path(flat, full, sizeof(full)))
		return NULL;

	FILE *f = open_private_regular_file(full, true);
	if (!f) return NULL;

#ifdef _WIN32
	HANDLE h = (HANDLE)_get_osfhandle(_fileno(f));
	LARGE_INTEGER sz;
	if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 0xFFFFFFFFLL)
	{
		fclose(f);
		return NULL;
	}
	if (out_size) *out_size = (uint32_t)sz.QuadPart;
#else
	struct stat st;
	if (fstat(fileno(f), &st) != 0 || st.st_size < 0 || (uint64_t)st.st_size > 0xFFFFFFFFULL)
	{
		fclose(f);
		return NULL;
	}
	if (out_size) *out_size = (uint32_t)st.st_size;
#endif
	if (out_capacity) *out_capacity = g_utility_slots[match_idx].capacity;
	return f;
}

bool oh2_utility_file_delete(char const *guest_path)
{
	if (!g_utility_mounted) return false;
	char flat[32];
	if (!oh2_utility_validate_guest_path(guest_path, flat, sizeof(flat)))
		return false;
	char full[640];
	if (!join_root_path(flat, full, sizeof(full)))
		return false;
#ifdef _WIN32
	return DeleteFileA(full) != FALSE;
#else
	return unlink(full) == 0;
#endif
}

bool oh2_utility_file_resize(FILE *file, uint32_t size)
{
	if (!file) return false;
#ifdef _WIN32
	HANDLE h = (HANDLE)_get_osfhandle(_fileno(file));
	DWORD returned = 0;
	DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &returned, NULL);
	FILE_END_OF_FILE_INFO info;
	info.EndOfFile.QuadPart = (LONGLONG)size;
	return SetFileInformationByHandle(h, FileEndOfFileInfo, &info, sizeof(info)) != FALSE;
#else
	return ftruncate(fileno(file), (off_t)size) == 0;
#endif
}

bool oh2_utility_file_flush(FILE *file)
{
	if (!file) return false;
	if (fflush(file) != 0) return false;
#ifdef _WIN32
	return _commit(_fileno(file)) == 0;
#else
	return fsync(fileno(file)) == 0;
#endif
}
