#if defined(OPENH2_PLATFORM_LINUX)

#include <stdint.h>
#include <stdio.h>

#if defined(OPENH2_USE_SDL3)
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

namespace openh2_window_linux
{

struct s_window_state
{
	void *sdl_window;
	int width;
	int height;
	bool should_close;
	bool resized;
};

static s_window_state g_win = { NULL, 1280, 720, false, false };

bool create_window(char const *title, int width, int height)
{
	g_win.width = width > 0 ? width : 1280;
	g_win.height = height > 0 ? height : 720;
	g_win.should_close = false;
	g_win.resized = false;

#if defined(OPENH2_USE_SDL3)
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))
	{
		fprintf(stderr, "[OpenH2] SDL_Init failed: %s\n", SDL_GetError());
		return false;
	}
	SDL_Window *w = SDL_CreateWindow(title ? title : "OpenH2", g_win.width, g_win.height,
		SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
	if (!w)
	{
		fprintf(stderr, "[OpenH2] SDL_CreateWindow failed: %s\n", SDL_GetError());
		return false;
	}
	g_win.sdl_window = w;
	return true;
#else
	(void)title;
	return false;
#endif
}

void destroy_window(void)
{
#if defined(OPENH2_USE_SDL3)
	if (g_win.sdl_window)
	{
		SDL_DestroyWindow((SDL_Window *)g_win.sdl_window);
		g_win.sdl_window = NULL;
	}
	SDL_Quit();
#endif
}

void pump_events(void)
{
#if defined(OPENH2_USE_SDL3)
	SDL_Event ev;
	while (SDL_PollEvent(&ev))
	{
		if (ev.type == SDL_EVENT_QUIT)
		{
			g_win.should_close = true;
		}
		else if (ev.type == SDL_EVENT_WINDOW_RESIZED)
		{
			g_win.width = ev.window.data1;
			g_win.height = ev.window.data2;
			g_win.resized = true;
		}
	}
#endif
}

bool create_vulkan_surface(void *vk_instance, void **out_surface)
{
#if defined(OPENH2_USE_SDL3)
	if (!g_win.sdl_window || !vk_instance || !out_surface) return false;
	VkSurfaceKHR surf = VK_NULL_HANDLE;
	if (!SDL_Vulkan_CreateSurface((SDL_Window *)g_win.sdl_window, (VkInstance)vk_instance, NULL, &surf))
	{
		return false;
	}
	*out_surface = (void *)surf;
	return true;
#else
	(void)vk_instance;
	(void)out_surface;
	return false;
#endif
}

bool should_close(void) { return g_win.should_close; }
int get_width(void) { return g_win.width; }
int get_height(void) { return g_win.height; }

} // namespace openh2_window_linux

#endif // OPENH2_PLATFORM_LINUX
