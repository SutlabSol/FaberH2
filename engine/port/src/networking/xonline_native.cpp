/* Clean-room XOnline stubs for Milestone 1 (offline native execution).
 * Keeping these as C stubs lets the original networking/online/* logic stay intact and compile cleanly.
 */

#include <xtl.h>

extern "C" {

static HRESULT const k_offline_err = (HRESULT)0x80151000L; /* XONLINE_E_LOGON_NO_NETWORK_CONNECTION */

HRESULT __stdcall XOnlineStartup(void *) { return S_OK; }
HRESULT __stdcall XOnlineCleanup(void) { return S_OK; }
DWORD   __stdcall XOnlineGetNatType(void) { return 1; /* XONLINE_NAT_OPEN */ }
void   *__stdcall XOnlineGetLogonUsers(void) { return NULL; }
HRESULT __stdcall XOnlineGetUsers(DWORD, void *) { return k_offline_err; }
HRESULT __stdcall XOnlineLogon(void *, DWORD *, DWORD, void *, void **) { return k_offline_err; }
HRESULT __stdcall XOnlineLogonTaskGetResults(void *) { return k_offline_err; }
HRESULT __stdcall XOnlineChangeLogonUsers(void *, void *, void *) { return k_offline_err; }
HRESULT __stdcall XOnlineChangeLogonUsersTaskGetResults(void *, void *) { return k_offline_err; }
HRESULT __stdcall XOnlineTaskContinue(void *) { return k_offline_err; }
HRESULT __stdcall XOnlineTaskClose(void *) { return S_OK; }
HRESULT __stdcall XOnlineGetServiceInfo(DWORD, void *) { return k_offline_err; }
HRESULT __stdcall XOnlineGetNotificationEx(DWORD, void *, void *) { return k_offline_err; }
HRESULT __stdcall XOnlineNotificationSetState(DWORD, DWORD, void *, DWORD, BYTE const *, DWORD) { return S_OK; }
BOOL    __stdcall XOnlineTitleIdIsSameTitle(DWORD) { return FALSE; }
BOOL    __stdcall XOnlineTitleIdIsSamePublisher(DWORD) { return FALSE; }
HRESULT __stdcall XOnlineTitleUpdate(DWORD) { return k_offline_err; }
HRESULT __stdcall XOnlineOfferingIsNewContentAvailable(DWORD, void *, void *) { return k_offline_err; }

} // extern "C"
