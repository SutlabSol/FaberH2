#if defined(OPENH2_PLATFORM_ANDROID)

#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <stdint.h>
#include <string.h>

#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>

namespace openh2_window_android
{

struct s_android_window_state
{
	ANativeWindow *window;
	int32_t width;
	int32_t height;
	bool should_close;
	bool surface_ready;
	float touch_x;
	float touch_y;
	bool touch_down;
};

static s_android_window_state g_awin = {};

void on_window_created(ANativeWindow *window)
{
	g_awin.window = window;
	if (window)
	{
		g_awin.width = ANativeWindow_getWidth(window);
		g_awin.height = ANativeWindow_getHeight(window);
		g_awin.surface_ready = true;
		__android_log_print(ANDROID_LOG_INFO, "OpenH2", "ANativeWindow created (%dx%d)",
			g_awin.width, g_awin.height);
	}
}

void on_window_destroyed(void)
{
	g_awin.surface_ready = false;
	g_awin.window = NULL;
	__android_log_print(ANDROID_LOG_INFO, "OpenH2", "ANativeWindow destroyed");
}

void on_touch_event(float x, float y, bool down)
{
	g_awin.touch_x = x;
	g_awin.touch_y = y;
	g_awin.touch_down = down;
}

bool create_vulkan_surface(VkInstance instance, VkSurfaceKHR *out_surface)
{
	if (!g_awin.window || instance == VK_NULL_HANDLE || !out_surface) return false;
	VkAndroidSurfaceCreateInfoKHR ci = {};
	ci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
	ci.window = g_awin.window;
	return vkCreateAndroidSurfaceKHR(instance, &ci, NULL, out_surface) == VK_SUCCESS;
}

bool surface_ready(void) { return g_awin.surface_ready; }
bool should_close(void) { return g_awin.should_close; }
int32_t get_width(void) { return g_awin.width; }
int32_t get_height(void) { return g_awin.height; }

} // namespace openh2_window_android

#endif // OPENH2_PLATFORM_ANDROID
