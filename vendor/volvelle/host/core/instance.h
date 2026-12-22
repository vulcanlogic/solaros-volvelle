/* SPDX-License-Identifier: EUPL-1.2 */
/*
 * instance.h — builds a second, independent instance of the portable core
 * from the same translation unit. Every exported symbol routes through
 * VOLVELLE_INSTANCE_PREFIX when defined (e.g. -DVOLVELLE_INSTANCE_PREFIX=st_
 * produces st_ram, st_uxn_eval, ...); file-local statics need no renaming.
 * The host compiles two objects — the default (foreground app) and the
 * prefixed one (status chrome) — and links both (launcher.md §1.1).
 */
#ifndef VOLVELLE_INSTANCE_PREFIX
/* default instance: no renaming */
#else
#define VOLVELLE_CAT2_(a, b) a##b
#define VOLVELLE_CAT2(a, b) VOLVELLE_CAT2_(a, b)
#define VOLVELLE_CAT1(a, b) VOLVELLE_CAT2(a, b)
#define VOLVELLE_P(name) VOLVELLE_CAT1(VOLVELLE_INSTANCE_PREFIX, name)

#define ram VOLVELLE_P(ram)
#define dev VOLVELLE_P(dev)
#define screen_reqsize VOLVELLE_P(screen_reqsize)
#define screen_reqdraw VOLVELLE_P(screen_reqdraw)
#define screen_width VOLVELLE_P(screen_width)
#define screen_height VOLVELLE_P(screen_height)
#define screen_vector VOLVELLE_P(screen_vector)
#define screen_pixels VOLVELLE_P(screen_pixels)
#define screen_palette VOLVELLE_P(screen_palette)
#define system_boot VOLVELLE_P(system_boot)
#define system_reboot VOLVELLE_P(system_reboot)
#define system_meta_parse VOLVELLE_P(system_meta_parse)
#define core_set_boot_path VOLVELLE_P(core_set_boot_path)
#define core_set_file_root VOLVELLE_P(core_set_file_root)
#define core_set_capture VOLVELLE_P(core_set_capture)
#define core_add_grant_root VOLVELLE_P(core_add_grant_root)
#define core_hide_prefix VOLVELLE_P(core_hide_prefix)
#define core_ro_prefix VOLVELLE_P(core_ro_prefix)
#define core_set_synthetic_fs VOLVELLE_P(core_set_synthetic_fs)
#define core_icon_bytes VOLVELLE_P(core_icon_bytes)
#define console_input VOLVELLE_P(console_input)
#define console_stream_byte VOLVELLE_P(console_stream_byte)
#define console_stream_event VOLVELLE_P(console_stream_event)
#define console_resize VOLVELLE_P(console_resize)
#define core_set_console_transport VOLVELLE_P(core_set_console_transport)
#define uxn_eval VOLVELLE_P(uxn_eval)
#define screen_resize VOLVELLE_P(screen_resize)
#define screen_update VOLVELLE_P(screen_update)
#define core_wst VOLVELLE_P(core_wst)
#define core_rst VOLVELLE_P(core_rst)
#define core_set_extensions VOLVELLE_P(core_set_extensions)
#define core_set_frame_cb VOLVELLE_P(core_set_frame_cb)
#define core_is_volvelle VOLVELLE_P(core_is_volvelle)
#define core_title VOLVELLE_P(core_title)
#define core_icon_rgba VOLVELLE_P(core_icon_rgba)
#define controller_down VOLVELLE_P(controller_down)
#define controller_up VOLVELLE_P(controller_up)
#define controller_key VOLVELLE_P(controller_key)
#define controller_deo_vector VOLVELLE_P(controller_deo_vector)
#define mouse_deo_vector VOLVELLE_P(mouse_deo_vector)
#define datetime_update VOLVELLE_P(datetime_update)
#define datetime_t VOLVELLE_P(datetime_t)
#define datetime_zt VOLVELLE_P(datetime_zt)
#define mouse_down VOLVELLE_P(mouse_down)
#define mouse_up VOLVELLE_P(mouse_up)
#define mouse_pos VOLVELLE_P(mouse_pos)
#define mouse_scroll VOLVELLE_P(mouse_scroll)
#define core_audio_init VOLVELLE_P(core_audio_init)
#define core_audio_event VOLVELLE_P(core_audio_event)

#endif
