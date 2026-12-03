/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Key5GPU-64: Hardware Vulkan (64-bit RGBA16 targets) +
 * Multi-threaded C11 SIMD Tile-Based 64-bit RGBA16 Desktop Compositor
 * for Key5Linux (Arch Linux). Vulkan is the only GPU backend; when no
 * Vulkan device is available the engine falls back to the SIMD backend.
 */
#ifndef KEY5GPU64_H
#define KEY5GPU64_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    KEY5_PRIM_BOX    = 0, /* Rounded SDF box + 64-bit vertical gradient + border */
    KEY5_PRIM_CIRCLE = 1, /* Anti-aliased SDF circle in 64-bit color */
    KEY5_PRIM_ATLAS  = 2, /* Glyph / icon quad from atlas tinted by 64-bit top_rgba */
};

/* 80-byte packed GPU/SIMD primitive descriptor using 64-bit (16-bit x 4) colors */
typedef struct {
    float x, y, w, h;
    float radius;
    float border_width;
    float clip_x1, clip_y1, clip_x2, clip_y2;
    float uv_x1, uv_y1, uv_x2, uv_y2;
    uint16_t top_rgba[4]; /* 64-bit RGBA16 (0..65535 per channel) */
    uint16_t bot_rgba[4]; /* 64-bit RGBA16 (0..65535 per channel) */
    uint16_t brd_rgba[4]; /* 64-bit RGBA16 (0..65535 per channel) */
    uint32_t kind;
    uint32_t flags;       /* bit 0: atlas alpha-only mask, bit 1: full RGBA8 atlas icon */
} Key5Instance64;

typedef struct Key5Renderer64 Key5Renderer64;

Key5Renderer64* key5_renderer_create(int width, int height, int try_hw_gl);
void key5_renderer_destroy(Key5Renderer64* ctx);
void key5_renderer_resize(Key5Renderer64* ctx, int width, int height);

int key5_renderer_is_hw_gpu(const Key5Renderer64* ctx);
const char* key5_renderer_backend_name(const Key5Renderer64* ctx);
double key5_renderer_last_frame_ms(const Key5Renderer64* ctx);

void key5_renderer_set_wallpaper64(
    Key5Renderer64* ctx,
    const uint16_t* rgba16_pixels,
    int width,
    int height
);

void key5_renderer_update_atlas(
    Key5Renderer64* ctx,
    const uint8_t* rgba8_pixels,
    int width,
    int height,
    int dirty_y,
    int dirty_h
);

/*
 * Execute a frame in 64-bit RGBA16 (GPU or SIMD Tile Engine).
 * - On HW Vulkan: renders the wallpaper + instanced SDF UI into an RGBA16
 *   target and resolves it with IGN dithering into an RGBA8 target; both are
 *   read back into the caller buffers when non-NULL.
 * - On SIMD Tile Engine: renders all 64x64 tiles in parallel across worker pthreads
 *   in 64-bit RGBA16, writing out_scanout_rgba8 (dithered) and optional out_hdr_rgba16.
 */
void key5_renderer_render(
    Key5Renderer64* ctx,
    const Key5Instance64* instances,
    int instance_count,
    uint8_t* out_scanout_rgba8,
    uint16_t* out_hdr_rgba16
);

#ifdef __cplusplus
}
#endif

#endif /* KEY5GPU64_H */
