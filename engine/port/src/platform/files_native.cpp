#include "cseries/cseries.h"
#include "port/port_runtime.h"
#include "port/xiso_reader.h"
#include "tag_files/files.h"

#define OPENH2_RAW_WIN32_FILE_IO
#include <xtl.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Clean-room native file layer replacing tag_files/files_windows.cpp and providing
 * virtualized Win32 file I/O wrappers (port_CreateFileA, etc.) for decomp units
 * that call Win32 directly (e.g. cseries/async_helpers.cpp, text/font_group.cpp).
 *
 * Read-only lookups on d:\ or relative paths route through the mounted XISO when present;
 * writable drives (t:\, u:\, z:\, n:\) and writable d:\ paths route under --user-dir.
 */

enum
{
	k_max_xiso_handles = 128,
	k_xiso_handle_tag = 0x58490000u,
	k_xiso_handle_mask = 0xFFFF0000u,
	k_xiso_handle_slot_mask = 0x0000FFFFu,
	k_native_file_flag_append = 1u
};

struct s_xiso_handle_slot
{
	bool in_use;
	uint32_t mount_generation;
	xiso_entry entry;
	uint64_t pos;
};

struct s_native_file_info : file_reference_info
{
	HANDLE handle;
	unsigned long flags_ex; /* bit 0 = append_mode */
};

struct s_native_find_state
{
	bool is_xiso;
	int iso_index;
	char iso_dir_prefix[260];
	HANDLE host_find;
	WIN32_FIND_DATAA find_data;
	char xbox_dir[260];
	short location;
	unsigned long flags;
	bool first_pending;
};

static_assert(sizeof(s_native_file_info) <= sizeof(s_file_reference), "s_native_file_info must fit in s_file_reference");
static_assert(sizeof(s_native_find_state) <= sizeof(s_find_file_data), "s_native_find_state must fit in s_find_file_data");

static INIT_ONCE g_xiso_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_xiso_lock;
static s_xiso_handle_slot g_xiso_handles[k_max_xiso_handles];

static BOOL CALLBACK init_xiso_lock_cb(PINIT_ONCE, PVOID, PVOID *)
{
	InitializeCriticalSection(&g_xiso_lock);
	return TRUE;
}

static void lock_xiso(void)
{
	InitOnceExecuteOnce(&g_xiso_lock_once, init_xiso_lock_cb, NULL, NULL);
	EnterCriticalSection(&g_xiso_lock);
}

static void unlock_xiso(void)
{
	LeaveCriticalSection(&g_xiso_lock);
}

static bool is_virtual_xiso_handle(HANDLE h)
{
	uintptr_t v = (uintptr_t)h;
	if ((v & k_xiso_handle_mask) != k_xiso_handle_tag) return false;
	return (v & k_xiso_handle_slot_mask) < k_max_xiso_handles;
}

static uint32_t xiso_slot_index(HANDLE h)
{
	return (uint32_t)((uintptr_t)h & k_xiso_handle_slot_mask);
}

static bool path_targets_game_volume(char const *path)
{
	if (!path || !path[0]) return false;
	if (isalpha((unsigned char)path[0]) && path[1] == ':')
	{
		return path[0] == 'd' || path[0] == 'D';
	}
	return true;
}

static bool is_valid_handle(HANDLE h)
{
	return h != NULL && h != INVALID_HANDLE_VALUE;
}

static s_native_file_info *get_native_info(s_file_reference *ref)
{
	return (s_native_file_info *)ref;
}

static s_native_file_info const *get_native_info_c(s_file_reference const *ref)
{
	return (s_native_file_info const *)ref;
}

static HANDLE alloc_xiso_handle(xiso_entry const *entry)
{
	HANDLE result = INVALID_HANDLE_VALUE;
	lock_xiso();
	for (uint32_t i = 0; i < k_max_xiso_handles; i++)
	{
		if (!g_xiso_handles[i].in_use)
		{
			g_xiso_handles[i].in_use = true;
			g_xiso_handles[i].mount_generation = xiso_get_mount_generation();
			g_xiso_handles[i].entry = *entry;
			g_xiso_handles[i].pos = 0;
			result = (HANDLE)(uintptr_t)(k_xiso_handle_tag | i);
			break;
		}
	}
	unlock_xiso();
	if (result == INVALID_HANDLE_VALUE)
	{
		SetLastError(ERROR_TOO_MANY_OPEN_FILES);
	}
	return result;
}

static void fill_xiso_filetime(FILETIME *ft)
{
	ft->dwLowDateTime = 0x00000001;
	ft->dwHighDateTime = 0x01C4A4C0;
}

/* ---------- Virtualized Win32 File I/O wrappers */

