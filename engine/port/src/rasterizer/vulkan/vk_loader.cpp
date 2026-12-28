#include "vk_loader.h"
#include "port/port_runtime.h"

#include <string.h>

oh2_vk_procs g_vk;

bool vk_loader_init_global(void)
{
	memset(&g_vk, 0, sizeof(g_vk));
	g_vk.library = LoadLibraryExA("vulkan-1.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!g_vk.library)
	{
		port_log("vulkan: failed to load vulkan-1.dll (err=%lu)", GetLastError());
		return false;
	}

	g_vk.get_instance_proc_addr = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_vk.library, "vkGetInstanceProcAddr");
	if (!g_vk.get_instance_proc_addr)
	{
		port_log("vulkan: vkGetInstanceProcAddr missing from vulkan-1.dll");
		vk_loader_shutdown();
		return false;
	}

	bool ok = true;
#define OH2_LOAD_GLOBAL(fn) \
	g_vk.fn = (PFN_##fn)g_vk.get_instance_proc_addr(VK_NULL_HANDLE, #fn); \
	if (!g_vk.fn) { port_log("vulkan: missing global proc %s", #fn); ok = false; }
	OH2_VK_GLOBAL_FUNCS(OH2_LOAD_GLOBAL)
#undef OH2_LOAD_GLOBAL

	if (!ok)
	{
		vk_loader_shutdown();
		return false;
	}
	return true;
}

bool vk_loader_load_instance(VkInstance instance)
{
	if (!g_vk.get_instance_proc_addr || instance == VK_NULL_HANDLE) return false;
	bool ok = true;
#define OH2_LOAD_INST(fn) \
	g_vk.fn = (PFN_##fn)g_vk.get_instance_proc_addr(instance, #fn); \
	if (!g_vk.fn) { port_log("vulkan: missing instance proc %s", #fn); ok = false; }
	OH2_VK_INSTANCE_FUNCS(OH2_LOAD_INST)
#undef OH2_LOAD_INST
	return ok;
}

bool vk_loader_load_device(VkDevice device)
{
	if (!g_vk.vkGetDeviceProcAddr || device == VK_NULL_HANDLE) return false;
	bool ok = true;
#define OH2_LOAD_DEV(fn) \
	g_vk.fn = (PFN_##fn)g_vk.vkGetDeviceProcAddr(device, #fn); \
	if (!g_vk.fn) { port_log("vulkan: missing device proc %s", #fn); ok = false; }
	OH2_VK_DEVICE_FUNCS(OH2_LOAD_DEV)
#undef OH2_LOAD_DEV
	return ok;
}

void vk_loader_shutdown(void)
{
	HMODULE lib = g_vk.library;
	memset(&g_vk, 0, sizeof(g_vk));
	if (lib)
	{
		FreeLibrary(lib);
	}
}
