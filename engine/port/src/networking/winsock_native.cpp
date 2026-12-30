/* Clean-room Winsock2 / XNet bridge.
 * This is the ONLY translation unit implementing XNet* alongside real <winsock2.h>,
 * avoiding macro/type collisions with networking/transport/winsockx.h.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "port/port_runtime.h"

#pragma pack(push, 1)
struct OH2_XNADDR
{
	IN_ADDR ina;
	IN_ADDR inaOnline;
	WORD wPortOnline;
	BYTE abEnet[6];
	BYTE abOnline[20];
};
struct OH2_XNKID { BYTE ab[8]; };
struct OH2_XNKEY { BYTE ab[16]; };
#pragma pack(pop)

struct OH2_XNQOSINFO
{
	BYTE bFlags;
	BYTE bReserved;
	WORD cProbesXmit;
	WORD cProbesRecv;
	WORD cbData;
	BYTE *pbData;
	WORD wRttMinInMsecs;
	WORD wRttMedInMsecs;
	DWORD dwUpBitsPerSec;
	DWORD dwDnBitsPerSec;
};

struct OH2_XNQOS
{
	unsigned int cxnqos;
	unsigned int cxnqosPending;
	OH2_XNQOSINFO axnqosinfo[1];
};

static CRITICAL_SECTION g_xnet_lock;
static INIT_ONCE g_xnet_once = INIT_ONCE_STATIC_INIT;
static LONG g_xnet_refcount = 0;

struct s_xnet_addr_entry
{
	bool used;
	IN_ADDR ina;
	OH2_XNADDR xnaddr;
	OH2_XNKID xnkid;
};

struct s_xnet_key_entry
{
	bool used;
	OH2_XNKID xnkid;
	OH2_XNKEY xnkey;
};

enum { k_xnet_addr_cap = 256, k_xnet_key_cap = 64 };
static s_xnet_addr_entry g_addr_table[k_xnet_addr_cap] = {};
static s_xnet_key_entry g_key_table[k_xnet_key_cap] = {};
static bool g_qos_listening = false;
static BYTE g_qos_data[1024] = {};
static unsigned int g_qos_data_len = 0;
static DWORD g_qos_bps = 0;
static uint16_t g_bound_game_port = 0;
static uint32_t g_override_public_ipv4 = 0; /* network byte order */

static BOOL CALLBACK init_xnet_lock_cb(PINIT_ONCE, PVOID, PVOID *)
{
	InitializeCriticalSection(&g_xnet_lock);
	return TRUE;
}

static void ensure_xnet_lock(void)
{
	InitOnceExecuteOnce(&g_xnet_once, init_xnet_lock_cb, NULL, NULL);
}

static IN_ADDR get_local_ipv4(void)
{
	IN_ADDR out;
	out.S_un.S_addr = htonl(INADDR_LOOPBACK);

	char host[256] = {};
	if (gethostname(host, sizeof(host) - 1) == 0)
	{
		struct addrinfo hints = {};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_DGRAM;
		struct addrinfo *res = NULL;
		if (getaddrinfo(host, NULL, &hints, &res) == 0 && res)
		{
			for (struct addrinfo *p = res; p; p = p->ai_next)
			{
				struct sockaddr_in *sa = (struct sockaddr_in *)p->ai_addr;
				if (sa->sin_addr.S_un.S_addr != 0 && sa->sin_addr.S_un.S_addr != htonl(INADDR_LOOPBACK))
				{
					out = sa->sin_addr;
					break;
				}
			}
			freeaddrinfo(res);
		}
	}
	return out;
}

