#ifndef __OPENH2_COMPAT_XTL_H__
#define __OPENH2_COMPAT_XTL_H__
#pragma once

/* Clean-room Windows compatibility header standing in for the Xbox SDK's xtl.h.
 * Never includes winsock/winsock2 (networking/transport/winsockx.h owns sockets).
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <mmsystem.h>

/* Undefine Win32 macros that collide with Halo 2 identifiers.
 * Intentionally keep WAIT_TIMEOUT because cseries/threads_windows.cpp uses it.
 */
#undef interface
#undef small
#undef near
#undef far
#undef NEAR
#undef FAR
#undef min
#undef max
#undef ERROR
#undef TRANSPARENT
#undef DELETE
#undef OPAQUE
#undef RELATIVE
#undef ABSOLUTE
#undef IGNORE

/* ---------- Virtualized Win32 file I/O wrappers (implemented in port/src/platform/files_native.cpp) */

#ifdef __cplusplus
extern "C" {
#endif
HANDLE WINAPI port_CreateFileA(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
BOOL   WINAPI port_CreateDirectoryA(LPCSTR, LPSECURITY_ATTRIBUTES);
BOOL   WINAPI port_DeleteFileA(LPCSTR);
BOOL   WINAPI port_ReadFile(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
BOOL   WINAPI port_WriteFile(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
DWORD  WINAPI port_GetFileSize(HANDLE, LPDWORD);
DWORD  WINAPI port_SetFilePointer(HANDLE, LONG, PLONG, DWORD);
BOOL   WINAPI port_SetEndOfFile(HANDLE);
BOOL   WINAPI port_FlushFileBuffers(HANDLE);
BOOL   WINAPI port_CloseHandle(HANDLE);
BOOL   WINAPI port_GetDiskFreeSpaceExA(LPCSTR, PULARGE_INTEGER, PULARGE_INTEGER, PULARGE_INTEGER);
#ifdef __cplusplus
}
#endif

#ifndef OPENH2_RAW_WIN32_FILE_IO
#undef CreateFile
#undef CreateFileA
#undef CreateDirectory
#undef CreateDirectoryA
#undef DeleteFile
#undef DeleteFileA
#undef ReadFile
#undef WriteFile
#undef GetFileSize
#undef SetFilePointer
#undef SetEndOfFile
#undef FlushFileBuffers
#undef CloseHandle
#undef GetDiskFreeSpaceEx
#undef GetDiskFreeSpaceExA
#define CreateFile       port_CreateFileA
#define CreateFileA      port_CreateFileA
#define CreateDirectory  port_CreateDirectoryA
#define CreateDirectoryA port_CreateDirectoryA
#define DeleteFile       port_DeleteFileA
#define DeleteFileA      port_DeleteFileA
#define ReadFile         port_ReadFile
#define WriteFile        port_WriteFile
#define GetFileSize      port_GetFileSize
#define SetFilePointer   port_SetFilePointer
#define SetEndOfFile     port_SetEndOfFile
#define FlushFileBuffers port_FlushFileBuffers
#define CloseHandle      port_CloseHandle
#define GetDiskFreeSpaceEx  port_GetDiskFreeSpaceExA
#define GetDiskFreeSpaceExA port_GetDiskFreeSpaceExA
#endif

/* ---------- basic Xbox macros/types */

#ifndef D3D_OK
#define D3D_OK ((HRESULT)0L)
#endif
#ifndef D3DERR_TESTINCOMPLETE
#define D3DERR_TESTINCOMPLETE ((HRESULT)0x88760879L)
#endif

#ifndef PAGE_WRITECOMBINE
#define PAGE_WRITECOMBINE 0x400
#endif

typedef DWORD D3DCOLOR;
typedef float D3DVALUE;

#ifndef D3DCOLOR_ARGB
#define D3DCOLOR_ARGB(a, r, g, b) \
	((D3DCOLOR)((((a) & 0xff) << 24) | (((r) & 0xff) << 16) | (((g) & 0xff) << 8) | ((b) & 0xff)))
#endif

#ifndef D3DCOLORWRITEENABLE_RED
#define D3DCOLORWRITEENABLE_RED   (1UL << 0)
#define D3DCOLORWRITEENABLE_GREEN (1UL << 1)
#define D3DCOLORWRITEENABLE_BLUE  (1UL << 2)
#define D3DCOLORWRITEENABLE_ALPHA (1UL << 3)
#define D3DCOLORWRITEENABLE_ALL   0x0000000FUL
#endif

/* ---------- Direct3D8 Xbox resource structs (exact verified byte sizes) */

struct D3DResource
{
	DWORD Common;
	DWORD Data;
	DWORD Lock;
};

struct D3DVertexBuffer : D3DResource
{
};

struct D3DBaseTexture : D3DResource
{
	DWORD Format;
	DWORD Size;
};

struct D3DTexture : D3DBaseTexture {};
struct D3DCubeTexture : D3DBaseTexture {};
struct D3DVolumeTexture : D3DBaseTexture {};

struct D3DSurface : D3DResource
{
	DWORD Format;
	DWORD Size;
};

struct D3DPalette : D3DResource {};

struct D3DPushBuffer : D3DResource
{
	DWORD Size;
	DWORD AllocationSize;
};

struct D3DPUSHBUFFERINFO
{
	DWORD Size;
	DWORD AllocationSize;
	DWORD BytesUsed;
	DWORD NumFixups;
	DWORD PushBufferBytesWritten;
};

/* 60 DWORDs (240 bytes) matching s_shader_postprocess_definition / shader_definitions.h */
struct D3DPIXELSHADERDEF
{
	DWORD PSAlphaInputs[8];
	DWORD PSFinalCombinerInputsABCD;
	DWORD PSFinalCombinerInputsEFG;
	DWORD PSConstant0[8];
	DWORD PSConstant1[8];
	DWORD PSAlphaOutputs[8];
	DWORD PSCombinerCount;
	DWORD PSTextureModes;
	DWORD PSDotMapping;
	DWORD PSInputTexture;
	DWORD PSC0Mapping;
	DWORD PSC1Mapping;
	DWORD PSFinalCombinerConstants;
	DWORD PSFinalCombinerConstant0;
	DWORD PSFinalCombinerConstant1;
	DWORD PSRGBOutputs[8];
	DWORD PSRGBInputs[8];
	DWORD PSCompareMode;
};

static_assert(sizeof(D3DVertexBuffer) == 12, "D3DVertexBuffer must be 12 bytes");
static_assert(sizeof(D3DBaseTexture) == 20, "D3DBaseTexture must be 20 bytes");
static_assert(sizeof(D3DPIXELSHADERDEF) == 240, "D3DPIXELSHADERDEF must be 240 bytes");

struct D3DRECT
{
	LONG x1;
	LONG y1;
	LONG x2;
	LONG y2;
};

/* ---------- Direct3D8 constants & enums */

#define D3DCOMMON_TYPE_VERTEXBUFFER 0x00000000UL
#define D3DCOMMON_TYPE_INDEXBUFFER  0x00010000UL
#define D3DCOMMON_TYPE_PUSHBUFFER   0x00020000UL
#define D3DCOMMON_TYPE_PALETTE      0x00030000UL
#define D3DCOMMON_TYPE_TEXTURE      0x00040000UL
#define D3DCOMMON_TYPE_SURFACE      0x00050000UL

#define D3DTEXTURE_ALIGNMENT         128
#define D3DTEXTURE_CUBEFACE_ALIGNMENT 128
#define D3DTEXTURE_PITCH_ALIGNMENT   64

#define D3DFORMAT_DIMENSION_SHIFT    4
#define D3DFORMAT_FORMAT_SHIFT       8
#define D3DFORMAT_MIPMAP_SHIFT       16
#define D3DFORMAT_USIZE_SHIFT        20
#define D3DFORMAT_VSIZE_SHIFT        24
#define D3DFORMAT_PSIZE_SHIFT        28
#define D3DFORMAT_DMACHANNEL_A       0x00000001UL
#define D3DFORMAT_CUBEMAP            0x00000004UL
#define D3DFORMAT_BORDERSOURCE_COLOR 0x00000008UL

#define D3DSIZE_HEIGHT_SHIFT         12
#define D3DSIZE_PITCH_SHIFT          24

#define D3DZ_MAX_D24S8               16777215.0f

enum D3DPRIMITIVETYPE
{
	D3DPT_POINTLIST     = 1,
	D3DPT_LINELIST      = 2,
	D3DPT_LINELOOP      = 3,
	D3DPT_LINESTRIP     = 4,
	D3DPT_TRIANGLELIST  = 5,
	D3DPT_TRIANGLESTRIP = 6,
	D3DPT_TRIANGLEFAN   = 7,
	D3DPT_QUADLIST      = 8,
	D3DPT_QUADSTRIP     = 9,
	D3DPT_POLYGON       = 10
};

enum D3DRENDERSTATETYPE
{
	D3DRS_PSALPHAINPUTS0 = 0,
	D3DRS_ZENABLE,
	D3DRS_ZFUNC,
	D3DRS_ZWRITEENABLE,
	D3DRS_ZBIAS,
	D3DRS_FILLMODE,
	D3DRS_CULLMODE,
	D3DRS_ALPHABLENDENABLE,
	D3DRS_SRCBLEND,
	D3DRS_DESTBLEND,
	D3DRS_BLENDOP,
	D3DRS_BLENDCOLOR,
	D3DRS_ALPHATESTENABLE,
	D3DRS_ALPHAREF,
	D3DRS_ALPHAFUNC,
	D3DRS_STENCILENABLE,
	D3DRS_STENCILFUNC,
	D3DRS_STENCILREF,
	D3DRS_STENCILMASK,
	D3DRS_STENCILWRITEMASK,
	D3DRS_STENCILZFAIL,
	D3DRS_STENCILFAIL,
	D3DRS_STENCILPASS,
	D3DRS_COLORWRITEENABLE,
	D3DRS_FOGCOLOR,
	D3DRS_LINEWIDTH,
	D3DRS_POINTSIZE,
	D3DRS_POINTSPRITEENABLE,
	D3DRS_POINTSCALEENABLE,
	D3DRS_POINTSCALE_A,
	D3DRS_POINTSCALE_B,
	D3DRS_POINTSCALE_C,
	D3DRS_MULTISAMPLERENDERTARGETMODE,
	D3DRS_SAMPLEALPHA,
	D3DRS_STIPPLEENABLE,
	D3DRS_DEPTHCLIPCONTROL,
	D3DRS_FORCE_DWORD = 0x7fffffff
};

enum D3DTEXTURESTAGESTATETYPE
{
	D3DTSS_ADDRESSU = 0,
	D3DTSS_ADDRESSV,
	D3DTSS_ADDRESSW,
	D3DTSS_MAGFILTER,
	D3DTSS_MINFILTER,
	D3DTSS_MIPFILTER,
	D3DTSS_MIPMAPLODBIAS,
	D3DTSS_MAXMIPLEVEL,
	D3DTSS_MAXANISOTROPY,
	D3DTSS_ALPHAKILL,
	D3DTSS_COLORSIGN,
	D3DTSS_BUMPENVMAT00,
	D3DTSS_BUMPENVMAT01,
	D3DTSS_BUMPENVMAT10,
	D3DTSS_BUMPENVMAT11,
	D3DTSS_FORCE_DWORD = 0x7fffffff
};

enum
{
	D3DBLEND_ZERO          = 0,
	D3DBLEND_ONE           = 1,
	D3DBLEND_SRCALPHA      = 0x0302,
	D3DBLEND_INVSRCALPHA   = 0x0303,
	D3DBLEND_CONSTANTCOLOR = 0x8001,

	D3DBLENDOP_ADD         = 0x8006,

	D3DCMP_ALWAYS          = 0x0207,
	D3DCMP_GREATER         = 0x0204,
	D3DCMP_GREATEREQUAL    = 0x0206,
	D3DCMP_LESSEQUAL       = 0x0203,

	D3DCULL_NONE           = 0,
	D3DCULL_CW             = 0x0900,
	D3DCULL_CCW            = 0x0901,

	D3DFILL_SOLID          = 0x1B02,

	D3DSTENCILOP_KEEP      = 0x1E00,
	D3DSTENCILOP_REPLACE   = 0x1E01,

	D3DTADDRESS_WRAP       = 1,
	D3DTADDRESS_CLAMP      = 3,

	D3DTALPHAKILL_DISABLE  = 0,

	D3DTEXF_NONE           = 0,
	D3DTEXF_POINT          = 1,
	D3DTEXF_LINEAR         = 2,

	D3DDCC_CLAMP           = 0,

	D3DMULTISAMPLEMODE_1X  = 0,
	D3DMULTISAMPLEMODE_4X  = 2,

	D3DZB_FALSE            = 0,
	D3DZB_TRUE             = 1,
	D3DZB_USEW             = 2,

	D3DVSDE_VERTEX         = 0,
	D3DVSDE_POSITION       = 0,
	D3DVSDE_DIFFUSE        = 3,
	D3DVSDE_BACKSPECULAR   = 6,
	D3DVSDE_TEXCOORD0      = 9,

	D3DCALLBACK_READ       = 0,
	D3DCALLBACK_WRITE      = 1,

	D3DWAIT_PRESENT        = 1,
	D3DWAIT_BLOCKUNTILIDLE = 2,
	D3DWAIT_BLOCKONFENCE   = 3,
	D3DWAIT_PUSHBUFFER     = 4,
	D3DWAIT_OBJECTLOCK     = 5
};

/* ---------- NV2A pixel shader combiner helper macros (clean-room bitpacking) */

#define PS_COMBINERCOUNT(count, flags) (((count) & 0xF) | ((flags) & 0xFFF0))
#define PS_COMBINERCOUNT_MUX_LSB   0x0000
#define PS_COMBINERCOUNT_MUX_MSB   0x0100
#define PS_COMBINERCOUNT_SAME_C0   0x0000
#define PS_COMBINERCOUNT_UNIQUE_C0 0x1000
#define PS_COMBINERCOUNT_SAME_C1   0x0000
#define PS_COMBINERCOUNT_UNIQUE_C1 0x10000

#define PS_TEXTUREMODES(t0, t1, t2, t3) (((t0) & 0x1F) | (((t1) & 0x1F) << 5) | (((t2) & 0x1F) << 10) | (((t3) & 0x1F) << 15))
#define PS_TEXTUREMODES_NONE      0
#define PS_TEXTUREMODES_PROJECT2D 1

#define PS_INPUTTEXTURE(t0, t1, t2, t3) (((t0) & 0x3) | (((t1) & 0x3) << 16) | (((t2) & 0x3) << 20) | (((t3) & 0x3) << 24))
#define PS_DOTMAPPING(t0, t1, t2, t3)   (((t0) & 0xF) | (((t1) & 0xF) << 4) | (((t2) & 0xF) << 8) | (((t3) & 0xF) << 12))
#define PS_COMPAREMODE(t0, t1, t2, t3)  (((t0) & 0xF) | (((t1) & 0xF) << 4) | (((t2) & 0xF) << 8) | (((t3) & 0xF) << 12))

#define PS_COMBINERINPUTS(a, b, c, d) ((((a) & 0xFF) << 24) | (((b) & 0xFF) << 16) | (((c) & 0xFF) << 8) | ((d) & 0xFF))
#define PS_COMBINEROUTPUTS(ab, cd, mux_sum, flags) (((ab) & 0xF) << 4 | ((cd) & 0xF) | (((mux_sum) & 0xF) << 8) | ((flags) & 0xFFFFF000))
#define PS_FINALCOMBINERCONSTANTS(c0, c1, flags) (((c0) & 0xF) | (((c1) & 0xF) << 4) | ((flags) & 0xFF00))

#define PS_COMBINEROUTPUT_IDENTITY       0x0000
#define PS_COMBINEROUTPUT_SHIFTLEFT_1    0x1000
#define PS_COMBINEROUTPUT_SHIFTLEFT_2    0x2000
#define PS_COMBINEROUTPUT_AB_DOT_PRODUCT 0x4000
#define PS_COMBINEROUTPUT_CD_DOT_PRODUCT 0x8000
#define PS_COMBINEROUTPUT_AB_CD_MUX      0x10000

#define PS_FINALCOMBINERSETTING_CLAMP_SUM 0x80
#define PS_GLOBALFLAGS_TEXMODE_ADJUST     0x100

#define PS_CHANNEL_RGB   0x00
#define PS_CHANNEL_BLUE  0x00
#define PS_CHANNEL_ALPHA 0x10

#define PS_INPUTMAPPING_SIGNED_IDENTITY 0x00
#define PS_INPUTMAPPING_SIGNED_NEGATE   0x20
#define PS_INPUTMAPPING_EXPAND_NORMAL   0x40
#define PS_INPUTMAPPING_HALFBIAS_NORMAL 0x80
#define PS_INPUTMAPPING_UNSIGNED_INVERT 0x20

#define PS_REGISTER_ZERO         0x00
#define PS_REGISTER_C0           0x01
#define PS_REGISTER_C1           0x02
#define PS_REGISTER_V0           0x04
#define PS_REGISTER_V1           0x05
#define PS_REGISTER_T0           0x08
#define PS_REGISTER_T1           0x09
#define PS_REGISTER_T2           0x0A
#define PS_REGISTER_T3           0x0B
#define PS_REGISTER_R0           0x0C
#define PS_REGISTER_R1           0x0D
#define PS_REGISTER_EF_PROD      0x0E
#define PS_REGISTER_DISCARD      0x00
#define PS_REGISTER_ONE          0x20
#define PS_REGISTER_NEGATIVE_ONE 0x60

/* ---------- D3DDevice static interface called outside rasterizer/xbox/ */

struct D3DDevice
{
	static void Begin(D3DPRIMITIVETYPE PrimitiveType);
	static void End(void);
	static HRESULT BeginVisibilityTest(void);
	static HRESULT EndVisibilityTest(DWORD Index);
	static HRESULT GetVisibilityTestResult(DWORD Index, DWORD *pResult, ULONGLONG *pTime);
	static HRESULT GetVisibilityTestResult(DWORD Index, UINT *pResult, ULONGLONG *pTime);
	static void GetRenderState(D3DRENDERSTATETYPE State, DWORD *pValue);
	static void SetRenderState(D3DRENDERSTATETYPE State, DWORD Value);
	static void SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value);
	static HRESULT SetPixelShader(DWORD Handle);
	static HRESULT SetPixelShaderProgram(D3DPIXELSHADERDEF const *pPSDef);
	static void SetScissors(DWORD Count, BOOL Exclusive, D3DRECT const *pRects);
	static void SetVertexShaderConstant(INT Register, void const *pConstantData, DWORD ConstantCount);
	static void SetVertexData2f(INT Register, float a, float b);
	static void SetVertexData4f(INT Register, float a, float b, float c, float d);
	static void SetVertexDataColor(INT Register, D3DCOLOR Color);
};

struct IDirect3DDevice8;
HRESULT IDirect3DDevice8_PersistDisplay(D3DDevice *pDevice);
void    IDirect3DBaseTexture8_Register(D3DBaseTexture *pTexture, void *pBase);
BOOL    IDirect3DBaseTexture8_IsBusy(D3DBaseTexture *pTexture);
void    IDirect3DBaseTexture8_BlockUntilNotBusy(D3DBaseTexture *pTexture);
void    IDirect3DDevice8_KickPushBuffer(D3DDevice *pDevice);
BOOL    IDirect3DDevice8_IsBusy(D3DDevice *pDevice);
inline void IDirect3DDevice8_KickPushBuffer(IDirect3DDevice8 *pDevice) { IDirect3DDevice8_KickPushBuffer((D3DDevice *)pDevice); }
inline BOOL IDirect3DDevice8_IsBusy(IDirect3DDevice8 *pDevice) { return IDirect3DDevice8_IsBusy((D3DDevice *)pDevice); }
void    IDirect3DDevice8_Begin(D3DDevice *pDevice, D3DPRIMITIVETYPE PrimitiveType);
void    IDirect3DDevice8_End(D3DDevice *pDevice);
void    IDirect3DDevice8_SetVertexData4f(D3DDevice *pDevice, INT Register, float a, float b, float c, float d);

/* ---------- Xbox DirectSound constants */

#ifndef DSBVOLUME_MIN
#define DSBVOLUME_MIN    (-10000)
#endif
#ifndef DSBVOLUME_HW_MIN
#define DSBVOLUME_HW_MIN (-10000)
#endif
#ifndef DSBVOLUME_MAX
#define DSBVOLUME_MAX    0
#endif
#ifndef DSBPITCH_MIN
#define DSBPITCH_MIN     (-4096)
#endif
#ifndef DSBPITCH_MAX
#define DSBPITCH_MAX     4096
#endif

#define DSMIXBIN_ASSIGNMENT_MAX 8
#define DSMIXBIN_COUNT          32

#define DSMIXBIN_FRONT_LEFT    0
#define DSMIXBIN_FRONT_RIGHT   1
#define DSMIXBIN_FRONT_CENTER  2
#define DSMIXBIN_LOW_FREQUENCY 3
#define DSMIXBIN_BACK_LEFT     4
#define DSMIXBIN_BACK_RIGHT    5

typedef struct _DSMIXBINVOLUMEPAIR
{
	DWORD dwMixBin;
	LONG  lVolume;
} DSMIXBINVOLUMEPAIR;

typedef struct _DSMIXBINS
{
	DWORD dwMixBinCount;
	DSMIXBINVOLUMEPAIR *lpMixBinVolumePairs;
} DSMIXBINS;

struct DSVOICEPROPS
{
	DWORD dwMixBinCount;
	DSMIXBINVOLUMEPAIR MixBinVolumePairs[DSMIXBIN_ASSIGNMENT_MAX];
};

struct XGAME_FIND_DATA
{
	WIN32_FIND_DATAA wfd;
	char szSaveGameDirectory[64];
	wchar_t szSaveGameName[64];
};

/* ---------- Xbox XINPUT structs (used by test/xcr.h) */

struct XINPUT_GAMEPAD
{
	WORD wButtons;
	BYTE bAnalogButtons[8];
	SHORT sThumbLX;
	SHORT sThumbLY;
	SHORT sThumbRX;
	SHORT sThumbRY;
};

struct XINPUT_STATE
{
	DWORD dwPacketNumber;
	XINPUT_GAMEPAD Gamepad;
};

struct XINPUT_CAPABILITIES
{
	BYTE Type;
	BYTE SubType;
	XINPUT_GAMEPAD In;
	struct { BYTE Feedback[4]; } Out;
};

struct XINPUT_FEEDBACK_HEADER
{
	DWORD dwStatus;
	HANDLE hEvent;
	BYTE Reserved[58];
};

struct XINPUT_RUMBLE
{
	WORD wLeftMotorSpeed;
	WORD wRightMotorSpeed;
};

struct XINPUT_FEEDBACK
{
	XINPUT_FEEDBACK_HEADER Header;
	union
	{
		XINPUT_RUMBLE Rumble;
	};
};

struct XINPUT_POLLING_PARAMETERS
{
	BYTE fAutoPoll : 1;
	BYTE fInterruptOut : 1;
	BYTE ReservedMBZ1 : 6;
	BYTE bInputInterval;
	BYTE bOutputInterval;
	BYTE ReservedMBZ2;
};

/* ---------- Xbox memory allocator types & API */

enum
{
	eXALLOCAllocatorId_DSOUND = 0,
	eXALLOCAllocatorId_XVOICE = 1,
	eXALLOCAllocatorId_XHV    = 2,
	eXALLOCAllocatorId_GameMax = 127
};

#define XALLOC_ALIGNMENT_16 0x04

typedef struct _XALLOC_ATTRIBUTES
{
	DWORD dwObjectType : 13;
	DWORD dwHeapTracksAttributes : 1;
	DWORD dwMustSucceed : 1;
	DWORD dwFixedSize : 1;
	DWORD dwAllocatorId : 8;
	DWORD dwAlignment : 4;
	DWORD dwMemoryProtect : 2;
	DWORD dwZeroInitialize : 1;
	DWORD dwMemoryType : 1;
} XALLOC_ATTRIBUTES;

#ifdef __cplusplus
extern "C" {
#endif

LPVOID WINAPI XPhysicalAlloc(SIZE_T dwSize, ULONG_PTR ulPhysicalAddress, ULONG_PTR ulAlignment, DWORD flProtect);
void   WINAPI XPhysicalFree(LPVOID lpAddress);
void   WINAPI XPhysicalProtect(LPVOID lpAddress, SIZE_T dwSize, DWORD flNewProtect);
DWORD  WINAPI XQueryMemoryProtect(LPVOID lpAddress);

void   *WINAPI XMemAlloc(SIZE_T dwSize, DWORD dwAllocAttributes);
void    WINAPI XMemFree(void *pAddress, DWORD dwAllocAttributes);
SIZE_T  WINAPI XMemSize(void *pAddress, DWORD dwAllocAttributes);
void   *WINAPI XMemAllocDefault(SIZE_T dwSize, DWORD dwAllocAttributes);
void    WINAPI XMemFreeDefault(void *pAddress, DWORD dwAllocAttributes);
SIZE_T  WINAPI XMemSizeDefault(void *pAddress, DWORD dwAllocAttributes);
void   *WINAPI XMemAlloc_Internal(SIZE_T dwSize, DWORD dwAllocAttributes);
void    WINAPI XMemFree_Internal(void *pAddress, DWORD dwAllocAttributes);
SIZE_T  WINAPI XMemSize_Internal(void *pAddress, DWORD dwAllocAttributes);

/* ---------- Xbox signature API */

#define XCALCSIG_FLAG_SAVE_GAME    0x00000000UL
#define XCALCSIG_FLAG_NON_ROAMABLE 0x00000001UL
#define XCALCSIG_FLAG_CONTENT      0x00000002UL
#define XCALCSIG_FLAG_DIGEST       0x00000004UL
#define XCALCSIG_FLAG_ONLINE       0x00000008UL
#define XCALCSIG_SIGNATURE_SIZE    20

struct XCALCSIG_SIGNATURE
{
	BYTE Signature[XCALCSIG_SIGNATURE_SIZE];
};

HANDLE WINAPI XCalculateSignatureBegin(DWORD dwFlags);
DWORD  WINAPI XCalculateSignatureUpdate(HANDLE hCalcSig, BYTE const *pbData, ULONG cbData);
DWORD  WINAPI XCalculateSignatureEnd(HANDLE hCalcSig, void *pSignature);
DWORD  WINAPI XCalculateSignatureGetSize(DWORD dwFlags);
HANDLE WINAPI XLoadContentSignatures(char const *szDir);
BOOL   WINAPI XLocateSignatureByName(HANDLE hSigs, char const *szName, DWORD dwReserved1, DWORD dwReserved2, BYTE **ppbSig, DWORD *pcbSig);
VOID   WINAPI XCloseContentSignatures(HANDLE hSigs);

/* ---------- Xbox launch / dashboard / system info API */

#define MAX_LAUNCH_DATA_SIZE 3072
#define LDT_TITLE 0
#define LDT_FROM_DASHBOARD 2

#define XLD_LAUNCH_DASHBOARD_MAIN_MENU              0
#define XLD_LAUNCH_DASHBOARD_MEMORY                 1
#define XLD_LAUNCH_DASHBOARD_NETWORK_CONFIGURATION  2
#define XLD_LAUNCH_DASHBOARD_NEW_ACCOUNT_SIGNUP     3
#define XLD_LAUNCH_DASHBOARD_ACCOUNT_MANAGEMENT     4
#define XLD_LAUNCH_DASHBOARD_ONLINE_MENU            5

struct LAUNCH_DATA
{
	BYTE Data[MAX_LAUNCH_DATA_SIZE];
};

struct LD_LAUNCH_DASHBOARD
{
	DWORD dwReason;
	DWORD dwContext;
	DWORD dwParameter1;
	DWORD dwParameter2;
};

DWORD WINAPI XGetLaunchInfo(PDWORD pdwLaunchDataType, LAUNCH_DATA *pLaunchData);
DWORD WINAPI XLaunchNewImage(LPCSTR lpTitlePath, LAUNCH_DATA *pLaunchData);
DWORD WINAPI XGetLanguage(void);
DWORD WINAPI XGetGameRegion(void);
DWORD WINAPI XGetDiskClusterSize(LPCSTR lpRootPathName);
BOOL  WINAPI XGetDeviceChanges(void *DeviceType, PDWORD pdwInsertions, PDWORD pdwRemovals);
DWORD WINAPI XGetState(HANDLE hDevice, XINPUT_STATE *pState);
#define XC_LANGUAGE_ENGLISH    1
#define XC_LANGUAGE_JAPANESE   2
#define XC_LANGUAGE_GERMAN     3
#define XC_LANGUAGE_FRENCH     4
#define XC_LANGUAGE_SPANISH    5
#define XC_LANGUAGE_ITALIAN    6
#define XC_LANGUAGE_KOREAN     7
#define XC_LANGUAGE_TCHINESE   8
#define XC_LANGUAGE_PORTUGUESE 9

struct XNADDR;
DWORD __stdcall XNetGetTitleXnAddr(struct XNADDR *pxna);
BOOL  WINAPI XMountSecondaryUtilityDrive(void);

#define XC_GAME_REGION_NA            0x00000001UL
#define XC_GAME_REGION_JAPAN         0x00000002UL
#define XC_GAME_REGION_RESTOFWORLD   0x00000004UL
#define XC_GAME_REGION_MANUFACTURING 0x80000000UL

DWORD WINAPI XCreateSaveGame(LPCSTR lpRootPathName, LPCWSTR lpSaveGameName, DWORD dwCreationDisposition, DWORD dwFlags, LPSTR lpPathBuffer, UINT uSize);
DWORD WINAPI XDeleteSaveGame(LPCSTR lpRootPathName, LPCWSTR lpSaveGameName);

BOOL  WINAPI XGetAutoLogonFlag(void);

HANDLE WINAPI XFindFirstSaveGame(LPCSTR lpRootPathName, XGAME_FIND_DATA *lpFindGameData);
BOOL   WINAPI XFindNextSaveGame(HANDLE hFindGame, XGAME_FIND_DATA *lpFindGameData);
BOOL   WINAPI XFindClose(HANDLE hFindGame);

#ifdef __cplusplus
}
#endif

#endif // __OPENH2_COMPAT_XTL_H__
