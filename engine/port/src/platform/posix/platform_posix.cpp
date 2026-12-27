#if defined(OPENH2_PLATFORM_LINUX) || defined(OPENH2_PLATFORM_ANDROID)

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(OPENH2_PLATFORM_ANDROID)
#include <android/log.h>
#endif

namespace openh2_posix
{

uint64_t monotonic_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
}

void sleep_ms(uint32_t ms)
{
	struct timespec req;
	req.tv_sec = (time_t)(ms / 1000u);
	req.tv_nsec = (long)((ms % 1000u) * 1000000u);
	while (nanosleep(&req, &req) == -1 && errno == EINTR)
	{
	}
}

void normalize_path_separators(char *path)
{
	if (!path) return;
	for (char *p = path; *p; ++p)
	{
		if (*p == '\\') *p = '/';
	}
}

bool ensure_directory(char const *path)
{
	if (!path || !path[0]) return false;
	char buf[512];
	strncpy(buf, path, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	normalize_path_separators(buf);

	size_t len = strlen(buf);
	for (size_t i = 1; i <= len; ++i)
	{
		if (buf[i] == '/' || buf[i] == '\0')
		{
			char saved = buf[i];
			buf[i] = '\0';
			if (mkdir(buf, 0755) != 0 && errno != EEXIST)
			{
				buf[i] = saved;
				return false;
			}
			buf[i] = saved;
		}
	}
	return true;
}

void *reserve_virtual_memory(void *preferred_addr, size_t size_bytes)
{
	int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_FIXED_NOREPLACE)
	if (preferred_addr) flags |= MAP_FIXED_NOREPLACE;
#endif
	void *ptr = mmap(preferred_addr, size_bytes, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (ptr == MAP_FAILED)
	{
		return NULL;
	}
	return ptr;
}

void release_virtual_memory(void *ptr, size_t size_bytes)
{
	if (ptr && size_bytes > 0)
	{
		munmap(ptr, size_bytes);
	}
}

void platform_log(char const *fmt, ...)
{
	char msg[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(msg, sizeof(msg), fmt, args);
	va_end(args);

#if defined(OPENH2_PLATFORM_ANDROID)
	__android_log_print(ANDROID_LOG_INFO, "OpenH2", "%s", msg);
#else
	fprintf(stderr, "[OpenH2] %s\n", msg);
#endif
}

} // namespace openh2_posix

#endif // OPENH2_PLATFORM_LINUX || OPENH2_PLATFORM_ANDROID
