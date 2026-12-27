#ifndef __OPENH2_COMPAT_XBDM_H__
#define __OPENH2_COMPAT_XBDM_H__
#pragma once

/* Clean-room stub for Xbox debug monitor (xbdm.h). */

#include <xtl.h>

#define XBDM_NOERR         0
#define XBDM_ENDOFLIST     ((HRESULT)0x82DA0108L)
#define XBDM_FASTCAPENABLED 1
#define DMN_MODFLAG_XBE    0x0001

typedef void *PDM_WALK_MODULES;
typedef void *PDM_WALK_MODSECT;

struct DMN_MODLOAD
{
	char Name[256];
	PVOID BaseAddress;
	ULONG Size;
	ULONG TimeStamp;
	ULONG CheckSum;
	ULONG Flags;
};

struct DMN_SECTIONLOAD
{
	char Name[16];
	PVOID BaseAddress;
	ULONG Size;
	ULONG Index;
	ULONG Flags;
};

#ifdef __cplusplus
extern "C" {
#endif

HRESULT __stdcall DmGetXboxName(LPSTR szName, LPDWORD lpdwSize);
HRESULT __stdcall DmSendNotificationString(LPCSTR sz);
BOOL    __stdcall DmIsDebuggerPresent(void);
HRESULT __stdcall DmWalkLoadedModules(PDM_WALK_MODULES *ppdwm, DMN_MODLOAD *pdmml);
HRESULT __stdcall DmCloseLoadedModules(PDM_WALK_MODULES pdwm);
HRESULT __stdcall DmWalkModuleSections(PDM_WALK_MODSECT *ppdwms, LPCSTR szModName, DMN_SECTIONLOAD *pdmmsl);
HRESULT __stdcall DmCloseModuleSections(PDM_WALK_MODSECT pdwms);
HRESULT __stdcall DmGetModuleLongName(LPCSTR szShortName, LPSTR szLongName, LPDWORD lpdwSize);
HRESULT __stdcall DmIsFastCAPEnabled(void);
HRESULT __stdcall DmStartProfiling(LPCSTR szFile, DWORD dwDataSize);
HRESULT __stdcall DmStopProfiling(void);

#ifdef __cplusplus
}
#endif

#endif // __OPENH2_COMPAT_XBDM_H__