extern "C" {

HANDLE WINAPI port_CreateFileA(
	LPCSTR lpFileName,
	DWORD dwDesiredAccess,
	DWORD dwShareMode,
	LPSECURITY_ATTRIBUTES lpSecurityAttributes,
	DWORD dwCreationDisposition,
	DWORD dwFlagsAndAttributes,
	HANDLE hTemplateFile)
{
	if (!lpFileName || !lpFileName[0])
	{
		SetLastError(ERROR_INVALID_NAME);
		return INVALID_HANDLE_VALUE;
	}

	bool want_write = (dwDesiredAccess & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;

	if (!want_write && xiso_is_mounted() && path_targets_game_volume(lpFileName))
	{
		xiso_entry xe;
		if (xiso_find(lpFileName, &xe) && !xe.is_directory)
		{
			return alloc_xiso_handle(&xe);
		}
	}

	char host[512] = "";
	bool is_game = false;
	if (!port_translate_path_ex(lpFileName, want_write, host, sizeof(host), &is_game) || !host[0])
	{
		SetLastError(ERROR_ACCESS_DENIED);
		return INVALID_HANDLE_VALUE;
	}

	if (want_write || dwCreationDisposition != OPEN_EXISTING)
	{
		port_ensure_parent_dirs(host);
	}

	DWORD clean_flags = dwFlagsAndAttributes & ~FILE_FLAG_NO_BUFFERING;
	return ::CreateFileA(
		host,
		dwDesiredAccess,
		dwShareMode | FILE_SHARE_READ,
		lpSecurityAttributes,
		dwCreationDisposition,
		clean_flags,
		hTemplateFile);
}

BOOL WINAPI port_CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{
	if (!lpPathName || !lpPathName[0])
	{
		SetLastError(ERROR_INVALID_NAME);
		return FALSE;
	}

	char host[512] = "";
	bool is_game = false;
	if (!port_translate_path_ex(lpPathName, true, host, sizeof(host), &is_game) || !host[0])
	{
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	port_ensure_parent_dirs(host);
	return ::CreateDirectoryA(host, lpSecurityAttributes);
}

BOOL WINAPI port_DeleteFileA(LPCSTR lpFileName)
{
	if (!lpFileName || !lpFileName[0])
	{
		SetLastError(ERROR_INVALID_NAME);
		return FALSE;
	}

	char host[512] = "";
	bool is_game = false;
	if (!port_translate_path_ex(lpFileName, true, host, sizeof(host), &is_game) || !host[0])
	{
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	return ::DeleteFileA(host);
}

BOOL WINAPI port_ReadFile(
	HANDLE hFile,
	LPVOID lpBuffer,
	DWORD nNumberOfBytesToRead,
	LPDWORD lpNumberOfBytesRead,
	LPOVERLAPPED lpOverlapped)
{
	if (!is_virtual_xiso_handle(hFile))
	{
		return ::ReadFile(hFile, lpBuffer, nNumberOfBytesToRead, lpNumberOfBytesRead, lpOverlapped);
	}

	if (lpNumberOfBytesRead) *lpNumberOfBytesRead = 0;

	xiso_entry entry;
	uint64_t offset = 0;
	bool valid = false;

	lock_xiso();
	uint32_t idx = xiso_slot_index(hFile);
	if (g_xiso_handles[idx].in_use && g_xiso_handles[idx].mount_generation == xiso_get_mount_generation())
	{
		entry = g_xiso_handles[idx].entry;
		offset = lpOverlapped
			? (((uint64_t)lpOverlapped->OffsetHigh << 32) | (uint64_t)lpOverlapped->Offset)
			: g_xiso_handles[idx].pos;
		valid = true;
	}
	else if (g_xiso_handles[idx].in_use)
	{
		memset(&g_xiso_handles[idx], 0, sizeof(g_xiso_handles[idx])); /* revoke retired handle */
	}
	unlock_xiso();

	if (!valid)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}

	if (offset >= entry.size || nNumberOfBytesToRead == 0)
	{
		if (lpOverlapped && offset >= entry.size)
		{
			SetLastError(ERROR_HANDLE_EOF);
			return FALSE;
		}
		return TRUE;
	}

	uint64_t avail = (uint64_t)entry.size - offset;
	size_t to_read = (nNumberOfBytesToRead < avail) ? (size_t)nNumberOfBytesToRead : (size_t)avail;
	size_t got = 0;
	bool ok = xiso_read_at(&entry, offset, lpBuffer, to_read, &got);

	if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)got;

	if (!lpOverlapped && got > 0)
	{
		lock_xiso();
		if (g_xiso_handles[idx].in_use)
		{
			g_xiso_handles[idx].pos = offset + got;
		}
		unlock_xiso();
	}

	return ok ? TRUE : FALSE;
}

BOOL WINAPI port_WriteFile(
	HANDLE hFile,
	LPCVOID lpBuffer,
	DWORD nNumberOfBytesToWrite,
	LPDWORD lpNumberOfBytesWritten,
	LPOVERLAPPED lpOverlapped)
{
	if (is_virtual_xiso_handle(hFile))
	{
		if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = 0;
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	return ::WriteFile(hFile, lpBuffer, nNumberOfBytesToWrite, lpNumberOfBytesWritten, lpOverlapped);
}

DWORD WINAPI port_GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh)
{
	if (!is_virtual_xiso_handle(hFile))
	{
		return ::GetFileSize(hFile, lpFileSizeHigh);
	}

	DWORD low = INVALID_FILE_SIZE;
	DWORD high = 0;
	bool valid = false;

	lock_xiso();
	uint32_t idx = xiso_slot_index(hFile);
	if (g_xiso_handles[idx].in_use)
	{
		uint64_t sz = (uint64_t)g_xiso_handles[idx].entry.size;
		low = (DWORD)(sz & 0xFFFFFFFFULL);
		high = (DWORD)(sz >> 32);
		valid = true;
	}
	unlock_xiso();

	if (!valid)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return INVALID_FILE_SIZE;
	}
	if (lpFileSizeHigh) *lpFileSizeHigh = high;
	return low;
}

DWORD WINAPI port_SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod)
{
	if (!is_virtual_xiso_handle(hFile))
	{
		return ::SetFilePointer(hFile, lDistanceToMove, lpDistanceToMoveHigh, dwMoveMethod);
	}

	LARGE_INTEGER dist;
	dist.LowPart = (DWORD)lDistanceToMove;
	dist.HighPart = lpDistanceToMoveHigh ? *lpDistanceToMoveHigh : (lDistanceToMove < 0 ? -1 : 0);

	DWORD result = INVALID_SET_FILE_POINTER;
	lock_xiso();
	uint32_t idx = xiso_slot_index(hFile);
	if (!g_xiso_handles[idx].in_use || g_xiso_handles[idx].mount_generation != xiso_get_mount_generation())
	{
		if (g_xiso_handles[idx].in_use)
			memset(&g_xiso_handles[idx], 0, sizeof(g_xiso_handles[idx]));
		unlock_xiso();
		SetLastError(ERROR_INVALID_HANDLE);
		return INVALID_SET_FILE_POINTER;
	}

	int64_t base = 0;
	switch (dwMoveMethod)
	{
	case FILE_BEGIN: base = 0; break;
	case FILE_CURRENT: base = (int64_t)g_xiso_handles[idx].pos; break;
	case FILE_END: base = (int64_t)g_xiso_handles[idx].entry.size; break;
	default:
		unlock_xiso();
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_SET_FILE_POINTER;
	}

	int64_t target = base + dist.QuadPart;
	if (target < 0)
	{
		unlock_xiso();
		SetLastError(ERROR_NEGATIVE_SEEK);
		return INVALID_SET_FILE_POINTER;
	}
	if (target > (int64_t)g_xiso_handles[idx].entry.size)
	{
		unlock_xiso();
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_SET_FILE_POINTER;
	}

	g_xiso_handles[idx].pos = (uint64_t)target;
	result = (DWORD)(target & 0xFFFFFFFFLL);
	if (lpDistanceToMoveHigh) *lpDistanceToMoveHigh = (LONG)(target >> 32);
	SetLastError(NO_ERROR);
	unlock_xiso();
	return result;
}

