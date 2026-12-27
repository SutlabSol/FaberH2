/* Clean-room C wrappers forwarding unprefixed zlib symbols used by sep27
 * data_compress.cpp to openh2_zlib (which compiles with /DZ_PREFIX).
 * Do NOT include zlib.h here because openh2_port compiles with /DZ_PREFIX,
 * which would macro-rename compress2/uncompress to z_compress2/z_uncompress.
 */
#ifdef compress2
#undef compress2
#endif
#ifdef uncompress
#undef uncompress
#endif

extern "C" {

int __cdecl z_compress2(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen,
	int level);

int __cdecl z_uncompress(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen);

int __cdecl compress2(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen,
	int level)
{
	return z_compress2(dest, destLen, source, sourceLen, level);
}

int __cdecl uncompress(
	unsigned char *dest,
	unsigned long *destLen,
	unsigned char const *source,
	unsigned long sourceLen)
{
	return z_uncompress(dest, destLen, source, sourceLen);
}

} // extern "C"
