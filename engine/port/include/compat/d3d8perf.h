#ifndef __OPENH2_COMPAT_D3D8PERF_H__
#define __OPENH2_COMPAT_D3D8PERF_H__
#pragma once

/* Clean-room stub for d3d8perf.h. */

#include <xtl.h>

static inline void D3DPERF_BeginEvent(D3DCOLOR, char const *) {}
static inline void D3DPERF_EndEvent(void) {}
static inline void D3DPERF_SetMarker(D3DCOLOR, char const *) {}
static inline HRESULT D3DPERF_GetPushBufferInfo(D3DPUSHBUFFERINFO *pInfo)
{
	if (pInfo) memset(pInfo, 0, sizeof(*pInfo));
	return D3D_OK;
}
static inline void D3DDevice_KickPushBuffer(void) {}
static inline void D3DDevice_BeginVisibilityTest(void) {}
static inline void D3DDevice_EndVisibilityTest(DWORD) {}
static inline HRESULT D3DDevice_GetVisibilityTestResult(DWORD, UINT *pResult, ULONGLONG *pTime)
{
	if (pResult) *pResult = 0;
	if (pTime) *pTime = 0;
	return D3D_OK;
}
typedef void (__cdecl *D3DCALLBACK)(DWORD Context);
static inline void D3DDevice_InsertCallback(DWORD, D3DCALLBACK, DWORD) {}

#endif // __OPENH2_COMPAT_D3D8PERF_H__