extern "C" {

int __stdcall XNetStartup(void const *)
{
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	if (g_xnet_refcount == 0)
	{
		WSADATA wsa = {};
		int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
		if (rc != 0)
		{
			LeaveCriticalSection(&g_xnet_lock);
			port_log("xnet: WSAStartup failed (err=%d)", rc);
			return rc;
		}
		memset(g_addr_table, 0, sizeof(g_addr_table));
		memset(g_key_table, 0, sizeof(g_key_table));
	}
	g_xnet_refcount++;
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetCleanup(void)
{
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	if (g_xnet_refcount > 0)
	{
		g_xnet_refcount--;
		if (g_xnet_refcount == 0)
		{
			WSACleanup();
		}
	}
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetRandom(BYTE *pb, unsigned int cb)
{
	if (!pb || cb == 0) return 0;
	if (cb > 0x7FFFFFFFu) return WSAEINVAL;
	if (BCryptGenRandom(NULL, (PUCHAR)pb, (ULONG)cb, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
	{
		return WSAENOBUFS;
	}
	return 0;
}

int __stdcall XNetCreateKey(OH2_XNKID *pxnkid, OH2_XNKEY *pxnkey)
{
	if (pxnkid) XNetRandom(pxnkid->ab, sizeof(pxnkid->ab));
	if (pxnkey) XNetRandom(pxnkey->ab, sizeof(pxnkey->ab));
	return 0;
}

int __stdcall XNetRegisterKey(OH2_XNKID const *pxnkid, OH2_XNKEY const *pxnkey)
{
	if (!pxnkid || !pxnkey) return WSAEINVAL;
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	int free_idx = -1;
	for (int i = 0; i < k_xnet_key_cap; i++)
	{
		if (g_key_table[i].used && memcmp(&g_key_table[i].xnkid, pxnkid, sizeof(OH2_XNKID)) == 0)
		{
			g_key_table[i].xnkey = *pxnkey;
			LeaveCriticalSection(&g_xnet_lock);
			return 0;
		}
		if (!g_key_table[i].used && free_idx < 0) free_idx = i;
	}
	if (free_idx < 0)
	{
		LeaveCriticalSection(&g_xnet_lock);
		return WSA_NOT_ENOUGH_MEMORY;
	}
	g_key_table[free_idx].used = true;
	g_key_table[free_idx].xnkid = *pxnkid;
	g_key_table[free_idx].xnkey = *pxnkey;
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetUnregisterKey(OH2_XNKID const *pxnkid)
{
	if (!pxnkid) return 0;
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	for (int i = 0; i < k_xnet_key_cap; i++)
	{
		if (g_key_table[i].used && memcmp(&g_key_table[i].xnkid, pxnkid, sizeof(OH2_XNKID)) == 0)
		{
			g_key_table[i].used = false;
			break;
		}
	}
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetXnAddrToInAddr(OH2_XNADDR const *pxna, OH2_XNKID const *pxnkid, IN_ADDR *pina)
{
	if (!pina) return WSAEINVAL;
	if (!pxna)
	{
		pina->S_un.S_addr = htonl(INADDR_LOOPBACK);
		return 0;
	}

	IN_ADDR target = pxna->ina.S_un.S_addr ? pxna->ina : pxna->inaOnline;
	if (target.S_un.S_addr == 0) target.S_un.S_addr = htonl(INADDR_LOOPBACK);
	*pina = target;

	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	int free_idx = -1;
	for (int i = 0; i < k_xnet_addr_cap; i++)
	{
		if (g_addr_table[i].used && g_addr_table[i].ina.S_un.S_addr == target.S_un.S_addr)
		{
			g_addr_table[i].xnaddr = *pxna;
			if (pxnkid) g_addr_table[i].xnkid = *pxnkid;
			LeaveCriticalSection(&g_xnet_lock);
			return 0;
		}
		if (!g_addr_table[i].used && free_idx < 0) free_idx = i;
	}
	if (free_idx < 0)
	{
		LeaveCriticalSection(&g_xnet_lock);
		return WSA_NOT_ENOUGH_MEMORY;
	}
	g_addr_table[free_idx].used = true;
	g_addr_table[free_idx].ina = target;
	g_addr_table[free_idx].xnaddr = *pxna;
	if (pxnkid) g_addr_table[free_idx].xnkid = *pxnkid;
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetInAddrToXnAddr(IN_ADDR const ina, OH2_XNADDR *pxna, OH2_XNKID *pxnkid)
{
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	for (int i = 0; i < k_xnet_addr_cap; i++)
	{
		if (g_addr_table[i].used && g_addr_table[i].ina.S_un.S_addr == ina.S_un.S_addr)
		{
			if (pxna) *pxna = g_addr_table[i].xnaddr;
			if (pxnkid) *pxnkid = g_addr_table[i].xnkid;
			LeaveCriticalSection(&g_xnet_lock);
			return 0;
		}
	}
	LeaveCriticalSection(&g_xnet_lock);

	if (pxna)
	{
		memset(pxna, 0, sizeof(*pxna));
		pxna->ina = ina;
		pxna->inaOnline = ina;
		port_config const *pcfg = port_get_config();
		pxna->wPortOnline = htons((pcfg && pcfg->listen_port) ? pcfg->listen_port : 1000);
	}
	if (pxnkid) memset(pxnkid, 0, sizeof(*pxnkid));
	return 0;
}

int __stdcall XNetUnregisterInAddr(IN_ADDR const ina)
{
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	for (int i = 0; i < k_xnet_addr_cap; i++)
	{
		if (g_addr_table[i].used && g_addr_table[i].ina.S_un.S_addr == ina.S_un.S_addr)
		{
			g_addr_table[i].used = false;
		}
	}
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetConnect(IN_ADDR const) { return 0; }
DWORD __stdcall XNetGetConnectStatus(IN_ADDR const) { return 2; /* XNET_CONNECT_STATUS_CONNECTED */ }

DWORD __stdcall XNetGetTitleXnAddr(OH2_XNADDR *pxna)
{
	if (pxna)
	{
		memset(pxna, 0, sizeof(*pxna));
		IN_ADDR local = get_local_ipv4();
		IN_ADDR online = local;
		if (g_override_public_ipv4 != 0)
		{
			online.S_un.S_addr = g_override_public_ipv4;
		}
		pxna->ina = local;
		pxna->inaOnline = online;
		port_config const *pcfg = port_get_config();
		uint16_t eff_port = g_bound_game_port;
		if (eff_port == 0)
		{
			if (pcfg && pcfg->listen_port != 0)
				eff_port = pcfg->dedicated ? (uint16_t)(pcfg->listen_port + 1) : pcfg->listen_port;
			else
				eff_port = 1000;
		}
		pxna->wPortOnline = htons(eff_port);
		pxna->abEnet[0] = 0x02; /* locally administered unicast MAC */
		pxna->abEnet[1] = 0x48; /* 'H' */
		pxna->abEnet[2] = 0x32; /* '2' */
		pxna->abEnet[3] = (BYTE)(local.S_un.S_un_b.s_b2);
		pxna->abEnet[4] = (BYTE)(local.S_un.S_un_b.s_b3);
		pxna->abEnet[5] = (BYTE)(local.S_un.S_un_b.s_b4 ^ (BYTE)(pxna->wPortOnline & 0xFF));
	}
	return 4; /* XNET_GET_XNADDR_STATIC */
}

void oh2_xnet_set_bound_game_port(uint16_t port)
{
	g_bound_game_port = port;
}

uint16_t oh2_xnet_get_bound_game_port(void)
{
	if (g_bound_game_port != 0) return g_bound_game_port;
	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->listen_port != 0)
		return pcfg->dedicated ? (uint16_t)(pcfg->listen_port + 1) : pcfg->listen_port;
	return 1000;
}

void oh2_xnet_set_public_ipv4(uint32_t ipv4_net)
{
	g_override_public_ipv4 = ipv4_net;
}

void oh2_xnet_build_peer_xnaddr(uint32_t ipv4_net, uint16_t game_port, uint8_t out_xnaddr36[36])
{
	if (!out_xnaddr36) return;
	memset(out_xnaddr36, 0, 36);
	OH2_XNADDR *px = (OH2_XNADDR *)out_xnaddr36;
	px->ina.S_un.S_addr = ipv4_net;
	px->inaOnline.S_un.S_addr = ipv4_net;
	px->wPortOnline = htons(game_port ? game_port : 1000);
	px->abEnet[0] = 0x02;
	px->abEnet[1] = 0x48;
	px->abEnet[2] = 0x32;
	px->abEnet[3] = (BYTE)(px->ina.S_un.S_un_b.s_b2);
	px->abEnet[4] = (BYTE)(px->ina.S_un.S_un_b.s_b3);
	px->abEnet[5] = (BYTE)(px->ina.S_un.S_un_b.s_b4 ^ (BYTE)(px->wPortOnline & 0xFF));
}

uint16_t oh2_xnet_extract_peer_port(void const *xnaddr36)
{
	if (!xnaddr36) return 0;
	OH2_XNADDR const *px = (OH2_XNADDR const *)xnaddr36;
	return ntohs(px->wPortOnline);
}

DWORD __stdcall XNetGetEthernetLinkStatus(void)
{
	/* XNET_ETHERNET_LINK_ACTIVE | XNET_ETHERNET_LINK_100MBPS | XNET_ETHERNET_LINK_FULL_DUPLEX */
	return 0x01u | 0x02u | 0x08u;
}

DWORD __stdcall XNetGetBroadcastVersionStatus(int) { return 0; }

int __stdcall XNetQosListen(OH2_XNKID const *, BYTE const *pb, unsigned int cb, DWORD dwBitsPerSec, DWORD dwFlags)
{
	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	if (dwFlags & 0x10u /* XNET_QOS_LISTEN_RELEASE */)
	{
		g_qos_listening = false;
		g_qos_data_len = 0;
	}
	if (dwFlags & 0x01u /* XNET_QOS_LISTEN_ENABLE */)
	{
		g_qos_listening = true;
	}
	if ((dwFlags & 0x04u /* XNET_QOS_LISTEN_SET_DATA */) && pb && cb > 0)
	{
		if (cb > sizeof(g_qos_data)) cb = sizeof(g_qos_data);
		memcpy(g_qos_data, pb, cb);
		g_qos_data_len = cb;
	}
	if (dwFlags & 0x08u /* XNET_QOS_LISTEN_SET_BPS */)
	{
		g_qos_bps = dwBitsPerSec;
	}
	LeaveCriticalSection(&g_xnet_lock);
	return 0;
}

int __stdcall XNetQosLookup(
	unsigned int cxna,
	OH2_XNADDR const *apxna[],
	OH2_XNKID const *[],
	OH2_XNKEY const *[],
	unsigned int,
	IN_ADDR const [],
	DWORD const [],
	unsigned int cProbes,
	DWORD,
	DWORD,
	void *hEvent,
	OH2_XNQOS **ppxnqos)
{
	if (!ppxnqos || cxna > 1024u)
	{
		if (hEvent) SetEvent((HANDLE)hEvent);
		return WSAEINVAL;
	}
	unsigned int n = cxna > 0 ? cxna : 1;
	size_t alloc_sz = sizeof(OH2_XNQOS) + (size_t)(n - 1) * sizeof(OH2_XNQOSINFO);
	OH2_XNQOS *qos = (OH2_XNQOS *)calloc(1, alloc_sz);
	if (!qos)
	{
		if (hEvent) SetEvent((HANDLE)hEvent);
		return WSA_NOT_ENOUGH_MEMORY;
	}
	qos->cxnqos = cxna;
	qos->cxnqosPending = 0;

	ensure_xnet_lock();
	EnterCriticalSection(&g_xnet_lock);
	for (unsigned int i = 0; i < cxna; i++)
	{
		OH2_XNQOSINFO &info = qos->axnqosinfo[i];
		info.bFlags = 0x01u | 0x02u; /* XNET_QOS_STATUS_COMPLETE | XNET_QOS_STATUS_TARGET_CONTACTED */
		info.cProbesXmit = (WORD)(cProbes ? cProbes : 1);
		info.cProbesRecv = info.cProbesXmit;
		info.wRttMinInMsecs = 1;
		info.wRttMedInMsecs = 1;
		info.dwUpBitsPerSec = g_qos_bps ? g_qos_bps : 1000000u;
		info.dwDnBitsPerSec = g_qos_bps ? g_qos_bps : 1000000u;
		if (g_qos_listening && g_qos_data_len > 0 && apxna && apxna[i])
		{
			info.pbData = (BYTE *)malloc(g_qos_data_len);
			if (info.pbData)
			{
				memcpy(info.pbData, g_qos_data, g_qos_data_len);
				info.cbData = (WORD)g_qos_data_len;
				info.bFlags |= 0x08u; /* XNET_QOS_STATUS_DATA_RECEIVED */
			}
		}
	}
	LeaveCriticalSection(&g_xnet_lock);

	*ppxnqos = qos;
	if (hEvent) SetEvent((HANDLE)hEvent);
	return 0;
}

int __stdcall XNetQosServiceLookup(DWORD, void *hEvent, OH2_XNQOS **ppxnqos)
{
	if (ppxnqos) *ppxnqos = NULL;
	if (hEvent) SetEvent((HANDLE)hEvent);
	return WSAEINVAL;
}

int __stdcall XNetQosRelease(OH2_XNQOS *pxnqos)
{
	if (pxnqos)
	{
		for (unsigned int i = 0; i < pxnqos->cxnqos; i++)
		{
			if (pxnqos->axnqosinfo[i].pbData) free(pxnqos->axnqosinfo[i].pbData);
		}
		free(pxnqos);
	}
	return 0;
}

} // extern "C"
