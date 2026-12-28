#define OPENH2_RAW_WIN32_FILE_IO
#include "cseries/cseries.h"
#include "cseries/cseries_errors.h"
#include "cseries/profile_fastcap.h"
#include "cseries/stack_walk_windows.h"
#include "cseries/xbox_minidump.h"
#include "port/port_runtime.h"

#include <xbdm.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>

/* ---------- XBDM & Xbox system stubs */

namespace
{
	struct s_save_meta_header
	{
		unsigned long magic;
		unsigned long name_len; /* wchar_t count excluding NUL */
	};

	static unsigned long const k_save_meta_magic = 0x314D4753UL; /* 'SGM1' */
	static char const k_save_meta_filename[] = "SaveMeta.xbx";

	static INIT_ONCE g_save_lock_once = INIT_ONCE_STATIC_INIT;
	static CRITICAL_SECTION g_save_lock;

	static BOOL CALLBACK init_save_lock_cb(PINIT_ONCE, PVOID, PVOID *)
	{
		InitializeCriticalSection(&g_save_lock);
		return TRUE;
	}

	static void lock_saves(void)
	{
		InitOnceExecuteOnce(&g_save_lock_once, init_save_lock_cb, NULL, NULL);
		EnterCriticalSection(&g_save_lock);
	}

	static void unlock_saves(void)
	{
		LeaveCriticalSection(&g_save_lock);
	}

	static char get_root_drive_letter(LPCSTR lpRootPathName)
	{
		if (lpRootPathName && lpRootPathName[0] && lpRootPathName[1] == ':')
		{
			char c = lpRootPathName[0];
			if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
			return c;
		}
		return 'u';
	}

	static bool resolve_save_root(LPCSTR lpRootPathName, char *out_host_root, size_t out_size)
	{
		char const *root = (lpRootPathName && lpRootPathName[0]) ? lpRootPathName : "u:\\";
		if (!port_translate_path_ex(root, true, out_host_root, out_size, NULL))
			return false;
		size_t len = strlen(out_host_root);
		while (len > 0 && (out_host_root[len - 1] == '\\' || out_host_root[len - 1] == '/'))
		{
			if (len == 3 && out_host_root[1] == ':') break;
			out_host_root[--len] = '\0';
		}
		char probe[600];
		_snprintf_s(probe, sizeof(probe), _TRUNCATE, "%s\\.dir", out_host_root);
		port_ensure_parent_dirs(probe);
		CreateDirectoryA(out_host_root, NULL);
		return true;
	}

