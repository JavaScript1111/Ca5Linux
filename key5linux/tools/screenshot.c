/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Headless screenshot generator: renders the C shell via Key5GPU-64 and
 * writes a PNG without any python/Pillow dependency (stb_image_write). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "key5shell.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../desktop/vendor/stb_image_write.h"

int main(int argc, char** argv) {
    int width = 1280, height = 720;
    const char* out = "build/key5linux-desktop-preview.png";
    const char* apps = "settings,snake";
    const char* out16 = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--hdr16") && i + 1 < argc) out16 = argv[++i];
        else if (!strcmp(argv[i], "--apps") && i + 1 < argc) apps = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &width, &height) != 2) { width = 1280; height = 720; } }
    }
    Key5Shell* shell = key5_shell_create(width, height, 1);
    if (!shell) return 1;
    printf("[screenshot] backend: %s\n", key5_shell_gpu_backend(shell));
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", apps);
    for (char* tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) key5_shell_app_open(shell, tok);
    static unsigned char frame[1280 * 720 * 4 * 4];
    static unsigned short frame16[1280 * 720 * 4 * 4];
    key5_shell_render(shell, frame, frame16);
    if (!stbi_write_png(out, width, height, 4, frame, width * 4)) {
        fprintf(stderr, "[screenshot] failed to write %s\n", out);
        key5_shell_destroy(shell);
        return 1;
    }
    printf("[screenshot] wrote %s (%s)\n", out, key5_shell_gpu_backend(shell));
    if (out16) {
        /* dump the 16-bit HDR frame as a planar RGB PNG preview */
        static unsigned char hi[1280 * 720 * 3 * 4];
        for (int i = 0; i < width * height; ++i) {
            hi[i * 3 + 0] = (unsigned char)(frame16[i * 4 + 0] >> 8);
            hi[i * 3 + 1] = (unsigned char)(frame16[i * 4 + 1] >> 8);
            hi[i * 3 + 2] = (unsigned char)(frame16[i * 4 + 2] >> 8);
        }
        if (stbi_write_png(out16, width, height, 3, hi, width * 3))
            printf("[screenshot] wrote %s (64-bit RGBA16 upper bytes)\n", out16);
    }
    key5_shell_destroy(shell);
    return 0;
}