BOOL WINAPI port_SetEndOfFile(HANDLE hFile)
{
	if (is_virtual_xiso_handle(hFile))
	{
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	return ::SetEndOfFile(hFile);
}

BOOL WINAPI port_FlushFileBuffers(HANDLE hFile)
{
	if (is_virtual_xiso_handle(hFile))
	{
		return TRUE;
	}
	return ::FlushFileBuffers(hFile);
}

BOOL WINAPI port_CloseHandle(HANDLE hObject)
{
	if (!is_virtual_xiso_handle(hObject))
	{
		return ::CloseHandle(hObject);
	}

	BOOL ok = FALSE;
	lock_xiso();
	uint32_t idx = xiso_slot_index(hObject);
	if (g_xiso_handles[idx].in_use)
	{
		memset(&g_xiso_handles[idx], 0, sizeof(g_xiso_handles[idx]));
		ok = TRUE;
	}
	unlock_xiso();

	if (!ok) SetLastError(ERROR_INVALID_HANDLE);
	return ok;
}

BOOL WINAPI port_GetDiskFreeSpaceExA(
	LPCSTR lpDirectoryName,
	PULARGE_INTEGER lpFreeBytesAvailableToCaller,
	PULARGE_INTEGER lpTotalNumberOfBytes,
	PULARGE_INTEGER lpTotalNumberOfFreeBytes)
{
	if (lpDirectoryName && lpDirectoryName[0])
	{
		char host[512] = "";
		bool is_game = false;
		if (port_translate_path_ex(lpDirectoryName, true, host, sizeof(host), &is_game) && host[0])
		{
			port_ensure_parent_dirs(host);
			::CreateDirectoryA(host, NULL);
			if (::GetDiskFreeSpaceExA(host, lpFreeBytesAvailableToCaller, lpTotalNumberOfBytes, lpTotalNumberOfFreeBytes))
			{
				return TRUE;
			}
		}
	}
	if (::GetDiskFreeSpaceExA(".", lpFreeBytesAvailableToCaller, lpTotalNumberOfBytes, lpTotalNumberOfFreeBytes))
	{
		return TRUE;
	}
	/* port: report safe 4 GB fallback when OS query fails so saves never show bogus OUT OF BLOCKS */
	if (lpFreeBytesAvailableToCaller) lpFreeBytesAvailableToCaller->QuadPart = (4ULL << 30);
	if (lpTotalNumberOfBytes) lpTotalNumberOfBytes->QuadPart = (16ULL << 30);
	if (lpTotalNumberOfFreeBytes) lpTotalNumberOfFreeBytes->QuadPart = (4ULL << 30);
	return TRUE;
}

} // extern "C"

