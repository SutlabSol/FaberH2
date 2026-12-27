#include "save_guard.h"

#include <stdio.h>
#include <string.h>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

std::string bak_path(char const *host_path)
{
	return std::string(host_path) + ".oh2bak";
}

std::string tmp_bak_path(char const *host_path)
{
	return std::string(host_path) + ".oh2bak.tmp";
}

bool file_exists_and_nonempty(char const *path, unsigned long long *out_size)
{
	if (out_size) *out_size = 0;
	if (!path || !path[0]) return false;
#ifdef _WIN32
	WIN32_FILE_ATTRIBUTE_DATA fad;
	if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) return false;
	if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
	unsigned long long sz = ((unsigned long long)fad.nFileSizeHigh << 32) | (unsigned long long)fad.nFileSizeLow;
	if (out_size) *out_size = sz;
	return sz > 0;
#else
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fclose(f);
	if (sz <= 0) return false;
	if (out_size) *out_size = (unsigned long long)sz;
	return true;
#endif
}

bool atomic_replace(char const *src, char const *dst)
{
#ifdef _WIN32
	return MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
	return rename(src, dst) == 0;
#endif
}

void remove_quiet(char const *path)
{
#ifdef _WIN32
	DeleteFileA(path);
#else
	unlink(path);
#endif
}

} // namespace

bool oh2_save_guard_has_backup(char const *host_path)
{
	if (!host_path || !host_path[0]) return false;
	std::string bp = bak_path(host_path);
	unsigned long long sz = 0;
	return file_exists_and_nonempty(bp.c_str(), &sz);
}

bool oh2_save_guard_recover(char const *host_path)
{
	if (!host_path || !host_path[0]) return false;
	std::string bp = bak_path(host_path);
	std::string tp = tmp_bak_path(host_path);
	remove_quiet(tp.c_str());

	unsigned long long sz = 0;
	if (!file_exists_and_nonempty(bp.c_str(), &sz))
	{
		remove_quiet(bp.c_str());
		return false;
	}
	return atomic_replace(bp.c_str(), host_path);
}

bool oh2_save_guard_begin_write(char const *host_path)
{
	if (!host_path || !host_path[0]) return false;
	std::string bp = bak_path(host_path);
	std::string tp = tmp_bak_path(host_path);

	unsigned long long sz = 0;
	if (!file_exists_and_nonempty(host_path, &sz))
	{
		return true; /* Nothing to back up yet (new file) */
	}

	/* If a backup already exists from an aborted prior write, preserve it rather than overwriting with partial data. */
	unsigned long long bak_sz = 0;
	if (file_exists_and_nonempty(bp.c_str(), &bak_sz))
	{
		return true;
	}

	FILE *in = fopen(host_path, "rb");
	if (!in) return false;
	FILE *out = fopen(tp.c_str(), "wb");
	if (!out)
	{
		fclose(in);
		return false;
	}

	unsigned char buf[65536];
	bool ok = true;
	unsigned long long copied = 0;
	for (;;)
	{
		size_t n = fread(buf, 1, sizeof(buf), in);
		if (n > 0)
		{
			if (fwrite(buf, 1, n, out) != n)
			{
				ok = false;
				break;
			}
			copied += (unsigned long long)n;
		}
		if (n < sizeof(buf))
		{
			if (ferror(in)) ok = false;
			break;
		}
	}

	if (ok)
	{
		if (fflush(out) != 0) ok = false;
#ifdef _WIN32
		HANDLE hf = (HANDLE)_get_osfhandle(_fileno(out));
		if (hf != INVALID_HANDLE_VALUE) FlushFileBuffers(hf);
#else
		fsync(fileno(out));
#endif
	}

	fclose(out);
	fclose(in);

	if (!ok || copied != sz)
	{
		remove_quiet(tp.c_str());
		return false;
	}

	if (!atomic_replace(tp.c_str(), bp.c_str()))
	{
		remove_quiet(tp.c_str());
		return false;
	}
	return true;
}

bool oh2_save_guard_commit(char const *host_path)
{
	if (!host_path || !host_path[0]) return false;
	remove_quiet(tmp_bak_path(host_path).c_str());
	std::string bp = bak_path(host_path);
#ifdef _WIN32
	if (GetFileAttributesA(bp.c_str()) == INVALID_FILE_ATTRIBUTES) return true;
	return DeleteFileA(bp.c_str()) != FALSE;
#else
	remove_quiet(bp.c_str());
	return true;
#endif
}

bool oh2_save_guard_rollback(char const *host_path)
{
	if (!host_path || !host_path[0]) return false;
	return oh2_save_guard_recover(host_path);
}
