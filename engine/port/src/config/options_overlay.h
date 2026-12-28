#ifndef __OPENH2_OPTIONS_OVERLAY_H__
#define __OPENH2_OPTIONS_OVERLAY_H__
#pragma once

/* In-game Vulkan Options Overlay (toggled with F10). */
bool oh2_options_is_visible(void);
void oh2_options_set_visible(bool visible);
bool oh2_options_on_key(int vk_code);
void oh2_options_render_overlay(float viewport_w, float viewport_h);
bool oh2_theater_get_auto_record(void);
bool oh2_theater_set_auto_record(bool enabled);

#endif // __OPENH2_OPTIONS_OVERLAY_H__
