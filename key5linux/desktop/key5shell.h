/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Key5Linux desktop shell in plain C11 on top of the Key5GPU-64 engine
 * (Vulkan or SIMD tile rasterizer). This replaces the former python/pygame
 * desktop: no python runtime is required in the OS image.
 *
 * The shell renders through key5gpu64.c (linked into the same library) and
 * rasterizes text with a bundled stb_truetype font stack into the engine's
 * RGBA8 glyph atlas. It is headless-testable: input arrives through plain
 * API calls, rendering goes into caller-provided buffers.
 */
#ifndef KEY5SHELL_H
#define KEY5SHELL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Key5Shell Key5Shell;

/* Lifecycle. width/height 0 -> 1280x720. try_hw: allow the Vulkan backend. */
Key5Shell* key5_shell_create(int width, int height, int try_hw);
void key5_shell_destroy(Key5Shell* shell);

/* --- input (test & SDL front-end) --- */
void key5_shell_mouse_move(Key5Shell* shell, int x, int y);
void key5_shell_mouse_button(Key5Shell* shell, int x, int y, int button, int down);
void key5_shell_mouse_wheel(Key5Shell* shell, int dy, int x, int y);
/* keycode: SDL-compatible ascii/upper-case keysym; unicode: UTF-32 codepoint
 * for printable input ('\r' for Enter, '\b'/127 for Backspace, 27 for Esc). */
void key5_shell_key(Key5Shell* shell, int keycode, unsigned unicode);
void key5_shell_step(Key5Shell* shell, double now_s);

/* --- render --- */
int key5_shell_render(Key5Shell* shell, uint8_t* out_rgba8, uint16_t* out_rgba16);
const char* key5_shell_gpu_backend(const Key5Shell* shell);
int key5_shell_is_hw_gpu(const Key5Shell* shell);
double key5_shell_last_render_ms(const Key5Shell* shell);
int key5_shell_font_ok(const Key5Shell* shell);

/* --- windows / apps --- */
int key5_shell_app_open(Key5Shell* shell, const char* app_id);
int key5_shell_window_count(const Key5Shell* shell);
int key5_shell_app_visible(const Key5Shell* shell, const char* app_id);
void key5_shell_close_app(Key5Shell* shell, const char* app_id);
int key5_shell_app_fullscreen(const Key5Shell* shell, const char* app_id);
void key5_shell_toggle_fullscreen(Key5Shell* shell, const char* app_id);
int key5_shell_active_app(const Key5Shell* shell, char* out, int cap);
int key5_shell_app_title(const Key5Shell* shell, const char* app_id, char* out, int cap);

/* --- app interactions used by the regression suite --- */
const char* key5_shell_terminal_output(const Key5Shell* shell);
void key5_shell_terminal_execute(Key5Shell* shell, const char* command);
void key5_shell_notepad_set_text(Key5Shell* shell, const char* utf8);
void key5_shell_notepad_save(Key5Shell* shell);
const char* key5_shell_ccompiler_output(const Key5Shell* shell);
void key5_shell_ccompiler_run_subset(Key5Shell* shell);
void key5_shell_ccompiler_run_gcc(Key5Shell* shell);
const char* key5_shell_ccompiler_source(const Key5Shell* shell);
void key5_shell_calculator_press(Key5Shell* shell, const char* key);
const char* key5_shell_calculator_display(const Key5Shell* shell);
void key5_shell_snake_step(Key5Shell* shell);
int key5_shell_snake_head_x(const Key5Shell* shell);
int key5_shell_snake_head_y(const Key5Shell* shell);
int key5_shell_files_count(const Key5Shell* shell);
void key5_shell_files_new(Key5Shell* shell, const char* name);
void key5_shell_files_save(Key5Shell* shell);
void key5_shell_files_delete(Key5Shell* shell);

/* --- shell state --- */
int key5_shell_locked(const Key5Shell* shell);
void key5_shell_lock(Key5Shell* shell);
int key5_shell_start_menu_open(const Key5Shell* shell);
int key5_shell_cc_open(const Key5Shell* shell);
int key5_shell_net_modal_visible(const Key5Shell* shell);
void key5_shell_set_net_modal_visible(Key5Shell* shell, int visible);
int key5_shell_root_modal_visible(const Key5Shell* shell);
int key5_shell_net_ssid(const Key5Shell* shell, char* out, int cap);
int key5_shell_net_pass(const Key5Shell* shell, char* out, int cap);
void key5_shell_set_wifi_networks(Key5Shell* shell, const char* csv);
void key5_shell_run_wifi_scan(Key5Shell* shell);
void key5_shell_select_theme(Key5Shell* shell, int theme_idx);
int key5_shell_theme(const Key5Shell* shell);
const char* key5_shell_theme_name(const Key5Shell* shell);
void key5_shell_set_brightness(Key5Shell* shell, int level);
int key5_shell_brightness(const Key5Shell* shell);
void key5_shell_set_volume(Key5Shell* shell, int level);
int key5_shell_volume(const Key5Shell* shell);
int key5_shell_custom_wallpaper(const Key5Shell* shell);
void key5_shell_toggle_wallpaper(Key5Shell* shell);
void key5_shell_save_config(Key5Shell* shell);

#ifdef __cplusplus
}
#endif
#endif /* KEY5SHELL_H */
