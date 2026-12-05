/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Key5Linux desktop front-end: SDL2 window + events -> C shell -> Key5GPU-64 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include "key5shell.h"

int main(int argc, char** argv) {
    int width = 1280, height = 720;
    const char* shot = NULL;
    const char* apps = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--width") && i + 1 < argc) width = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--height") && i + 1 < argc) height = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--open-apps") && i + 1 < argc) apps = argv[++i];
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[key5linux-desktop] SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow("Key5Linux (Arch Linux base)",
                                       SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       width, height, SDL_WINDOW_SHOWN);
    if (!win) {
        fprintf(stderr, "[key5linux-desktop] window creation failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    Key5Shell* shell = key5_shell_create(width, height, 1);
    if (!shell) { SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    printf("[key5linux-desktop] GPU backend: %s\n", key5_shell_gpu_backend(shell));
    if (apps) {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s", apps);
        for (char* tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) key5_shell_app_open(shell, tok);
    }

    static unsigned char frame[1280 * 720 * 4 * 4]; /* room for 2560x1440 */
    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_MOUSEMOTION: key5_shell_mouse_move(shell, ev.motion.x, ev.motion.y); break;
            case SDL_MOUSEBUTTONDOWN: key5_shell_mouse_button(shell, ev.button.x, ev.button.y, ev.button.button, 1); break;
            case SDL_MOUSEBUTTONUP: key5_shell_mouse_button(shell, ev.button.x, ev.button.y, ev.button.button, 0); break;
            case SDL_MOUSEWHEEL: key5_shell_mouse_wheel(shell, ev.wheel.y, 0, 0); break;
            case SDL_KEYDOWN: {
                unsigned uni = 0;
                if (ev.key.keysym.sym >= 32 && ev.key.keysym.sym < 127) uni = (unsigned)ev.key.keysym.sym;
                key5_shell_key(shell, (int)ev.key.keysym.sym, uni);
                break;
            }
            case SDL_TEXTINPUT: {
                const unsigned char* t = (const unsigned char*)ev.text.text;
                for (int i = 0; t[i] && i < 8;) {
                    unsigned cp = t[i];
                    int n = 1;
                    if ((t[i] & 0xE0) == 0xC0 && t[i + 1]) { cp = ((t[i] & 0x1F) << 6) | (t[i + 1] & 0x3F); n = 2; }
                    else if ((t[i] & 0xF0) == 0xE0 && t[i + 1] && t[i + 2]) { cp = ((t[i] & 0x0F) << 12) | ((t[i + 1] & 0x3F) << 6) | (t[i + 2] & 0x3F); n = 3; }
                    key5_shell_key(shell, 0, cp);
                    i += n;
                }
                break;
            }
            default: break;
            }
        }
        key5_shell_step(shell, SDL_GetTicks() / 1000.0);
        key5_shell_render(shell, frame, NULL);
        SDL_Surface* surf = SDL_GetWindowSurface(win);
        if (surf) {
            SDL_LockSurface(surf);
            const unsigned char* src8 = frame;
            unsigned char* dst = (unsigned char*)surf->pixels;
            for (int y = 0; y < surf->h && y < height; ++y) {
                for (int x = 0; x < surf->w && x < width; ++x) {
                    const unsigned char* s = &src8[(y * width + x) * 4];
                    unsigned char* d = &dst[y * (size_t)surf->pitch + (size_t)x * 4];
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
                    d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3];
#else
                    d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255;
#endif
                }
            }
            SDL_UnlockSurface(surf);
        }
        SDL_UpdateWindowSurface(win);
        SDL_Delay(16);
    }
    key5_shell_destroy(shell);
    SDL_DestroyWindow(win);
    SDL_Quit();
    (void)shot;
    return 0;
}