	static bool read_save_meta(char const *folder_host_path, wchar_t *out_name, size_t out_chars)
	{
		char meta_path[600];
		_snprintf_s(meta_path, sizeof(meta_path), _TRUNCATE, "%s\\%s", folder_host_path, k_save_meta_filename);
		HANDLE h = ::CreateFileA(meta_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (h == INVALID_HANDLE_VALUE) return false;
		s_save_meta_header hdr = {};
		DWORD br = 0;
		bool ok = false;
		if (::ReadFile(h, &hdr, sizeof(hdr), &br, NULL) && br == sizeof(hdr) &&
			hdr.magic == k_save_meta_magic && hdr.name_len < 64 && hdr.name_len < out_chars)
		{
			memset(out_name, 0, out_chars * sizeof(wchar_t));
			if (hdr.name_len == 0)
			{
				ok = true;
			}
			else
			{
				DWORD bytes_want = hdr.name_len * sizeof(wchar_t);
				if (::ReadFile(h, out_name, bytes_want, &br, NULL) && br == bytes_want)
				{
					out_name[hdr.name_len] = L'\0';
					ok = true;
				}
			}
		}
		::CloseHandle(h);
		return ok;
	}

	static bool write_save_meta(char const *folder_host_path, LPCWSTR lpSaveGameName)
	{
		char meta_path[600];
		_snprintf_s(meta_path, sizeof(meta_path), _TRUNCATE, "%s\\%s", folder_host_path, k_save_meta_filename);
		HANDLE h = ::CreateFileA(meta_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (h == INVALID_HANDLE_VALUE) return false;
		size_t wlen = lpSaveGameName ? wcslen(lpSaveGameName) : 0;
		if (wlen > 63) wlen = 63;
		s_save_meta_header hdr = { k_save_meta_magic, (unsigned long)wlen };
		DWORD bw = 0;
		bool ok = ::WriteFile(h, &hdr, sizeof(hdr), &bw, NULL) && bw == sizeof(hdr);
		if (ok && wlen > 0)
		{
			DWORD bytes_write = (DWORD)(wlen * sizeof(wchar_t));
			ok = ::WriteFile(h, lpSaveGameName, bytes_write, &bw, NULL) && bw == bytes_write;
		}
		::CloseHandle(h);
		return ok;
	}

	static void delete_directory_recursive(char const *dir_path)
	{
		char pattern[600];
		_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", dir_path);
		WIN32_FIND_DATAA fd = {};
		HANDLE hf = ::FindFirstFileA(pattern, &fd);
		if (hf != INVALID_HANDLE_VALUE)
		{
			do
			{
				if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
				char child[600];
				_snprintf_s(child, sizeof(child), _TRUNCATE, "%s\\%s", dir_path, fd.cFileName);
				if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
				{
					/* Never recurse into junctions or symlinks. */
					if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ::RemoveDirectoryA(child);
					else ::DeleteFileA(child);
				}
				else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				{
					delete_directory_recursive(child);
				}
				else
				{
					::SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL);
					::DeleteFileA(child);
				}
			} while (::FindNextFileA(hf, &fd));
			::FindClose(hf);
		}
		::RemoveDirectoryA(dir_path);
	}

	struct s_save_find_entry
	{
		WIN32_FIND_DATAA wfd;
		char xbox_dir[64];
		wchar_t display_name[64];
	};

	struct s_save_find_handle
	{
		unsigned long magic;
		size_t index;
		std::vector<s_save_find_entry> entries;
	};

	static unsigned long const k_save_find_magic = 0x53464831UL; /* 'SFH1' */
	static std::unordered_set<s_save_find_handle *> g_live_find_handles;

	struct s_sig_ctx
	{
		BCRYPT_ALG_HANDLE alg;
		BCRYPT_HASH_HANDLE hash;
	};
	static std::unordered_map<HANDLE, s_sig_ctx> g_live_sig_handles;
	static uintptr_t g_next_sig_id = 1;
	static unsigned char const k_save_hmac_key[32] = "FaberH2-SaveGame-HMAC-SHA256-v1";

	static bool find_existing_save_folder(char const *host_root, LPCWSTR name, char *out_folder_name, size_t out_folder_size)
	{
		if (!name) return false;
		char pattern[600];
		_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", host_root);
		WIN32_FIND_DATAA fd = {};
		HANDLE hf = ::FindFirstFileA(pattern, &fd);
		if (hf == INVALID_HANDLE_VALUE) return false;
		bool found = false;
		do
		{
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
			if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
			char sub[600];
			_snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s\\%s", host_root, fd.cFileName);
			wchar_t meta_name[64] = {};
			if (read_save_meta(sub, meta_name, 64) && wcscmp(meta_name, name) == 0)
			{
				_snprintf_s(out_folder_name, out_folder_size, _TRUNCATE, "%s", fd.cFileName);
				found = true;
				break;
			}
		} while (::FindNextFileA(hf, &fd));
		::FindClose(hf);
		return found;
	}
}

extern "C" {

HRESULT __stdcall DmGetXboxName(LPSTR szName, LPDWORD lpdwSize)
{
	if (!szName || !lpdwSize || *lpdwSize == 0) return E_FAIL;
	static char const k_name[] = "openh2-native";
	DWORD len = (DWORD)strlen(k_name);
	if (*lpdwSize <= len) return E_FAIL;
	memcpy(szName, k_name, len + 1);
	*lpdwSize = len;
	return XBDM_NOERR;
}

HRESULT __stdcall DmSendNotificationString(LPCSTR) { return XBDM_NOERR; }
BOOL    __stdcall DmIsDebuggerPresent(void) { return IsDebuggerPresent(); }
HRESULT __stdcall DmWalkLoadedModules(PDM_WALK_MODULES *, DMN_MODLOAD *) { return XBDM_ENDOFLIST; }
HRESULT __stdcall DmCloseLoadedModules(PDM_WALK_MODULES) { return XBDM_NOERR; }
HRESULT __stdcall DmWalkModuleSections(PDM_WALK_MODSECT *, LPCSTR, DMN_SECTIONLOAD *) { return XBDM_ENDOFLIST; }
HRESULT __stdcall DmCloseModuleSections(PDM_WALK_MODSECT) { return XBDM_NOERR; }
HRESULT __stdcall DmGetModuleLongName(LPCSTR, LPSTR, LPDWORD) { return E_FAIL; }
HRESULT __stdcall DmIsFastCAPEnabled(void) { return 0; }
HRESULT __stdcall DmStartProfiling(LPCSTR, DWORD) { return XBDM_NOERR; }
HRESULT __stdcall DmStopProfiling(void) { return XBDM_NOERR; }

HANDLE WINAPI XCalculateSignatureBegin(DWORD)
{
	BCRYPT_ALG_HANDLE alg = NULL;
	BCRYPT_HASH_HANDLE hash = NULL;
	if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
	{
		return INVALID_HANDLE_VALUE;
	}
	if (BCryptCreateHash(alg, &hash, NULL, 0, (PUCHAR)k_save_hmac_key, (ULONG)sizeof(k_save_hmac_key), 0) != 0)
	{
		BCryptCloseAlgorithmProvider(alg, 0);
		return INVALID_HANDLE_VALUE;
	}
	lock_saves();
	HANDLE h = (HANDLE)(g_next_sig_id++);
	if (g_next_sig_id == 0 || h == INVALID_HANDLE_VALUE)
	{
		g_next_sig_id = 2;
		h = (HANDLE)1;
	}
	g_live_sig_handles[h] = { alg, hash };
	unlock_saves();
	return h;
}

DWORD WINAPI XCalculateSignatureUpdate(HANDLE hCalcSig, BYTE const *pbData, ULONG cbData)
{
	if (!pbData && cbData > 0) return ERROR_INVALID_PARAMETER;
	lock_saves();
	auto it = g_live_sig_handles.find(hCalcSig);
	if (it == g_live_sig_handles.end())
	{
		unlock_saves();
		return ERROR_INVALID_HANDLE;
	}
	BCRYPT_HASH_HANDLE hash = it->second.hash;
	unlock_saves();
	if (cbData == 0) return ERROR_SUCCESS;
	return (BCryptHashData(hash, (PUCHAR)pbData, cbData, 0) == 0) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
}

DWORD WINAPI XCalculateSignatureEnd(HANDLE hCalcSig, void *pSig)
{
	lock_saves();
	auto it = g_live_sig_handles.find(hCalcSig);
	if (it == g_live_sig_handles.end())
	{
		unlock_saves();
		return ERROR_INVALID_HANDLE;
	}
	s_sig_ctx ctx = it->second;
	g_live_sig_handles.erase(it);
	unlock_saves();

	unsigned char digest[32] = {};
	NTSTATUS st = BCryptFinishHash(ctx.hash, digest, sizeof(digest), 0);
	BCryptDestroyHash(ctx.hash);
	BCryptCloseAlgorithmProvider(ctx.alg, 0);
	if (st != 0) return ERROR_GEN_FAILURE;
	if (pSig)
	{
		memcpy(pSig, digest, XCALCSIG_SIGNATURE_SIZE <= sizeof(digest) ? XCALCSIG_SIGNATURE_SIZE : sizeof(digest));
	}
	return ERROR_SUCCESS;
}
DWORD  WINAPI XCalculateSignatureGetSize(DWORD) { return XCALCSIG_SIGNATURE_SIZE; }
HANDLE WINAPI XLoadContentSignatures(char const *) { return INVALID_HANDLE_VALUE; }
BOOL   WINAPI XLocateSignatureByName(HANDLE, char const *, DWORD, DWORD, BYTE **, DWORD *) { return FALSE; }
VOID   WINAPI XCloseContentSignatures(HANDLE) {}

DWORD WINAPI XGetLaunchInfo(PDWORD pdwType, LAUNCH_DATA *pData)
{
	if (pdwType) *pdwType = 0;
	if (pData) memset(pData, 0, sizeof(*pData));
	return ERROR_NOT_FOUND;
}

DWORD WINAPI XLaunchNewImage(LPCSTR, LAUNCH_DATA *) { return ERROR_SUCCESS; }
DWORD WINAPI XGetLanguage(void) { return 1; /* English */ }
DWORD WINAPI XGetGameRegion(void) { return 1; /* NA */ }
DWORD WINAPI XGetDiskClusterSize(LPCSTR) { return 16384; }
BOOL  WINAPI XGetDeviceChanges(void *, PDWORD pIns, PDWORD pRem)
{
	if (pIns) *pIns = 0;
	if (pRem) *pRem = 0;
	return FALSE;
}
DWORD WINAPI XGetState(HANDLE, XINPUT_STATE *) { return ERROR_DEVICE_NOT_CONNECTED; }
BOOL  WINAPI XGetAutoLogonFlag(void) { return FALSE; }
BOOL  WINAPI XMountSecondaryUtilityDrive(void) { return TRUE; }

DWORD WINAPI XCreateSaveGame(LPCSTR lpRootPathName, LPCWSTR lpSaveGameName, DWORD dwCreationDisposition, DWORD, LPSTR lpPathBuffer, UINT uSize)
{
	if (!lpSaveGameName || !lpSaveGameName[0]) return ERROR_INVALID_PARAMETER;

	lock_saves();
	char host_root[512] = "";
	if (!resolve_save_root(lpRootPathName, host_root, sizeof(host_root)))
	{
		port_log("XCreateSaveGame: resolve_save_root failed for '%s'", lpRootPathName ? lpRootPathName : "<null>");
		unlock_saves();
		return ERROR_PATH_NOT_FOUND;
	}
	char drive = get_root_drive_letter(lpRootPathName);
	char folder_name[32] = "";
	bool exists = find_existing_save_folder(host_root, lpSaveGameName, folder_name, sizeof(folder_name));

	if (exists)
	{
		if (dwCreationDisposition == CREATE_NEW)
		{
			/* port: reuse stale/ghost folder that only contains SaveMeta.xbx (missing payload files) */
			char ghost_dir[600] = "";
			char ghost_pat[620] = "";
			bool has_payload = false;
			_snprintf_s(ghost_dir, sizeof(ghost_dir), _TRUNCATE, "%s\\%s", host_root, folder_name);
			_snprintf_s(ghost_pat, sizeof(ghost_pat), _TRUNCATE, "%s\\*", ghost_dir);
			WIN32_FIND_DATAA gfd = {};
			HANDLE gh = ::FindFirstFileA(ghost_pat, &gfd);
			if (gh != INVALID_HANDLE_VALUE)
			{
				do
				{
					if (strcmp(gfd.cFileName, ".") == 0 || strcmp(gfd.cFileName, "..") == 0) continue;
					if (_stricmp(gfd.cFileName, k_save_meta_filename) == 0) continue;
					has_payload = true;
					break;
				} while (::FindNextFileA(gh, &gfd));
				::FindClose(gh);
			}
			if (has_payload)
			{
				port_log("XCreateSaveGame: CREATE_NEW collision in '%s\\%s'", host_root, folder_name);
				unlock_saves();
				return ERROR_ALREADY_EXISTS;
			}
			port_log("XCreateSaveGame: reusing stale ghost folder '%s\\%s'", host_root, folder_name);
		}
		if (lpPathBuffer && uSize > 0)
		{
			/* Must be <= 19 chars (c_static_string<20>) and end with '\' */
			int n = _snprintf_s(lpPathBuffer, uSize, _TRUNCATE, "%c:\\%s\\", drive, folder_name);
			if (n < 0 || (UINT)n >= uSize || n > 19)
			{
				port_log("XCreateSaveGame: path buffer too small for '%c:\\%s\\'", drive, folder_name);
				unlock_saves();
				return ERROR_INSUFFICIENT_BUFFER;
			}
		}
		unlock_saves();
		return ERROR_SUCCESS;
	}

	if (dwCreationDisposition == OPEN_EXISTING)
	{
		unlock_saves();
		return ERROR_FILE_NOT_FOUND;
	}

	/* Allocate first unused 8-hex-digit directory (e.g., "00000001") -> "u:\\00000001\\" (12 chars). */
	unsigned long slot = 1;
	bool picked = false;
	char host_folder[600] = "";
	for (; slot < 0x10000UL; slot++)
	{
		_snprintf_s(folder_name, sizeof(folder_name), _TRUNCATE, "%08lX", slot);
		_snprintf_s(host_folder, sizeof(host_folder), _TRUNCATE, "%s\\%s", host_root, folder_name);
		if (::GetFileAttributesA(host_folder) == INVALID_FILE_ATTRIBUTES)
		{
			picked = true;
			break;
		}
	}
	if (!picked)
	{
		unlock_saves();
		return ERROR_DISK_FULL;
	}

	if (!::CreateDirectoryA(host_folder, NULL) && ::GetLastError() != ERROR_ALREADY_EXISTS)
	{
		DWORD err = ::GetLastError();
		unlock_saves();
		return err ? err : ERROR_ACCESS_DENIED;
	}
	if (!write_save_meta(host_folder, lpSaveGameName))
	{
		unlock_saves();
		return ERROR_WRITE_FAULT;
	}

	if (lpPathBuffer && uSize > 0)
	{
		int n = _snprintf_s(lpPathBuffer, uSize, _TRUNCATE, "%c:\\%s\\", drive, folder_name);
		if (n < 0 || (UINT)n >= uSize || n > 19)
		{
			unlock_saves();
			return ERROR_INSUFFICIENT_BUFFER;
		}
	}

	unlock_saves();
	return ERROR_SUCCESS;
}

DWORD WINAPI XDeleteSaveGame(LPCSTR lpRootPathName, LPCWSTR lpSaveGameName)
{
	if (!lpSaveGameName || !lpSaveGameName[0]) return ERROR_INVALID_PARAMETER;

	lock_saves();
	char host_root[512] = "";
	if (!resolve_save_root(lpRootPathName, host_root, sizeof(host_root)))
	{
		unlock_saves();
		return ERROR_PATH_NOT_FOUND;
	}
	char folder_name[32] = "";
	if (!find_existing_save_folder(host_root, lpSaveGameName, folder_name, sizeof(folder_name)))
	{
		unlock_saves();
		return ERROR_FILE_NOT_FOUND;
	}
	char host_folder[600];
	_snprintf_s(host_folder, sizeof(host_folder), _TRUNCATE, "%s\\%s", host_root, folder_name);
	delete_directory_recursive(host_folder);
	unlock_saves();
	return ERROR_SUCCESS;
}

HANDLE WINAPI XFindFirstSaveGame(LPCSTR lpRootPathName, XGAME_FIND_DATA *lpFindGameData)
{
	if (!lpFindGameData)
	{
		::SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_HANDLE_VALUE;
	}

	lock_saves();
	char host_root[512] = "";
	if (!resolve_save_root(lpRootPathName, host_root, sizeof(host_root)))
	{
		unlock_saves();
		::SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}
	char drive = get_root_drive_letter(lpRootPathName);

	s_save_find_handle *sh = new s_save_find_handle();
	sh->magic = k_save_find_magic;
	sh->index = 0;

	char pattern[600];
	_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", host_root);
	WIN32_FIND_DATAA fd = {};
	HANDLE hf = ::FindFirstFileA(pattern, &fd);
	if (hf != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
			if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
			if (strlen(fd.cFileName) > 15) continue; /* keep "<drive>:\\<name>\\" <= 19 chars */
			char sub[600];
			_snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s\\%s", host_root, fd.cFileName);
			s_save_find_entry ent = {};
			if (read_save_meta(sub, ent.display_name, 64))
			{
				ent.wfd = fd;
				_snprintf_s(ent.xbox_dir, sizeof(ent.xbox_dir), _TRUNCATE, "%c:\\%s\\", drive, fd.cFileName);
				sh->entries.push_back(ent);
			}
		} while (::FindNextFileA(hf, &fd));
		::FindClose(hf);
	}
	unlock_saves();

	if (sh->entries.empty())
	{
		delete sh;
		::SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}

	s_save_find_entry const &e = sh->entries[0];
	memset(lpFindGameData, 0, sizeof(*lpFindGameData));
	lpFindGameData->wfd = e.wfd;
	_snprintf_s(lpFindGameData->szSaveGameDirectory, sizeof(lpFindGameData->szSaveGameDirectory), _TRUNCATE, "%s", e.xbox_dir);
	wcsncpy_s(lpFindGameData->szSaveGameName, 64, e.display_name, _TRUNCATE);
	sh->index = 1;
	lock_saves();
	g_live_find_handles.insert(sh);
	unlock_saves();
	::SetLastError(ERROR_SUCCESS);
	return (HANDLE)sh;
}

BOOL WINAPI XFindNextSaveGame(HANDLE hFindGame, XGAME_FIND_DATA *lpFindGameData)
{
	if (!hFindGame || hFindGame == INVALID_HANDLE_VALUE || !lpFindGameData)
	{
		::SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}
	s_save_find_handle *sh = (s_save_find_handle *)hFindGame;
	lock_saves();
	if (g_live_find_handles.find(sh) == g_live_find_handles.end() ||
		sh->magic != k_save_find_magic || sh->index >= sh->entries.size())
	{
		unlock_saves();
		::SetLastError(ERROR_NO_MORE_FILES);
		return FALSE;
	}

	s_save_find_entry const &e = sh->entries[sh->index++];
	memset(lpFindGameData, 0, sizeof(*lpFindGameData));
	lpFindGameData->wfd = e.wfd;
	_snprintf_s(lpFindGameData->szSaveGameDirectory, sizeof(lpFindGameData->szSaveGameDirectory), _TRUNCATE, "%s", e.xbox_dir);
	wcsncpy_s(lpFindGameData->szSaveGameName, 64, e.display_name, _TRUNCATE);
	unlock_saves();
	::SetLastError(ERROR_SUCCESS);
	return TRUE;
}

BOOL WINAPI XFindClose(HANDLE hFindGame)
{
	if (!hFindGame || hFindGame == INVALID_HANDLE_VALUE) return TRUE;
	s_save_find_handle *sh = (s_save_find_handle *)hFindGame;
	lock_saves();
	auto it = g_live_find_handles.find(sh);
	if (it != g_live_find_handles.end())
	{
		g_live_find_handles.erase(it);
		sh->magic = 0;
		delete sh;
	}
	unlock_saves();
	return TRUE;
}

} // extern "C"

