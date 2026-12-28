/* Clean-room C wrappers forwarding unprefixed zlib symbols used by TU 1.5
 * data_compress.cpp and mcc_content.cpp to openh2_zlib (zlib 1.3.2 compiled with /DZ_PREFIX).
 * Also provides safe disabled stubs for legacy 1998 minizip callers (data_mining.cpp, upload_debug.cpp).
 */
#include "zlib_prefixed.h"

#ifdef compress2
#undef compress2
#endif
#ifdef compress3
#undef compress3
#endif
#ifdef uncompress
#undef uncompress
#endif
#ifdef uncompress2
#undef uncompress2
#endif

static unsigned long const k_zlib_compat_max_bytes = 256u * 1024u * 1024u;

extern "C" {

int __cdecl compress2(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen,
	int level)
{
	z_stream stream;
	int err;

	if (!dest || !destLen || (!source && sourceLen != 0))
	{
		return Z_STREAM_ERROR;
	}
	if (*destLen > k_zlib_compat_max_bytes || sourceLen > k_zlib_compat_max_bytes)
	{
		return Z_BUF_ERROR;
	}

	stream.next_in = (z_const Bytef *)source;
	stream.avail_in = (uInt)sourceLen;
	stream.next_out = (Bytef *)dest;
	stream.avail_out = (uInt)*destLen;
	stream.zalloc = (alloc_func)0;
	stream.zfree = (free_func)0;
	stream.opaque = (voidpf)0;

	err = z_deflateInit(&stream, level);
	if (err != Z_OK)
	{
		return err;
	}

	err = z_deflate(&stream, Z_FINISH);
	if (err != Z_STREAM_END)
	{
		z_deflateEnd(&stream);
		return (err == Z_OK) ? Z_BUF_ERROR : err;
	}
	*destLen = stream.total_out;

	return z_deflateEnd(&stream);
}

int __cdecl uncompress(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen)
{
	if (!dest || !destLen || (!source && sourceLen != 0))
	{
		return Z_STREAM_ERROR;
	}
	if (*destLen > k_zlib_compat_max_bytes || sourceLen > k_zlib_compat_max_bytes)
	{
		return Z_BUF_ERROR;
	}

	return z_uncompress((Bytef *)dest, (uLongf *)destLen, (const Bytef *)source, (uLong)sourceLen);
}

int __cdecl compress3(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen,
	int level,
	alloc_func,
	free_func,
	voidpf)
{
	return compress2(dest, destLen, source, sourceLen, level);
}

int __cdecl uncompress2(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen,
	alloc_func,
	free_func,
	voidpf)
{
	return uncompress(dest, destLen, source, sourceLen);
}

/* Safe disabled stubs for legacy 1998 minizip (data_mining.cpp / upload_debug.cpp). */
void * __cdecl zipOpen(char const *, int)
{
	return 0;
}

int __cdecl zipOpenNewFileInZip(
	void *,
	char const *,
	void const *,
	void const *,
	unsigned int,
	void const *,
	unsigned int,
	char const *,
	int,
	int)
{
	return -102;
}

int __cdecl zipWriteInFileInZip(void *, void const *, unsigned int)
{
	return -102;
}

int __cdecl zipCloseFileInZip(void *)
{
	return -102;
}

int __cdecl zipClose(void *, char const *)
{
	return -102;
}

} // extern "C"
