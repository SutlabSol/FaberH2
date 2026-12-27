#include "cseries/cseries.h"
#include "ai/ai_debug.h"
#include "rasterizer/xbox/rasterizer_xbox_main.h"
#include "rasterizer/xbox/rasterizer_xbox_pixel_shader.h"

/* Real definitions for globals expected by unmodified engine objects. */

static D3DDevice g_dummy_d3d_device;
D3DDevice *global_d3d_device = &g_dummy_d3d_device;
struct pixel_shader pixel_shader;
long _cull_front = D3DCULL_CW;

bool enable_animation_influenced_flight = false;
bool enable_flight_noise = false;
bool render_debug_use_sorted_cache = false;

class CXo;
CXo *g_pXo = NULL;

ai_debug_state ai_debug;
actor_debug_info *actor_debug_array = NULL;

extern void port_crash_symbols_resolve(unsigned long addr, char *out_buf, size_t out_size);

char const *symbol_name_from_address(unsigned long addr, struct debug_symbol_table *, long *)
{
	static char buf[512];
	port_crash_symbols_resolve(addr, buf, sizeof(buf));
	return buf;
}

union real_point3d *ai_debug_drawstack(void)
{
	return NULL;
}

void ai_debug_drawstack_setup(union real_point3d const *) {}