/* ---------- tag_files/files.h implementation */

bool file_location_is_valid(short)
{
	return true;
}

static bool resolve_host_path(s_file_reference const *file, bool for_write, char *out_path, size_t out_size, bool *out_is_game)
{
	char full[k_maximum_filename_length] = "";
	s_native_file_info const *info = get_native_info_c(file);
	file_location_get_full_path(info->location, info->path, full);
	return port_translate_path_ex(full, for_write, out_path, out_size, out_is_game);
}

static bool try_find_xiso(s_file_reference const *file, xiso_entry *out_entry)
{
	if (!xiso_is_mounted()) return false;
	char full[k_maximum_filename_length] = "";
	s_native_file_info const *info = get_native_info_c(file);
	file_location_get_full_path(info->location, info->path, full);
	if (!path_targets_game_volume(full)) return false;
	return xiso_find(full, out_entry);
}

bool file_create(s_file_reference *file)
{
	s_native_file_info *info = get_native_info(file);
	char host[512] = "";
	bool is_game = false;
	resolve_host_path(file, true, host, sizeof(host), &is_game);

	if (TEST_BIT(info->flags, _has_filename_bit))
	{
		port_ensure_parent_dirs(host);
		HANDLE h = ::CreateFileA(host, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (h != INVALID_HANDLE_VALUE)
		{
			::CloseHandle(h);
			return true;
		}
		return false;
	}
	port_ensure_parent_dirs(host);
	return ::CreateDirectoryA(host, NULL) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool file_set_writeable(s_file_reference *file, bool writeable)
{
	char host[512] = "";
	bool is_game = false;
	resolve_host_path(file, true, host, sizeof(host), &is_game);
	DWORD attrs = GetFileAttributesA(host);
	if (attrs == INVALID_FILE_ATTRIBUTES) return false;
	if (writeable) attrs &= ~FILE_ATTRIBUTE_READONLY;
	else attrs |= FILE_ATTRIBUTE_READONLY;
	return SetFileAttributesA(host, attrs) != 0;
}

bool file_delete(s_file_reference *file)
{
	char host[512] = "";
	bool is_game = false;
	resolve_host_path(file, true, host, sizeof(host), &is_game);
	return ::DeleteFileA(host) != 0 || RemoveDirectoryA(host) != 0;
}

bool file_exists(s_file_reference const *file)
{
	xiso_entry xe;
	if (try_find_xiso(file, &xe)) return true;

	char host[512] = "";
	bool is_game = false;
	if (!resolve_host_path(file, false, host, sizeof(host), &is_game) || !host[0]) return false;
	DWORD attrs = GetFileAttributesA(host);
	if (attrs != INVALID_FILE_ATTRIBUTES) return true;

	resolve_host_path(file, true, host, sizeof(host), &is_game);
	attrs = GetFileAttributesA(host);
	return attrs != INVALID_FILE_ATTRIBUTES;
}

bool file_rename(s_file_reference *file, char const *name)
{
	if (!file || !name || !name[0]) return false;
	if (strpbrk(name, "/\\:") != NULL || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
	char old_host[512] = "";
	bool is_game = false;
	if (!resolve_host_path(file, true, old_host, sizeof(old_host), &is_game) || !old_host[0]) return false;

	s_file_reference new_ref = *file;
	file_reference_set_name(&new_ref, name);
	char new_host[512] = "";
	if (!resolve_host_path(&new_ref, true, new_host, sizeof(new_host), &is_game) || !new_host[0]) return false;
	return MoveFileA(old_host, new_host) != 0;
}

bool file_copy_to(s_file_reference const *src, s_file_reference const *dst, bool overwrite)
{
	char dst_host[512] = "";
	bool dst_game = false;
	resolve_host_path(dst, true, dst_host, sizeof(dst_host), &dst_game);
	port_ensure_parent_dirs(dst_host);

	xiso_entry xe;
	if (try_find_xiso(src, &xe) && !xe.is_directory)
	{
		HANDLE out = ::CreateFileA(dst_host, GENERIC_WRITE, 0, NULL, overwrite ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
		if (out == INVALID_HANDLE_VALUE) return false;
		BYTE buf[65536];
		uint64_t off = 0;
		bool ok = true;
		while (off < xe.size)
		{
			size_t got = 0;
			if (!xiso_read_at(&xe, off, buf, sizeof(buf), &got) || got == 0) { ok = false; break; }
			DWORD wr = 0;
			if (!::WriteFile(out, buf, (DWORD)got, &wr, NULL) || wr != (DWORD)got) { ok = false; break; }
			off += got;
		}
		::CloseHandle(out);
		return ok;
	}

	char src_host[512] = "";
	bool src_game = false;
	resolve_host_path(src, false, src_host, sizeof(src_host), &src_game);
	return CopyFileA(src_host, dst_host, overwrite ? FALSE : TRUE) != 0;
}

bool file_is_directory(s_file_reference const *file)
{
	xiso_entry xe;
	if (try_find_xiso(file, &xe)) return xe.is_directory;

	char host[512] = "";
	bool is_game = false;
	if (!resolve_host_path(file, false, host, sizeof(host), &is_game) || !host[0]) return false;
	DWORD attrs = GetFileAttributesA(host);
	if (attrs == INVALID_FILE_ATTRIBUTES)
	{
		resolve_host_path(file, true, host, sizeof(host), &is_game);
		attrs = GetFileAttributesA(host);
	}
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool file_open(s_file_reference *file, unsigned long flags, unsigned long *pErrorCode)
{
	s_native_file_info *info = get_native_info(file);
	info->handle = INVALID_HANDLE_VALUE;
	info->flags_ex = 0;

	bool want_append = TEST_BIT(flags, _permission_write_append_bit);
	bool want_write = TEST_BIT(flags, _permission_write_bit) || want_append;

	DWORD access = 0;
	if (TEST_BIT(flags, _permission_read_bit)) access |= GENERIC_READ;
	if (want_write) access |= GENERIC_WRITE;
	if (access == 0) access = GENERIC_READ;

	DWORD share = FILE_SHARE_READ;
	if (TEST_BIT(flags, _permission_write_allow_read_bit)) share |= FILE_SHARE_READ;

	DWORD disp = want_write ? OPEN_ALWAYS : OPEN_EXISTING;

	char full[k_maximum_filename_length] = "";
	file_location_get_full_path(info->location, info->path, full);

	HANDLE h = port_CreateFileA(full, access, share, NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
	if (!is_valid_handle(h))
	{
		if (pErrorCode)
		{
			DWORD e = GetLastError();
			*pErrorCode = (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? _file_open_no_exist : _file_open_unknown_error;
		}
		return false;
	}

	if (want_append)
	{
		info->flags_ex = k_native_file_flag_append;
		port_SetFilePointer(h, 0, NULL, FILE_END);
	}

	info->handle = h;
	if (pErrorCode) *pErrorCode = _file_open_ok;
	return true;
}

bool file_close(s_file_reference *file)
{
	s_native_file_info *info = get_native_info(file);
	if (is_valid_handle(info->handle))
	{
		port_CloseHandle(info->handle);
		info->handle = INVALID_HANDLE_VALUE;
	}
	info->flags_ex = 0;
	return true;
}

unsigned long file_get_position(s_file_reference const *file)
{
	s_native_file_info const *info = get_native_info_c(file);
	if (!is_valid_handle(info->handle)) return 0;
	return port_SetFilePointer(info->handle, 0, NULL, FILE_CURRENT);
}

bool file_set_position(s_file_reference *file, unsigned long position, bool)
{
	s_native_file_info *info = get_native_info(file);
	if (!is_valid_handle(info->handle)) return false;
	return port_SetFilePointer(info->handle, (LONG)position, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER;
}

unsigned long file_get_eof(s_file_reference const *file)
{
	s_native_file_info const *info = get_native_info_c(file);
	if (!is_valid_handle(info->handle)) return 0;
	return port_GetFileSize(info->handle, NULL);
}

bool file_set_eof(s_file_reference *file, unsigned long position)
{
	s_native_file_info *info = get_native_info(file);
	if (!is_valid_handle(info->handle)) return false;
	if (port_SetFilePointer(info->handle, (LONG)position, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return false;
	return port_SetEndOfFile(info->handle) != 0;
}

bool file_read(s_file_reference *file, unsigned long count, bool, void *buffer)
{
	s_native_file_info *info = get_native_info(file);
	if (!is_valid_handle(info->handle)) return false;
	DWORD got = 0;
	return port_ReadFile(info->handle, buffer, count, &got, NULL) != 0 && got == count;
}

bool file_write(s_file_reference *file, unsigned long count, void const *buffer)
{
	s_native_file_info *info = get_native_info(file);
	if (!is_valid_handle(info->handle)) return false;
	if (info->flags_ex & k_native_file_flag_append)
	{
		port_SetFilePointer(info->handle, 0, NULL, FILE_END);
	}
	DWORD wr = 0;
	return port_WriteFile(info->handle, buffer, count, &wr, NULL) != 0 && wr == count;
}

bool file_read_from_position(s_file_reference *file, unsigned long position, unsigned long count, bool silent, void *buffer)
{
	if (!file_set_position(file, position, silent)) return false;
	return file_read(file, count, silent, buffer);
}

bool file_write_to_position(s_file_reference *file, unsigned long position, unsigned long count, void const *buffer)
{
	if (!file_set_position(file, position, false)) return false;
	return file_write(file, count, buffer);
}

bool file_get_last_modification_date(s_file_reference const *file, s_file_last_modification_date *date)
{
	if (date) memset(date, 0, sizeof(*date));
	xiso_entry xe;
	if (try_find_xiso(file, &xe))
	{
		if (date)
		{
			FILETIME ft;
			fill_xiso_filetime(&ft);
			memcpy(date->data, &ft, sizeof(date->data));
		}
		return true;
	}

	char host[512] = "";
	bool is_game = false;
	resolve_host_path(file, false, host, sizeof(host), &is_game);
	WIN32_FILE_ATTRIBUTE_DATA data;
	if (!GetFileAttributesExA(host, GetFileExInfoStandard, &data))
	{
		resolve_host_path(file, true, host, sizeof(host), &is_game);
		if (!GetFileAttributesExA(host, GetFileExInfoStandard, &data)) return false;
	}
	if (date) memcpy(date->data, &data.ftLastWriteTime, sizeof(date->data));
	return true;
}

int file_compare_last_modification_dates(s_file_last_modification_date const *d1, s_file_last_modification_date const *d2)
{
	FILETIME f1, f2;
	memcpy(&f1, d1->data, sizeof(f1));
	memcpy(&f2, d2->data, sizeof(f2));
	return (int)CompareFileTime(&f1, &f2);
}

void get_current_file_time(s_file_last_modification_date *date)
{
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	memcpy(date->data, &ft, sizeof(date->data));
}

bool file_get_size(s_file_reference const *file, unsigned long *size)
{
	if (size) *size = 0;
	xiso_entry xe;
	if (try_find_xiso(file, &xe))
	{
		if (size) *size = (unsigned long)xe.size;
		return true;
	}
	char host[512] = "";
	bool is_game = false;
	resolve_host_path(file, false, host, sizeof(host), &is_game);
	WIN32_FILE_ATTRIBUTE_DATA data;
	if (!GetFileAttributesExA(host, GetFileExInfoStandard, &data))
	{
		resolve_host_path(file, true, host, sizeof(host), &is_game);
		if (!GetFileAttributesExA(host, GetFileExInfoStandard, &data)) return false;
	}
	if (size) *size = data.nFileSizeLow;
	return true;
}

void find_files_start(s_find_file_data *out_data, unsigned long flags, s_file_reference const *dir)
{
	find_files_start_with_search_spec(out_data, flags, dir, "*.*");
}

void find_files_start_with_search_spec(s_find_file_data *out_data, unsigned long flags, s_file_reference const *dir, char const *spec)
{
	s_native_find_state *st = (s_native_find_state *)out_data;
	memset(st, 0, sizeof(*st));
	st->host_find = INVALID_HANDLE_VALUE;
	st->flags = flags;
	st->location = get_native_info_c(dir)->location;

	char host[512] = "";
	bool is_game = false;
	resolve_host_path(dir, false, host, sizeof(host), &is_game);

	char full[k_maximum_filename_length] = "";
	file_location_get_full_path(st->location, get_native_info_c(dir)->path, full);
	_snprintf_s(st->xbox_dir, sizeof(st->xbox_dir), _TRUNCATE, "%s", full);
	size_t xlen = strlen(st->xbox_dir);
	while (xlen > 0 && (st->xbox_dir[xlen - 1] == '\\' || st->xbox_dir[xlen - 1] == '/'))
	{
		st->xbox_dir[--xlen] = '\0';
	}

	if (is_game && xiso_is_mounted())
	{
		st->is_xiso = true;
		st->iso_index = 0;
		char const *p = full;
		if ((p[0] == 'd' || p[0] == 'D') && p[1] == ':') p += 2;
		while (*p == '\\' || *p == '/') p++;
		_snprintf_s(st->iso_dir_prefix, sizeof(st->iso_dir_prefix), _TRUNCATE, "%s", p);
		for (char *c = st->iso_dir_prefix; *c; c++) { if (*c == '\\') *c = '/'; *c = (char)tolower((unsigned char)*c); }
		size_t l = strlen(st->iso_dir_prefix);
		while (l > 0 && st->iso_dir_prefix[l - 1] == '/') st->iso_dir_prefix[--l] = '\0';
		return;
	}

	size_t hlen = strlen(host);
	while (hlen > 0 && (host[hlen - 1] == '\\' || host[hlen - 1] == '/'))
	{
		host[--hlen] = '\0';
	}
	if (spec && spec[0])
	{
		if (strpbrk(spec, "/\\:") != NULL || strstr(spec, "..") != NULL)
		{
			st->host_find = INVALID_HANDLE_VALUE;
			st->first_pending = false;
			return;
		}
	}
	char pattern[512];
	if (_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\%s", host, spec && spec[0] ? spec : "*.*") < 0)
	{
		st->host_find = INVALID_HANDLE_VALUE;
		st->first_pending = false;
		return;
	}
	st->host_find = FindFirstFileA(pattern, &st->find_data);
	st->first_pending = (st->host_find != INVALID_HANDLE_VALUE);
}

void find_files_end(s_find_file_data *in_data)
{
	s_native_find_state *st = (s_native_find_state *)in_data;
	if (st->host_find && st->host_find != INVALID_HANDLE_VALUE)
	{
		FindClose(st->host_find);
		st->host_find = INVALID_HANDLE_VALUE;
	}
}

bool find_files_next(s_find_file_data *in_data, s_file_reference *file, s_file_last_modification_date *date)
{
	s_native_find_state *st = (s_native_find_state *)in_data;
	if (st->is_xiso)
	{
		size_t plen = strlen(st->iso_dir_prefix);
		xiso_entry xe;
		while (xiso_get_entry_by_index(st->iso_index++, &xe))
		{
			char norm[260];
			_snprintf_s(norm, sizeof(norm), _TRUNCATE, "%s", xe.path);
			for (char *c = norm; *c; c++) { if (*c == '\\') *c = '/'; *c = (char)tolower((unsigned char)*c); }
			if (plen > 0)
			{
				if (_strnicmp(norm, st->iso_dir_prefix, plen) != 0 || norm[plen] != '/') continue;
				if (!TEST_BIT(st->flags, _find_files_recursive_bit) && strchr(norm + plen + 1, '/') != NULL) continue;
			}
			else if (!TEST_BIT(st->flags, _find_files_recursive_bit) && strchr(norm, '/') != NULL)
			{
				continue;
			}

			bool want_dirs = TEST_BIT(st->flags, _find_files_enumerate_directories_bit);
			bool want_both = TEST_BIT(st->flags, _find_files_enumerate_files_with_directories_bit);
			if (xe.is_directory && !want_dirs && !want_both) continue;
			if (!xe.is_directory && want_dirs && !want_both) continue;

			if (file)
			{
				char full[260];
				_snprintf_s(full, sizeof(full), _TRUNCATE, "d:\\%s", xe.path);
				for (char *c = full; *c; c++) if (*c == '/') *c = '\\';
				file_reference_create_from_path(file, full, xe.is_directory);
			}
			if (date)
			{
				FILETIME ft;
				fill_xiso_filetime(&ft);
				memcpy(date->data, &ft, sizeof(date->data));
			}
			return true;
		}
		return false;
	}

	while (st->host_find != INVALID_HANDLE_VALUE)
	{
		if (st->first_pending)
		{
			st->first_pending = false;
		}
		else if (!FindNextFileA(st->host_find, &st->find_data))
		{
			return false;
		}

		if (strcmp(st->find_data.cFileName, ".") == 0 || strcmp(st->find_data.cFileName, "..") == 0)
		{
			continue;
		}

		bool is_dir = (st->find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		bool want_dirs = TEST_BIT(st->flags, _find_files_enumerate_directories_bit);
		bool want_both = TEST_BIT(st->flags, _find_files_enumerate_files_with_directories_bit);
		if (is_dir && !want_dirs && !want_both) continue;
		if (!is_dir && want_dirs && !want_both) continue;

		if (file)
		{
			char path[512];
			if (st->xbox_dir[0])
			{
				_snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\%s", st->xbox_dir, st->find_data.cFileName);
			}
			else
			{
				_snprintf_s(path, sizeof(path), _TRUNCATE, "%s", st->find_data.cFileName);
			}
			file_reference_create_from_path(file, path, is_dir);
		}
		if (date) memcpy(date->data, &st->find_data.ftLastWriteTime, sizeof(date->data));
		return true;
	}
	return false;
}

void file_path_add_name(char *path, char const *name)
{
	if (!path || !name || !name[0]) return;
	size_t len = strlen(path);
	if (len > 0 && path[len - 1] != '\\' && path[len - 1] != '/')
	{
		csstrnzcat(path, "\\", k_maximum_filename_length);
	}
	csstrnzcat(path, name, k_maximum_filename_length);
}

void file_path_add_extension(char *path, char const *extension)
{
	if (!path || !extension || !extension[0]) return;
	if (extension[0] != '.') csstrnzcat(path, ".", k_maximum_filename_length);
	csstrnzcat(path, extension, k_maximum_filename_length);
}

void file_path_remove_name(char *out_path)
{
	if (!out_path) return;
	char *slash = strrchr(out_path, '\\');
	char *fslash = strrchr(out_path, '/');
	if (fslash > slash) slash = fslash;
	if (slash) slash[1] = '\0';
	else out_path[0] = '\0';
}

void file_path_split(char *path, char **directory, char **parent_directory, char **filename, char **extension, bool has_filename)
{
	if (directory) *directory = NULL;
	if (parent_directory) *parent_directory = NULL;
	if (filename) *filename = NULL;
	if (extension) *extension = NULL;
	if (!path) return;

	char *last_sep = NULL;
	for (char *p = path; *p; p++)
	{
		if (*p == '\\' || *p == '/') last_sep = p;
	}

	if (has_filename)
	{
		char *name = last_sep ? last_sep + 1 : path;
		if (last_sep) *last_sep = '\0';
		char *dot = strrchr(name, '.');
		if (dot)
		{
			*dot = '\0';
			if (extension) *extension = dot + 1;
		}
		if (filename) *filename = name;
	}

	if (last_sep || !has_filename)
	{
		if (directory) *directory = path;
		char *prev_sep = NULL;
		for (char *p = path; *p; p++)
		{
			if (*p == '\\' || *p == '/') prev_sep = p;
		}
		if (parent_directory) *parent_directory = prev_sep ? prev_sep + 1 : path;
	}
}

void file_location_get_full_path(short location, char const *path, char *full_path)
{
	full_path[0] = '\0';
	if (location >= 0 && location < NUMBER_OF_FILE_REFERENCE_LOCATIONS)
	{
		if (path && string_is_absolute_path(path))
		{
			csstrnzcpy(full_path, path, k_maximum_filename_length);
			return;
		}
		csstrnzcpy(full_path, file_location_volume_names[location], k_maximum_filename_length);
	}
	if (path && path[0])
	{
		csstrnzcat(full_path, path, k_maximum_filename_length);
	}
}

bool file_read_only(s_file_reference const *file)
{
	xiso_entry xe;
	if (try_find_xiso(file, &xe)) return true;

	char host[512] = "";
	bool is_game = false;
	if (!resolve_host_path(file, false, host, sizeof(host), &is_game) || !host[0]) return false;
	DWORD attrs = GetFileAttributesA(host);
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY) != 0;
}

bool file_reference_create_temporary(s_file_reference *out_file)
{
	return file_reference_create_temporary_from_path(out_file, "z:\\tmp");
}

bool file_reference_create_temporary_from_path(s_file_reference *out_file, char const *path)
{
	static long s_tmp_counter = 0;
	char buf[260];
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s_%ld.tmp", path ? path : "z:\\tmp", InterlockedIncrement(&s_tmp_counter));
	file_reference_create_from_path(out_file, buf, false);
	return true;
}

void file_activity_debug_render(void) {}

__int64 file_timer_cycles_per_second(void)
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	return f.QuadPart;
}

__int64 file_timer_query(e_file_timer_type)
{
	return 0;
}

bool string_is_absolute_path(char const *string)
{
	if (!string) return false;
	if (string[0] && string[1] == ':') return true;
	return string[0] == '\\' || string[0] == '/';
}
