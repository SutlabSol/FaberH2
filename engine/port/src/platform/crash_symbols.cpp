#include <windows.h>
#include <dbghelp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "port/port_runtime.h"

static INIT_ONCE g_sym_once = INIT_ONCE_STATIC_INIT;
static bool g_sym_ready = false;

static BOOL CALLBACK sym_init_cb(PINIT_ONCE, PVOID, PVOID *)
{
	char exe_dir[MAX_PATH] = "";
	DWORD n = GetModuleFileNameA(NULL, exe_dir, (DWORD)sizeof(exe_dir));
	if (n > 0 && n < MAX_PATH)
	{
		char *slash = strrchr(exe_dir, '\\');
		if (slash) *slash = '\0';
	}
	else
	{
		exe_dir[0] = '\0';
	}
	SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES |
		SYMOPT_SECURE | SYMOPT_NO_PROMPTS | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS);
	g_sym_ready = exe_dir[0] != '\0' && SymInitialize(GetCurrentProcess(), exe_dir, TRUE) != FALSE;
	return TRUE;
}

static void ensure_sym_init(void)
{
	InitOnceExecuteOnce(&g_sym_once, sym_init_cb, NULL, NULL);
}

void port_crash_symbols_resolve(unsigned long addr, char *out_buf, size_t out_size)
{
	if (!out_buf || out_size == 0) return;
	out_buf[0] = '\0';

	ensure_sym_init();

	DWORD base = (DWORD)(uintptr_t)GetModuleHandleA(NULL);
	DWORD rva = (addr >= base) ? (addr - base) : addr;

	if (g_sym_ready)
	{
		unsigned char sym_storage[sizeof(SYMBOL_INFO) + 256];
		memset(sym_storage, 0, sizeof(sym_storage));
		PSYMBOL_INFO sym = (PSYMBOL_INFO)sym_storage;
		sym->SizeOfStruct = sizeof(SYMBOL_INFO);
		sym->MaxNameLen = 255;

		DWORD64 disp = 0;
		if (SymFromAddr(GetCurrentProcess(), (DWORD64)addr, &disp, sym))
		{
			_snprintf_s(out_buf, out_size, _TRUNCATE, "%s+0x%llX (rva=0x%08lX)", sym->Name, (unsigned long long)disp, rva);
			return;
		}
	}

	_snprintf_s(out_buf, out_size, _TRUNCATE, "0x%08lX (rva=0x%08lX, base=0x%08lX)", addr, rva, base);
}

void port_crash_symbols_walk_context(void const *context_ptr)
{
	if (!context_ptr) return;
	ensure_sym_init();

	CONTEXT ctx = *(CONTEXT const *)context_ptr;
	STACKFRAME64 frame;
	memset(&frame, 0, sizeof(frame));
	frame.AddrPC.Offset = ctx.Eip;
	frame.AddrPC.Mode = AddrModeFlat;
	frame.AddrFrame.Offset = ctx.Ebp;
	frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrStack.Offset = ctx.Esp;
	frame.AddrStack.Mode = AddrModeFlat;

	HANDLE proc = GetCurrentProcess();
	HANDLE thread = GetCurrentThread();
	DWORD base = (DWORD)(uintptr_t)GetModuleHandleA(NULL);
	port_log("STACK TRACE (module base=0x%08lX):", base);

	if (ctx.Eip == 0 && ctx.Esp != 0)
	{
		unsigned long const *sp = (unsigned long const *)(uintptr_t)ctx.Esp;
		unsigned long s0 = 0, s1 = 0, s2 = 0, s3 = 0;
		__try
		{
			s0 = sp[0]; s1 = sp[1]; s2 = sp[2]; s3 = sp[3];
		}
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		char sym_buf[512];
		port_crash_symbols_resolve(s0, sym_buf, sizeof(sym_buf));
		port_log("  [EIP=0] [ESP]=0x%08lX %s (sp+4=0x%08lX sp+8=0x%08lX sp+12=0x%08lX)",
			s0, sym_buf, s1, s2, s3);
		frame.AddrPC.Offset = s0;
		frame.AddrStack.Offset = ctx.Esp + 4;
	}

	for (int i = 0; i < 24; i++)
	{
		if (!StackWalk64(
			IMAGE_FILE_MACHINE_I386,
			proc,
			thread,
			&frame,
			&ctx,
			NULL,
			SymFunctionTableAccess64,
			SymGetModuleBase64,
			NULL))
		{
			break;
		}

		unsigned long pc = (unsigned long)frame.AddrPC.Offset;
		if (pc == 0) break;

		char sym_buf[512];
		port_crash_symbols_resolve(pc, sym_buf, sizeof(sym_buf));
		port_log("  #%02d 0x%08lX %s", i, pc, sym_buf);
	}
}