/* ---------- profile_fastcap.cpp replacements */

bool fastcap_start_profiling(char const *) { return false; }
void fastcap_stop_profiling(void) {}
bool fastcap_enabled(void) { return false; }
bool profile_fastcap_instrumented(void) { return false; }
void profile_fastcap_reset(void) {}
void profile_fastcap_start_profiling(char const *, long) {}
void profile_fastcap_stop_profiling(bool) {}

/* ---------- xbox_minidump.cpp replacements */

extern "C" char const *k_crash_minidump_file_path = "z:\\crash_minidump.dmp";
extern "C" char const *k_crash_minidump_memory_stream_file_path = "z:\\crash_memory.dmp";

void minidump_now(char const *, char const *) {}
void minidump_initialize(void) {}
void minidump_dispose(void) {}
long minidump_from_exception(char const *, char const *, unsigned long, struct s_exception_information const *) { return 0; }
long upload_minidump_start(long, struct s_file_reference *) { return 0; }
void upload_minidump_complete(void) {}

/* ---------- stack_walk_windows.cpp replacements */

extern void port_crash_symbols_walk_context_with_sink(void const *context_ptr, void (*sink)(char const *line));

static void crash_walk_error_sink(char const *line)
{
	if (line)
	{
		error(_error_log, "%s", line);
	}
}

void stack_walk_initialize(void) {}
void stack_walk_dispose(void) {}
void stack_walk(short) {}
void stack_walk_with_context(struct _iobuf *, short, CONTEXT *ctx)
{
	if (ctx)
	{
		port_crash_symbols_walk_context_with_sink(ctx, crash_walk_error_sink);
		errors_flush();
	}
}

/* ---------- networking/tools/xbox_connection_manager.cpp replacements */

void xbox_connection_initialize(void) {}
void xbox_connection_dispose(void) {}
void xbox_connection_update(void) {}
bool xbox_connection_manager_notify_string(char const *) { return false; }
