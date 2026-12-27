#include <string.h>

/* Clean-room compatibility helpers for libtiff (bcopy, bzero, and unused reader helpers). */

extern "C" {

void bcopy(void const *src, void *dst, unsigned int len)
{
	memmove(dst, src, len);
}

void bzero(void *dst, unsigned int len)
{
	memset(dst, 0, len);
}

void TIFFCvtIEEEFloatToNative(void *, unsigned int, float *) {}
void TIFFCvtNativeToIEEEFloat(void *, unsigned int, float *) {}
int  TIFFGetFieldDefaulted(void *, unsigned int, ...) { return 0; }
int  TIFFReadRGBAImage(void *, unsigned int, unsigned int, unsigned int *, int) { return 0; }
int  TIFFReadScanline(void *, void *, unsigned int, unsigned short) { return -1; }

} // extern "C"
