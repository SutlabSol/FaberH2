#include <windows.h>
#include <dbghelp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <exception>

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

static char const *module_basename_for_addr(unsigned long addr, char *buf, size_t buf_sz, unsigned long *out_mod_base)
{
	if (out_mod_base) *out_mod_base = 0;
	if (!buf || buf_sz == 0) return "";
	buf[0] = '\0';
	HMODULE hmod = NULL;
	if (!GetModuleHandleExA(
		GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		(LPCSTR)(uintptr_t)addr,
		&hmod) || !hmod)
	{
		return "";
	}
	if (out_mod_base) *out_mod_base = (unsigned long)(uintptr_t)hmod;
	char path[MAX_PATH] = "";
	DWORD n = GetModuleFileNameA(hmod, path, (DWORD)sizeof(path));
	if (n == 0 || n >= MAX_PATH) return "";
	char const *slash = strrchr(path, '\\');
	char const *base = slash ? (slash + 1) : path;
	_snprintf_s(buf, buf_sz, _TRUNCATE, "%s", base);
	return buf;
}

void port_crash_symbols_resolve(unsigned long addr, char *out_buf, size_t out_size)
{
	if (!out_buf || out_size == 0) return;
	out_buf[0] = '\0';

	ensure_sym_init();

	char mod_name[MAX_PATH] = "";
	unsigned long mod_base = 0;
	module_basename_for_addr(addr, mod_name, sizeof(mod_name), &mod_base);
	DWORD base = mod_base ? mod_base : (DWORD)(uintptr_t)GetModuleHandleA(NULL);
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
			if (mod_name[0])
			{
				_snprintf_s(out_buf, out_size, _TRUNCATE, "%s!%s+0x%llX (rva=0x%08lX)", mod_name, sym->Name, (unsigned long long)disp, rva);
			}
			else
			{
				_snprintf_s(out_buf, out_size, _TRUNCATE, "%s+0x%llX (rva=0x%08lX)", sym->Name, (unsigned long long)disp, rva);
			}
			return;
		}
	}

	if (mod_name[0])
	{
		_snprintf_s(out_buf, out_size, _TRUNCATE, "%s+0x%08lX (0x%08lX, base=0x%08lX)", mod_name, rva, addr, base);
	}
	else
	{
		_snprintf_s(out_buf, out_size, _TRUNCATE, "0x%08lX (rva=0x%08lX, base=0x%08lX)", addr, rva, base);
	}
}

static char const *try_std_exception_what(void const *obj_ptr)
{
	std::exception const *ex = (std::exception const *)obj_ptr;
	return ex ? ex->what() : NULL;
}

bool port_crash_symbols_describe_exception(
	unsigned long code,
	unsigned long num_params,
	unsigned long const *params,
	char *out_buf,
	size_t out_size)
{
	if (!out_buf || out_size == 0) return false;
	out_buf[0] = '\0';
	if (code != 0xE06D7363u || !params || num_params < 3) return false;

	unsigned long obj_addr = params[1];
	unsigned long throw_info_addr = params[2];
	if (obj_addr == 0 || throw_info_addr == 0) return false;

	char const *first_type = NULL;
	bool is_std_ex = false;
	char const *what_str = NULL;

	__try
	{
		unsigned long const *ti = (unsigned long const *)(uintptr_t)throw_info_addr;
		unsigned long cta_addr = ti[3]; /* _ThrowInfo::pCatchableTypeArray at +12 on x86 */
		if (cta_addr != 0)
		{
			unsigned long const *cta = (unsigned long const *)(uintptr_t)cta_addr;
			int n = (int)cta[0];
			if (n > 0 && n <= 32)
			{
				for (int i = 0; i < n; i++)
				{
					unsigned long ct_addr = cta[1 + i];
					if (ct_addr == 0) continue;
					unsigned long const *ct = (unsigned long const *)(uintptr_t)ct_addr;
					unsigned long td_addr = ct[1]; /* _CatchableType::pType at +4 on x86 */
					if (td_addr == 0) continue;
					char const *mangled = (char const *)(uintptr_t)(td_addr + 8u); /* type_info::_m_d_name at +8 on x86 */
					if (i == 0) first_type = mangled;
					if (mangled && strstr(mangled, "exception@std") != NULL)
					{
						is_std_ex = true;
						break;
					}
				}
			}
		}
		if (is_std_ex)
		{
			what_str = try_std_exception_what((void const *)(uintptr_t)obj_addr);
		}
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		if (!first_type) return false;
	}

	if (!first_type && !what_str) return false;
	if (what_str && what_str[0])
	{
		_snprintf_s(out_buf, out_size, _TRUNCATE, "C++ exception type='%s' what='%s'",
			first_type ? first_type : "unknown", what_str);
	}
	else
	{
		_snprintf_s(out_buf, out_size, _TRUNCATE, "C++ exception type='%s'",
			first_type ? first_type : "unknown");
	}
	return true;
}

static void emit_crash_line(FILE *cf, void (*sink)(char const *line), char const *line)
{
	if (!line) return;
	port_log("%s", line);
	if (cf)
	{
		fprintf(cf, "%s\n", line);
		fflush(cf);
	}
	if (sink) sink(line);
}

static FILE *open_crash_last_file(void)
{
	port_config const *cfg = port_get_config();
	if (!cfg || !cfg->user_dir[0]) return NULL;
	char logs_dir[640] = "";
	char crash_path[700] = "";
	_snprintf_s(logs_dir, sizeof(logs_dir), _TRUNCATE, "%s\\logs", cfg->user_dir);
	CreateDirectoryA(logs_dir, NULL);
	_snprintf_s(crash_path, sizeof(crash_path), _TRUNCATE, "%s\\crash_last.txt", logs_dir);
	return fopen(crash_path, "wb");
}

void port_crash_symbols_walk_context_with_sink(void const *context_ptr, void (*sink)(char const *line))
{
	if (!context_ptr) return;
	ensure_sym_init();

	FILE *cf = open_crash_last_file();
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
	char line[640] = "";
	_snprintf_s(line, sizeof(line), _TRUNCATE, "STACK TRACE (module base=0x%08lX):", base);
	emit_crash_line(cf, sink, line);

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
		_snprintf_s(line, sizeof(line), _TRUNCATE, "  [EIP=0] [ESP]=0x%08lX %s (sp+4=0x%08lX sp+8=0x%08lX sp+12=0x%08lX)",
			s0, sym_buf, s1, s2, s3);
		emit_crash_line(cf, sink, line);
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
		_snprintf_s(line, sizeof(line), _TRUNCATE, "  #%02d 0x%08lX %s", i, pc, sym_buf);
		emit_crash_line(cf, sink, line);
	}

	if (cf) fclose(cf);
}

void port_crash_symbols_walk_context(void const *context_ptr)
{
	port_crash_symbols_walk_context_with_sink(context_ptr, NULL);
}
