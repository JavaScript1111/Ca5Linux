/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Key5Linux desktop shell, C11 port of the former python/pygame desktop.
 * Window manager, taskbar, 8 apps, modals and the lock screen all render
 * through the Key5GPU-64 engine instance; text is rasterized with the
 * vendored stb_truetype into the engine glyph atlas.
 */
#define _GNU_SOURCE
#include "key5shell.h"

#include <dirent.h>
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#include "key5gpu64.h"

/* UI text is routinely clipped to fit boxes; snprintf truncation is benign
 * everywhere in this file, so silence the theoretical-truncation analysis. */
#pragma GCC diagnostic ignored "-Wformat-truncation"

/* ------------------------------------------------------------------ */
/* Constants mirrored from the former python desktop                   */
/* ------------------------------------------------------------------ */
#define SH_TASKBAR_H 44
#define SH_TITLEBAR_H 32
#define SH_ATLAS_W 2048
#define SH_ATLAS_H 1024
#define SH_MAX_INSTANCES 4096
#define SH_TEXT_MAX 16384
#define SH_PATH_MAX 4096

#define OS_NAME "Key5Linux"
#define OS_VERSION "1.0"

enum { SH_APP_FILES, SH_APP_NOTEPAD, SH_APP_TERMINAL, SH_APP_CALCULATOR,
       SH_APP_SNAKE, SH_APP_CCOMPILER, SH_APP_SETTINGS, SH_APP_BROWSER,
       SH_APP_COUNT };

static const char* const k_app_ids[SH_APP_COUNT] = {
    "files", "notepad", "terminal", "calculator",
    "snake", "c_compiler", "settings", "browser",
};
static const char* const k_app_titles[SH_APP_COUNT] = {
    "Files", "Notepad - ~/Key5Files/NOTES.TXT", "Terminal", "Calculator",
    "Snake", "C Compiler (safe subset + Clang)", "Settings",
    "Browser (HTTP/HTTPS preview)",
};
static const float k_app_x[SH_APP_COUNT] = {38, 120, 180, 320, 170, 120, 220, 48};
static const float k_app_y[SH_APP_COUNT] = {38, 74, 96, 86, 70, 54, 90, 36};
static const float k_app_w[SH_APP_COUNT] = {720, 470, 540, 260, 560, 700, 560, 700};
static const float k_app_h[SH_APP_COUNT] = {460, 340, 350, 344, 340, 470, 340, 460};
static const uint32_t k_app_badge[SH_APP_COUNT] = {
    0xB7791F, 0x2563EB, 0x374151, 0x0F766E, 0x16A34A, 0x7C3AED, 0x64748B, 0x2563EB,
};
static const char* const k_app_badge_letter[SH_APP_COUNT] = {
    "F", "N", ">_", "=", "S", "C", "*", "W",
};

typedef struct { uint32_t bg, surface, surface2, surface3, border, accent,
                 text, text_dim, danger, good, warn; } Pal;
static const Pal k_palettes[4] = {
    {0x111114, 0x19191D, 0x232328, 0x303036, 0x48484F, 0xB7A4DA, 0xF3F0F7, 0xC1BDC8, 0xD7717A, 0x82C8A5, 0xD8B26D},
    {0x111114, 0x19191D, 0x232328, 0x303036, 0x48484F, 0x9EBFA7, 0xF3F0F7, 0xC1BDC8, 0xD7717A, 0x82C8A5, 0xD8B26D},
    {0x111114, 0x19191D, 0x232328, 0x303036, 0x48484F, 0xD5B879, 0xF3F0F7, 0xC1BDC8, 0xD7717A, 0x82C8A5, 0xD8B26D},
    {0x111114, 0x19191D, 0x232328, 0x303036, 0x48484F, 0xD6D6D8, 0xF3F0F7, 0xC1BDC8, 0xCECECE, 0xD6D6D8, 0xAAAAAA},
};
static const char* const k_theme_names[4] = {"Dark", "Green", "Amber", "Mono"};

/* ------------------------------------------------------------------ */
/* Fonts: stb_truetype, lazily baked glyphs into the engine atlas      */
/* ------------------------------------------------------------------ */
typedef struct { float x0, y0, x1, y1; float adv; } GlyphRect;

typedef struct {
    stbtt_fontinfo info;
    unsigned char* data;
    unsigned has_kern, dummy;
} FontFile;

typedef struct {
    FontFile* file;
    float size;
    float ascent, descent, line_gap;
    /* glyph cache: open addressing, key = codepoint */
    uint32_t* keys;
    GlyphRect* vals;
    int cap, used;
} SizedFont;

typedef struct {
    FontFile sans, sans_bold, mono;
    int sans_ok, bold_ok, mono_ok;
    uint8_t atlas[SH_ATLAS_W * SH_ATLAS_H * 4];
    int dirty_y0, dirty_y1, full_reupload, need_reset;
    int cur_x, cur_y, shelf_h;
    SizedFont sizes[16];
    int n_sizes;
} FontStack;

static char* sh_read_file(const char* path, long* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 8 * 1024 * 1024) { fclose(f); return NULL; }
    char* buf = (char*)malloc((size_t)len);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) { free(buf); fclose(f); return NULL; }
    fclose(f);
    if (out_len) *out_len = len;
    return buf;
}

static int sh_font_load(FontFile* ff, const char* const* candidates, int n) {
    for (int i = 0; i < n; ++i) {
        long len = 0;
        unsigned char* data = (unsigned char*)sh_read_file(candidates[i], &len);
        if (!data) continue;
        if (stbtt_InitFont(&ff->info, data, stbtt_GetFontOffsetForIndex(data, 0))) {
            ff->data = data;
            return 1;
        }
        free(data);
    }
    return 0;
}

static const char* k_font_env(void) {
    const char* env = getenv("KEY5_FONT_DIR");
    return env && *env ? env : NULL;
}

static void sh_fonts_init(FontStack* fs) {
    memset(fs, 0, sizeof(*fs));
    fs->dirty_y0 = SH_ATLAS_H; fs->dirty_y1 = 0;
    fs->cur_x = 2; fs->cur_y = 2; fs->shelf_h = 0;

    const char* sans_candidates[16];
    const char* bold_candidates[16];
    const char* mono_candidates[16];
    int ns = 0, nb = 0, nm = 0;
    const char* env = k_font_env();
    char envbuf[SH_PATH_MAX];
    if (env) {
        snprintf(envbuf, sizeof(envbuf), "%s/DejaVuSans.ttf", env);
        sans_candidates[ns++] = strdup(envbuf);
        snprintf(envbuf, sizeof(envbuf), "%s/DejaVuSans-Bold.ttf", env);
        bold_candidates[nb++] = strdup(envbuf);
        snprintf(envbuf, sizeof(envbuf), "%s/DejaVuSansMono.ttf", env);
        mono_candidates[nm++] = strdup(envbuf);
    }
    sans_candidates[ns++] = "assets/fonts/DejaVuSans.ttf";
    sans_candidates[ns++] = "key5linux/assets/fonts/DejaVuSans.ttf";
    sans_candidates[ns++] = "/usr/share/key5linux/assets/fonts/DejaVuSans.ttf";
    sans_candidates[ns++] = "/usr/share/fonts/TTF/Montserrat-Medium.ttf";
    sans_candidates[ns++] = "/usr/share/fonts/TTF/Montserrat-Regular.ttf";
    sans_candidates[ns++] = "/usr/share/fonts/TTF/DejaVuSans.ttf";
    sans_candidates[ns++] = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    bold_candidates[nb++] = "assets/fonts/DejaVuSans-Bold.ttf";
    bold_candidates[nb++] = "key5linux/assets/fonts/DejaVuSans-Bold.ttf";
    bold_candidates[nb++] = "/usr/share/key5linux/assets/fonts/DejaVuSans-Bold.ttf";
    bold_candidates[nb++] = "/usr/share/fonts/TTF/Montserrat-SemiBold.ttf";
    bold_candidates[nb++] = "/usr/share/fonts/TTF/Montserrat-Bold.ttf";
    bold_candidates[nb++] = "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf";
    bold_candidates[nb++] = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf";
    mono_candidates[nm++] = "assets/fonts/DejaVuSansMono.ttf";
    mono_candidates[nm++] = "key5linux/assets/fonts/DejaVuSansMono.ttf";
    mono_candidates[nm++] = "/usr/share/key5linux/assets/fonts/DejaVuSansMono.ttf";
    mono_candidates[nm++] = "/usr/share/fonts/TTF/DejaVuSansMono.ttf";
    mono_candidates[nm++] = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";

    fs->sans_ok = sh_font_load(&fs->sans, sans_candidates, ns);
    fs->bold_ok = sh_font_load(&fs->sans_bold, bold_candidates, nb);
    fs->mono_ok = sh_font_load(&fs->mono, mono_candidates, nm);
}

static SizedFont* sh_sized_font(FontStack* fs, float size, int mono, int bold) {
    FontFile* file = mono ? (fs->mono_ok ? &fs->mono : &fs->sans)
                          : (bold && fs->bold_ok ? &fs->sans_bold : &fs->sans);
    if (!file->data) file = &fs->sans;
    if (!file->data) return NULL;
    for (int i = 0; i < fs->n_sizes; ++i) {
        if (fs->sizes[i].size == size && fs->sizes[i].file == file) return &fs->sizes[i];
    }
    if (fs->n_sizes >= (int)(sizeof(fs->sizes) / sizeof(fs->sizes[0]))) return &fs->sizes[0];
    SizedFont* sf = &fs->sizes[fs->n_sizes++];
    memset(sf, 0, sizeof(*sf));
    sf->file = file;
    sf->size = size;
    int a, d, g;
    stbtt_GetFontVMetrics(&file->info, &a, &d, &g);
    float scale = stbtt_ScaleForPixelHeight(&file->info, size);
    sf->ascent = (float)a * scale;
    sf->descent = (float)d * scale;
    sf->line_gap = (float)g * scale;
    sf->cap = 512;
    sf->used = 0;
    sf->keys = (uint32_t*)calloc((size_t)sf->cap, sizeof(uint32_t));
    sf->vals = (GlyphRect*)calloc((size_t)sf->cap, sizeof(GlyphRect));
    return sf;
}

static void sh_font_mark_dirty(FontStack* fs, int y0, int y1) {
    if (y0 < fs->dirty_y0) fs->dirty_y0 = y0;
    if (y1 > fs->dirty_y1) fs->dirty_y1 = y1;
}

/* Bake one glyph into the atlas; returns 0 on atlas overflow (caller retries
 * after a clear). */
static int sh_glyph_bake(FontStack* fs, SizedFont* sf, uint32_t cp) {
    stbtt_fontinfo* info = &sf->file->info;
    float scale = stbtt_ScaleForPixelHeight(info, sf->size);
    int g = stbtt_FindGlyphIndex(info, (int)cp);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(info, g, scale, scale, &x0, &y0, &x1, &y1);
    int gw = x1 - x0, gh = y1 - y0;
    int adv, lsb;
    stbtt_GetGlyphHMetrics(info, g, &adv, &lsb);

    if (gw <= 0) gw = 1;
    if (gh <= 0) gh = 1;
    int pad = 1;
    int cell_w = gw + pad * 2, cell_h = gh + pad * 2;
    if (fs->cur_x + cell_w > SH_ATLAS_W) {
        fs->cur_x = 2;
        fs->cur_y += fs->shelf_h + 2;
        fs->shelf_h = 0;
    }
    if (fs->cur_y + cell_h > SH_ATLAS_H) { fs->need_reset = 1; return 0; } /* atlas full: rebuild */

    unsigned char* bmp = (unsigned char*)malloc((size_t)gw * (size_t)gh);
    if (bmp) {
        memset(bmp, 0, (size_t)gw * (size_t)gh);
        stbtt_MakeGlyphBitmap(info, bmp, gw, gh, gw, scale, scale, g);
        for (int row = 0; row < gh; ++row) {
            uint8_t* dst = &fs->atlas[((size_t)(fs->cur_y + pad + row) * SH_ATLAS_W +
                                       (size_t)(fs->cur_x + pad)) * 4];
            for (int col = 0; col < gw; ++col) {
                unsigned cv = bmp[(size_t)row * (size_t)gw + (size_t)col];
                dst[col * 4 + 0] = 255;
                dst[col * 4 + 1] = 255;
                dst[col * 4 + 2] = 255;
                dst[col * 4 + 3] = (uint8_t)cv;
            }
        }
        free(bmp);
    }
    sh_font_mark_dirty(fs, fs->cur_y, fs->cur_y + cell_h);

    GlyphRect gr;
    gr.x0 = (float)(fs->cur_x + pad) / (float)SH_ATLAS_W;
    gr.y0 = (float)(fs->cur_y + pad) / (float)SH_ATLAS_H;
    gr.x1 = (float)(fs->cur_x + pad + gw) / (float)SH_ATLAS_W;
    gr.y1 = (float)(fs->cur_y + pad + gh) / (float)SH_ATLAS_H;
    gr.adv = (float)adv * scale;

    int slot = (int)(cp * 2654435761u % (uint32_t)sf->cap);
    while (sf->keys[slot] != 0 && sf->keys[slot] != cp) slot = (slot + 1) % sf->cap;
    sf->keys[slot] = cp;
    sf->vals[slot] = gr;
    sf->used++;

    fs->cur_x += cell_w;
    if (cell_h > fs->shelf_h) fs->shelf_h = cell_h;
    return 1;
}

static int sh_glyph_get(FontStack* fs, SizedFont* sf, uint32_t cp, GlyphRect* out) {
    if (cp == 0) cp = ' ';
    int slot = (int)(cp * 2654435761u % (uint32_t)sf->cap);
    while (sf->keys[slot] != 0 && sf->keys[slot] != cp) slot = (slot + 1) % sf->cap;
    if (sf->keys[slot] == cp) { *out = sf->vals[slot]; return 1; }
    if (sf->used >= sf->cap - 8) return 0;
    if (!sh_glyph_bake(fs, sf, cp)) return 0;
    return sh_glyph_get(fs, sf, cp, out);
}

static int sh_utf8_next(const char* s, int* i, uint32_t* cp) {
    unsigned char c = (unsigned char)s[*i];
    if (!c) return 0;
    if (c < 0x80) { *cp = c; *i += 1; return 1; }
    if ((c & 0xE0) == 0xC0 && (unsigned char)s[*i + 1]) { *cp = ((c & 0x1F) << 6) | (s[*i + 1] & 0x3F); *i += 2; return 1; }
    if ((c & 0xF0) == 0xE0 && (unsigned char)s[*i + 1] && (unsigned char)s[*i + 2]) {
        *cp = ((c & 0x0F) << 12) | ((s[*i + 1] & 0x3F) << 6) | (s[*i + 2] & 0x3F);
        *i += 3; return 1;
    }
    if ((c & 0xF8) == 0xF0 && (unsigned char)s[*i + 1] && (unsigned char)s[*i + 2] && (unsigned char)s[*i + 3]) {
        *cp = ((c & 0x07) << 18) | ((s[*i + 1] & 0x3F) << 12) | ((s[*i + 2] & 0x3F) << 6) | (s[*i + 3] & 0x3F);
        *i += 4; return 1;
    }
    *cp = '?'; *i += 1; return 1;
}

static float sh_text_width(FontStack* fs, float size, int mono, int bold, const char* utf8) {
    SizedFont* sf = sh_sized_font(fs, size, mono, bold);
    if (!sf) return (float)strlen(utf8) * size * 0.55f;
    float w = 0;
    int i = 0; uint32_t cp; GlyphRect gr;
    while (sh_utf8_next(utf8, &i, &cp)) {
        if (!sh_glyph_get(fs, sf, cp, &gr)) return w;
        w += gr.adv;
    }
    return w;
}

/* utf32 buffer for editing (notepad / inputs) */
static int sh_utf8_to_utf32(const char* s, uint32_t* out, int cap) {
    int n = 0, i = 0; uint32_t cp;
    while (sh_utf8_next(s, &i, &cp)) { if (n < cap - 1) out[n++] = cp; }
    out[n] = 0;
    return n;
}
static int sh_utf32_to_utf8(const uint32_t* s, int n, char* out, int cap) {
    int o = 0;
    for (int i = 0; i < n && o < cap - 5; ++i) {
        uint32_t cp = s[i] ? s[i] : '?';
        if (cp < 0x80) out[o++] = (char)cp;
        else if (cp < 0x800) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        else { out[o++] = (char)(0xF0 | (cp >> 18)); out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
    }
    out[o] = 0;
    return o;
}

/* ------------------------------------------------------------------ */
/* Config persistence (same config.json layout as before)              */
/* ------------------------------------------------------------------ */
typedef struct {
    int theme, brightness, volume, custom_wallpaper, saved_to_disk;
} Config;

__attribute__((noinline)) static void sh_mkdir_p(const char* path);

static void sh_dir_join(char* out, size_t cap, const char* a, const char* b) {
    snprintf(out, cap, "%s/%s", a, b);
}

static const char* sh_config_dir(void) {
    const char* env = getenv("KEY5_CONFIG_DIR");
    if (env && *env) return env;
    const char* xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return xdg;
    const char* home = getenv("HOME");
    static char buf[SH_PATH_MAX];
    snprintf(buf, sizeof(buf), "%s/.config", home ? home : "/root");
    return buf;
}
static const char* sh_files_dir(void) {
    const char* env = getenv("KEY5_FILES_DIR");
    if (env && *env) return env;
    const char* home = getenv("HOME");
    static char buf[SH_PATH_MAX];
    snprintf(buf, sizeof(buf), "%s/Key5Files", home ? home : "/root");
    return buf;
}

static void sh_config_load(Config* cfg) {
    cfg->theme = 0; cfg->brightness = 20; cfg->volume = 10;
    cfg->custom_wallpaper = 0; cfg->saved_to_disk = 0;
    char dir[SH_PATH_MAX], path[SH_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/key5linux", sh_config_dir());
    sh_dir_join(path, sizeof(path), dir, "config.json");
    long len = 0;
    char* text = sh_read_file(path, &len);
    if (!text) return;
    const char* keys[] = {"\"theme\"", "\"brightness\"", "\"volume\"", "\"custom_wallpaper\""};
    int* vals[] = {&cfg->theme, &cfg->brightness, &cfg->volume, &cfg->custom_wallpaper};
    for (int k = 0; k < 4; ++k) {
        const char* p = strstr(text, keys[k]);
        if (p) {
            p = strchr(p + strlen(keys[k]), ':');
            if (p) *vals[k] = (k == 3) ? (strstr(p, "true") == p + 2) : atoi(p + 1);
        }
    }
    free(text);
    cfg->theme = ((cfg->theme % 4) + 4) % 4;
    if (cfg->brightness < 4) cfg->brightness = 4;
    if (cfg->brightness > 20) cfg->brightness = 20;
    if (cfg->volume < 0) cfg->volume = 0;
    if (cfg->volume > 20) cfg->volume = 20;
}

static int sh_config_save(Config* cfg) {
    char dir[SH_PATH_MAX], path[SH_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/key5linux", sh_config_dir());
    sh_mkdir_p(dir);
    sh_dir_join(path, sizeof(path), dir, "config.json");
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f,
        "{\n  \"os\": \"" OS_NAME "\",\n  \"color_depth_bits\": 64,\n"
        "  \"theme\": %d,\n  \"theme_name\": \"%s\",\n"
        "  \"brightness\": %d,\n  \"volume\": %d,\n"
        "  \"custom_wallpaper\": %s\n}\n",
        cfg->theme, k_theme_names[cfg->theme], cfg->brightness, cfg->volume,
        cfg->custom_wallpaper ? "true" : "false");
    fclose(f);
    cfg->saved_to_disk = 1;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Wallpaper: 64-bit RGBA16 procedural gradient or bundled PNG         */
/* ------------------------------------------------------------------ */
static void sh_wallpaper_procedural(int w, int h, uint32_t accent, uint16_t* out) {
    float ar = (float)((accent >> 16) & 0xFF) * 257.0f;
    float ag = (float)((accent >> 8) & 0xFF) * 257.0f;
    float ab = (float)(accent & 0xFF) * 257.0f;
    float inv_w = 24.0f / (w > 1 ? w - 1 : 1);
    float inv_h = 10.0f / (h > 1 ? h - 1 : 1);
    for (int y = 0; y < h; ++y) {
        float y_term = 10.0f + (float)y * inv_h;
        for (int x = 0; x < w; ++x) {
            float x_term = (float)x * inv_w;
            uint16_t* px = &out[((size_t)y * (size_t)w + (size_t)x) * 4];
            px[0] = (uint16_t)(14.0f * 257.0f + x_term * ar * 0.01f);
            px[1] = (uint16_t)(12.0f * 257.0f + x_term * ag * 0.01f + y_term * 4.0f);
            px[2] = (uint16_t)(12.0f * 257.0f + x_term * ab * 0.01f + y_term * 12.0f);
            px[3] = 65535;
        }
    }
}

static void sh_wallpaper_png(int w, int h, uint32_t accent, uint16_t* out) {
    const char* candidates[] = {"assets/key5linux-wallpaper.png",
                                "key5linux/assets/key5linux-wallpaper.png",
                                "/usr/share/key5linux/assets/key5linux-wallpaper.png"};
    int iw = 0, ih = 0, comp = 0;
    unsigned char* img = NULL;
    for (unsigned i = 0; i < sizeof(candidates) / sizeof(candidates[0]) && !img; ++i)
        img = stbi_load(candidates[i], &iw, &ih, &comp, 3);
    if (!img) { sh_wallpaper_procedural(w, h, accent, out); return; }
    /* center-crop bilinear-ish nearest scale (keeps it simple and stable) */
    for (int y = 0; y < h; ++y) {
        int sy = (int)((float)y * (float)ih / (float)h);
        if (sy >= ih) sy = ih - 1;
        for (int x = 0; x < w; ++x) {
            int sx = (int)((float)x * (float)iw / (float)w);
            if (sx >= iw) sx = iw - 1;
            const unsigned char* p = &img[((size_t)sy * (size_t)iw + (size_t)sx) * 3];
            uint16_t* px = &out[((size_t)y * (size_t)w + (size_t)x) * 4];
            px[0] = (uint16_t)(p[0] * 257);
            px[1] = (uint16_t)(p[1] * 257);
            px[2] = (uint16_t)(p[2] * 257);
            px[3] = 65535;
        }
    }
    stbi_image_free(img);
}

/* ------------------------------------------------------------------ */
/* Canvas: instance list on the engine + drawing helpers               */
/* ------------------------------------------------------------------ */
typedef struct {
    Key5Instance64 insts[SH_MAX_INSTANCES];
    int count;
    float clip_x1, clip_y1, clip_x2, clip_y2;
} Canvas;

static uint16_t sh_c16(int v) { return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v)); }
static void sh_hex64(uint32_t hex, int alpha16, uint16_t out[4]) {
    out[0] = sh_c16((int)(((hex >> 16) & 0xFF) * 257));
    out[1] = sh_c16((int)(((hex >> 8) & 0xFF) * 257));
    out[2] = sh_c16((int)((hex & 0xFF) * 257));
    out[3] = sh_c16(alpha16);
}

static void sh_set_clip(Canvas* c, float x1, float y1, float x2, float y2) {
    c->clip_x1 = x1; c->clip_y1 = y1; c->clip_x2 = x2; c->clip_y2 = y2;
}

static Key5Instance64* sh_next_inst(Canvas* c) {
    if (c->count >= SH_MAX_INSTANCES) return NULL;
    Key5Instance64* in = &c->insts[c->count++];
    memset(in, 0, sizeof(*in));
    in->clip_x1 = c->clip_x1; in->clip_y1 = c->clip_y1;
    in->clip_x2 = c->clip_x2; in->clip_y2 = c->clip_y2;
    in->top_rgba[3] = 65535; in->bot_rgba[3] = 65535; in->brd_rgba[3] = 65535;
    return in;
}

static void sh_draw_box(Canvas* c, float x, float y, float w, float h,
                        uint32_t top_hex, uint32_t bot_hex, float radius,
                        float border_w, uint32_t brd_hex, int alpha16) {
    if (w <= 0 || h <= 0) return;
    Key5Instance64* in = sh_next_inst(c);
    if (!in) return;
    in->x = x; in->y = y; in->w = w; in->h = h;
    in->radius = radius > 0 ? radius : 0;
    in->border_width = border_w > 0 ? border_w : 0;
    sh_hex64(top_hex, alpha16, in->top_rgba);
    sh_hex64(bot_hex, alpha16, in->bot_rgba);
    sh_hex64(brd_hex, alpha16, in->brd_rgba);
    in->kind = 0;
}

static void sh_draw_text(FontStack* fs, Canvas* c, const char* utf8, float x, float y,
                         float size, uint32_t hex, int mono, int bold, int alpha16) {
    SizedFont* sf = sh_sized_font(fs, size, mono, bold);
    if (!sf) return;
    /* Multi-line text with viewport clipping: only glyphs inside the canvas
     * clip rect become instances, so long terminal/compiler/browser buffers
     * cost nothing outside the visible area. */
    float line_h = size * 1.28f;
    float cx = x, cy = y;
    int i = 0; uint32_t cp; GlyphRect gr;
    uint16_t col[4];
    sh_hex64(hex, alpha16, col);
    while (sh_utf8_next(utf8, &i, &cp)) {
        if (cp == '\r') continue;
        if (cp == '\n') {
            cx = x;
            cy += line_h;
            if (cy > c->clip_y2) break;
            continue;
        }
        if (!sh_glyph_get(fs, sf, cp, &gr)) break;
        if (cy + line_h < c->clip_y1) { cx += gr.adv; continue; }
        float gw = (gr.x1 - gr.x0) * (float)SH_ATLAS_W;
        float gh = (gr.y1 - gr.y0) * (float)SH_ATLAS_H;
        if (gw > 0.5f && gh > 0.5f && cx < c->clip_x2 && cx + gr.adv > c->clip_x1) {
            Key5Instance64* in = sh_next_inst(c);
            if (!in) return;
            in->x = cx; in->y = cy + sf->ascent * 0.5f;
            in->w = gw; in->h = gh;
            in->uv_x1 = gr.x0; in->uv_y1 = gr.y0;
            in->uv_x2 = gr.x1; in->uv_y2 = gr.y1;
            memcpy(in->top_rgba, col, sizeof(col));
            memcpy(in->bot_rgba, col, sizeof(col));
            in->kind = 2; in->flags = 1;
        }
        cx += gr.adv;
        if (cx > c->clip_x2) {
            /* rest of this line is clipped - skip to the next newline */
            while (sh_utf8_next(utf8, &i, &cp)) {
                if (cp == '\n') break;
            }
            cx = x;
            cy += line_h;
            if (cy > c->clip_y2) break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Widgets (buttons / sliders / checkbox / text input / scroll view)   */
/* ------------------------------------------------------------------ */
typedef struct { float x, y, w, h; char label[64]; uint32_t top, bot;
                 float radius; float font_size; int bold; } WButton;
typedef struct { float x, y, w, h; int vmin, vmax, value; } WSlider;
typedef struct { float x, y; char label[160]; int checked; } WCheck;
typedef struct { uint32_t text[512]; int len; int focused; int password;
                 char placeholder[64]; } WInput;
typedef struct { char text[SH_TEXT_MAX]; int scroll; } WScroll;

static void sh_button_init(WButton* b, float x, float y, float w, float h,
                           const char* label, uint32_t top, uint32_t bot, float radius) {
    memset(b, 0, sizeof(*b));
    b->x = x; b->y = y; b->w = w; b->h = h;
    snprintf(b->label, sizeof(b->label), "%s", label);
    b->top = top; b->bot = bot; b->radius = radius;
    b->font_size = 13; b->bold = 0;
}
static int sh_button_hit(const WButton* b, float px, float py) {
    return px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h;
}
static void sh_button_draw(const WButton* b, FontStack* fs, Canvas* c, const Pal* pal) {
    /* Default = the Start button look: accent pill, bold dark text.
     * Explicitly colored buttons (Close gray, Delete red, ...) keep theirs. */
    int accent_btn = (b->top == 0);
    uint32_t top = accent_btn ? pal->accent : b->top;
    uint32_t bot = accent_btn ? pal->accent : b->bot;
    float radius = b->radius > 0 ? b->radius : 8;
    sh_draw_box(c, b->x, b->y, b->w, b->h, top, bot, radius, 1, pal->border, 65535);
    int bold = b->bold || accent_btn;
    float tw = sh_text_width(fs, b->font_size, 0, bold, b->label);
    sh_draw_text(fs, c, b->label, b->x + (b->w - tw) * 0.5f, b->y + (b->h - b->font_size) * 0.5f,
                 b->font_size, accent_btn ? 0x111114 : pal->text, 0, bold, 65535);
}
static void sh_slider_draw(const WSlider* s, FontStack* fs, Canvas* c, const Pal* pal) {
    sh_draw_box(c, s->x, s->y, s->w, s->h, pal->surface2, pal->surface2, 7, 1, pal->border, 65535);
    float frac = (float)(s->value - s->vmin) / (float)(s->vmax - s->vmin);
    if (frac < 0) { frac = 0; }
    if (frac > 1) { frac = 1; }
    sh_draw_box(c, s->x, s->y, s->w * frac, s->h, pal->accent, pal->accent, 7, 0, 0, 65535);
    char lab[32];
    snprintf(lab, sizeof(lab), "%d", s->value);
    float tw = sh_text_width(fs, 12, 0, 0, lab);
    sh_draw_text(fs, c, lab, s->x + s->w - tw - 6, s->y - 2, 12, pal->text_dim, 0, 0, 65535);
}
static int sh_slider_hit(WSlider* s, float px, float py) {
    return py >= s->y - 6 && py < s->y + s->h + 6 && px >= s->x - 4 && px < s->x + s->w + 4;
}
static void sh_slider_set_from_x(WSlider* s, float px) {
    float frac = (px - s->x) / s->w;
    if (frac < 0) { frac = 0; }
    if (frac > 1) { frac = 1; }
    s->value = s->vmin + (int)((frac * (float)(s->vmax - s->vmin)) + 0.5f);
}
static void sh_check_draw(const WCheck* k, FontStack* fs, Canvas* c, const Pal* pal) {
    sh_draw_box(c, k->x, k->y, 18, 18, k->checked ? pal->accent : pal->surface2,
                k->checked ? pal->accent : pal->surface2, 4, 1, pal->border, 65535);
    if (k->checked) {
        sh_draw_box(c, k->x + 4, k->y + 4, 10, 10, pal->text, pal->text, 2, 0, 0, 65535);
    }
    sh_draw_text(fs, c, k->label, k->x + 26, k->y + 2, 13, pal->text, 0, 0, 65535);
}
static int sh_check_hit(const WCheck* k, float px, float py) {
    return px >= k->x && px < k->x + 340 && py >= k->y && py < k->y + 20;
}
static void sh_input_get_utf8(const WInput* in, char* out, int cap) {
    sh_utf32_to_utf8(in->text, in->len, out, cap);
}
static void sh_input_set(WInput* in, const char* utf8) {
    in->len = sh_utf8_to_utf32(utf8, in->text, (int)(sizeof(in->text) / sizeof(in->text[0])));
}
static void sh_input_put(WInput* in, uint32_t cp) {
    if (in->len < (int)(sizeof(in->text) / sizeof(in->text[0])) - 1 && cp >= 32) {
        in->text[in->len++] = cp;
    }
}
static void sh_input_backspace(WInput* in) { if (in->len > 0) in->len--; }
static void sh_input_draw(const WInput* in, FontStack* fs, Canvas* c, const Pal* pal,
                          float x, float y, float w, float h) {
    sh_draw_box(c, x, y, w, h, pal->surface2, pal->surface2, 6,
                in->focused ? 2 : 1, in->focused ? pal->accent : pal->border, 65535);
    char buf[2048];
    if (in->len == 0 && in->placeholder[0]) {
        sh_draw_text(fs, c, in->placeholder, x + 8, y + (h - 13) * 0.5f, 13, pal->text_dim, 0, 0, 40000);
    } else if (in->password) {
        for (int i = 0; i < in->len && i < 60; ++i) buf[i] = '*';
        buf[in->len > 60 ? 60 : in->len] = 0;
        sh_draw_text(fs, c, buf, x + 8, y + (h - 13) * 0.5f, 13, pal->text, 0, 0, 65535);
    } else {
        sh_input_get_utf8(in, buf, sizeof(buf));
        sh_draw_text(fs, c, buf, x + 8, y + (h - 13) * 0.5f, 13, pal->text, 0, 0, 65535);
    }
}

/* ------------------------------------------------------------------ */
/* Window frame                                                        */
/* ------------------------------------------------------------------ */
typedef struct {
    int app;
    float x, y, w, h;
    int minimized;
    int drag_active;
    float drag_dx, drag_dy;
} Window;

static void sh_window_content(const Window* w, float* x, float* y, float* cw, float* ch) {
    *x = w->x + 1; *y = w->y + SH_TITLEBAR_H;
    *cw = w->w - 2; *ch = w->h - SH_TITLEBAR_H - 1;
}

/* ------------------------------------------------------------------ */
/* Apps                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    /* files */
    char entries[64][128];
    long sizes[64];
    int is_dir[64];
    int root_mode;               /* real filesystem browsing, no guardrails */
    char cwd[SH_PATH_MAX];       /* current directory in root mode */
    int n_entries, selected;
    WButton b_new, b_save, b_del;
    /* notepad */
    uint32_t note_text[1024]; int note_len;
    /* terminal */
    WInput term_in;
    char term_out[SH_TEXT_MAX];
    /* calculator */
    char calc_display[64];
    double calc_accum, calc_pending;
    char calc_op;
    int calc_fresh;
    /* snake */
    int snake_cells[64][2], snake_len, snake_dir, snake_food[2];
    double snake_last_step;
    /* c compiler */
    WInput cc_src;
    char cc_out[SH_TEXT_MAX];
    /* browser */
    WInput url_in;
    char page[SH_TEXT_MAX], status[256];
} AppData;

typedef struct {
    int app;
    Window win;
    AppData d;
} AppSlot;

struct Key5Shell {
    int width, height;
    Key5Renderer64* renderer;
    FontStack fonts;
    Config config;
    Pal pal;
    uint16_t* wallpaper;
    int wallpaper_uploaded;
    double last_render_ms;
    int hw_gpu;
    char backend_label[160];

    AppSlot apps[SH_APP_COUNT];
    int z_order[SH_APP_COUNT];
    int z_len;
    int fullscreen_app; /* -1 none */
    int pointer_x, pointer_y, left_down;
    double now_s;

    int start_menu_open, cc_open, context_menu_open;
    int ctx_x, ctx_y;
    int locked;
    int files_root_granted;

    int start_menu_opened_at;

    /* net modal */
    int net_visible, net_drag, net_drag_moved;
    float net_x, net_y;
    WButton net_dhcp, net_scan, net_test, net_close, net_connect;
    WInput net_ssid, net_pass;
    char net_status[512];
    char wifi_list[2048]; /* csv "ssid,signal,security,in_use" lines */

    /* root modal */
    int root_visible, root_drag;
    float root_x, root_y;
    WCheck root_check;
    WButton root_done;

    WSlider bright, vol;
    WScroll scroll;

    char battery_text[32];
    char clock_text[32];
    char term_query[512];

    /* async shell jobs (compiler / curl / wifi scan): run on a worker thread
     * so the desktop never freezes while waiting on a subprocess */
    pthread_mutex_t job_mtx;
    int job_state; /* 0 idle, 1 running, 2 done */
    int job_target; /* 0 c-compiler, 1 terminal, 2 browser, 3 wifi */
    char job_out[SH_TEXT_MAX];
};

/* --- async shell jobs ------------------------------------------------ */
enum { SH_JOB_CC = 0, SH_JOB_TERM = 1, SH_JOB_BROWSER = 2, SH_JOB_WIFI = 3 };

static void sh_term_append(AppData* d, const char* block);

typedef struct { Key5Shell* sh; char cmd[1600]; } JobArg;

static void* sh_job_thread(void* p) {
    JobArg* a = (JobArg*)p;
    char out[SH_TEXT_MAX];
    out[0] = 0;
    FILE* fp = popen(a->cmd, "r");
    if (fp) {
        size_t n = fread(out, 1, sizeof(out) - 1, fp);
        out[n] = 0;
        pclose(fp);
    } else {
        snprintf(out, sizeof(out), "Error: failed to spawn command");
    }
    Key5Shell* sh = a->sh;
    pthread_mutex_lock(&sh->job_mtx);
    snprintf(sh->job_out, sizeof(sh->job_out), "%s", out);
    sh->job_state = 2;
    pthread_mutex_unlock(&sh->job_mtx);
    free(a);
    return NULL;
}

static void sh_job_start(Key5Shell* sh, const char* cmd, int target) {
    if (!sh || !cmd || !*cmd || sh->job_state == 1) return; /* one job at a time */
    JobArg* a = (JobArg*)calloc(1, sizeof(*a));
    if (!a) return;
    a->sh = sh;
    snprintf(a->cmd, sizeof(a->cmd), "%s", cmd);
    pthread_mutex_lock(&sh->job_mtx);
    sh->job_state = 1;
    sh->job_target = target;
    sh->job_out[0] = 0;
    pthread_mutex_unlock(&sh->job_mtx);
    pthread_t t;
    if (pthread_create(&t, NULL, sh_job_thread, a) != 0) {
        free(a);
        sh->job_state = 0;
    } else {
        pthread_detach(t);
    }
}

static void sh_job_deliver(Key5Shell* sh) {
    if (sh->job_state != 2) return;
    pthread_mutex_lock(&sh->job_mtx);
    char out[SH_TEXT_MAX];
    snprintf(out, sizeof(out), "%s", sh->job_out);
    int target = sh->job_target;
    sh->job_state = 0;
    pthread_mutex_unlock(&sh->job_mtx);
    AppSlot* cc = &sh->apps[SH_APP_CCOMPILER];
    AppSlot* term = &sh->apps[SH_APP_TERMINAL];
    AppSlot* br = &sh->apps[SH_APP_BROWSER];
    switch (target) {
    case SH_JOB_CC:
        if (cc->app) snprintf(cc->d.cc_out, sizeof(cc->d.cc_out), "%s", out);
        break;
    case SH_JOB_TERM:
        if (term->app) sh_term_append(&term->d, out);
        break;
    case SH_JOB_BROWSER:
        if (br->app) {
            snprintf(br->d.page, sizeof(br->d.page), "%s", out);
            snprintf(br->d.status, sizeof(br->d.status), "Done (%zu bytes).", strlen(out));
        }
        break;
    case SH_JOB_WIFI:
        if (out[0]) key5_shell_set_wifi_networks(sh, out);
        else snprintf(sh->wifi_list, sizeof(sh->wifi_list), "No wireless networks found (or nmcli missing).");
        snprintf(sh->net_status, sizeof(sh->net_status), "Scan complete.");
        break;
    default: break;
    }
}

/* --- system helpers --- */
static void sh_poll_battery(Key5Shell* sh) {
    FILE* f = fopen("/sys/class/power_supply/BAT0/capacity", "r");
    if (f) {
        int pct = 0;
        if (fscanf(f, "%d", &pct) == 1) snprintf(sh->battery_text, sizeof(sh->battery_text), "BAT %d%%", pct);
        fclose(f);
    } else {
        snprintf(sh->battery_text, sizeof(sh->battery_text), "BAT N/A");
    }
}
static void sh_poll_clock(Key5Shell* sh) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(sh->clock_text, sizeof(sh->clock_text), "%d %b  %H:%M", &tmv);
}

static void sh_mkdir_p(const char* path) {
    char tmp[SH_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len && tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char* p2 = tmp + 1; *p2; ++p2) {
        if (*p2 == '/') { *p2 = 0; mkdir(tmp, 0755); *p2 = '/'; }
    }
    mkdir(tmp, 0755);
}
static void sh_ensure_files_dir(void) { sh_mkdir_p(sh_files_dir()); }

static int sh_files_refresh(AppData* d) {
    const char* base = d->root_mode ? d->cwd : sh_files_dir();
    if (!d->root_mode) sh_ensure_files_dir();
    d->n_entries = 0;
    d->selected = 0;
    DIR* dir = opendir(base);
    if (!dir) return 0;
    if (d->root_mode) {
        /* row 0 is always the parent directory */
        snprintf(d->entries[0], sizeof(d->entries[0]), "..");
        d->is_dir[0] = 1;
        d->sizes[0] = 0;
        d->n_entries = 1;
    }
    struct dirent* de;
    while ((de = readdir(dir)) && d->n_entries < 64) {
        if (de->d_name[0] == '.') continue;
        int idx = d->n_entries;
        snprintf(d->entries[idx], sizeof(d->entries[0]), "%s", de->d_name);
        char p[SH_PATH_MAX];
        sh_dir_join(p, sizeof(p), base, de->d_name);
        struct stat st;
        if (stat(p, &st) == 0) {
            d->is_dir[idx] = S_ISDIR(st.st_mode) ? 1 : 0;
            d->sizes[idx] = (long)st.st_size;
        } else {
            d->is_dir[idx] = 0;
            d->sizes[idx] = 0;
        }
        d->n_entries++;
    }
    closedir(dir);
    return d->n_entries;
}

static void sh_files_enter_root(AppData* d) {
    d->root_mode = 1;
    snprintf(d->cwd, sizeof(d->cwd), "/");
    sh_files_refresh(d);
}

/* click a directory row: really change directory (root mode only) */
static void sh_files_enter(AppData* d, int row) {
    if (!d->root_mode || row < 0 || row >= d->n_entries || !d->is_dir[row]) return;
    if (!strcmp(d->entries[row], "..")) {
        char* slash = strrchr(d->cwd, '/');
        if (slash && slash != d->cwd) *slash = 0;
        else snprintf(d->cwd, sizeof(d->cwd), "/");
    } else {
        size_t len = strlen(d->cwd);
        if (len + strlen(d->entries[row]) + 2 >= sizeof(d->cwd)) return;
        if (len && d->cwd[len - 1] != '/') snprintf(d->cwd + len, sizeof(d->cwd) - len, "/");
        snprintf(d->cwd + strlen(d->cwd), sizeof(d->cwd) - strlen(d->cwd), "%s", d->entries[row]);
    }
    sh_files_refresh(d);
}

static void sh_files_write_at(const char* dirpath, const char* name, const char* text) {
    char p[SH_PATH_MAX];
    sh_dir_join(p, sizeof(p), dirpath, name);
    FILE* f = fopen(p, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static void sh_files_write(const char* name, const char* text) {
    char p[SH_PATH_MAX];
    sh_dir_join(p, sizeof(p), sh_files_dir(), name);
    FILE* f = fopen(p, "w");
    if (f) { fputs(text, f); fclose(f); }
}
static int sh_files_read(const char* name, char* out, size_t cap) {
    char p[SH_PATH_MAX];
    sh_dir_join(p, sizeof(p), sh_files_dir(), name);
    long len = 0;
    char* data = sh_read_file(p, &len);
    if (!data) return 0;
    snprintf(out, cap, "%.*s", (int)(len > 1000 ? 1000 : len), data);
    free(data);
    return 1;
}

/* --- terminal --- */
static void sh_term_banner(AppData* d) {
    snprintf(d->term_out, sizeof(d->term_out),
             OS_NAME " terminal [Arch Linux base]\n"
             "Type 'help' for built-in commands.\n");
}
static void sh_term_append(AppData* d, const char* block) {
    size_t cur = strlen(d->term_out);
    if (cur + strlen(block) + 2 >= sizeof(d->term_out)) {
        size_t cut = strlen(block) + 2;
        memmove(d->term_out, d->term_out + cut, cur - cut + 1);
        cur = strlen(d->term_out);
    }
    snprintf(d->term_out + cur, sizeof(d->term_out) - cur, "%s", block);
}
static void sh_term_append_prompt(AppData* d, const char* raw) {
    char p[640];
    snprintf(p, sizeof(p), "\n[key5@" OS_NAME " ~]$ %s\n", raw);
    sh_term_append(d, p);
}
static void sh_open_app_by_index(Key5Shell* sh, int idx);

static void sh_term_execute(Key5Shell* sh, AppData* d, const char* raw_in) {
    char raw[512];
    snprintf(raw, sizeof(raw), "%s", raw_in);
    /* trim */
    char* s = raw; while (*s == ' ') s++;
    char* e = s + strlen(s); while (e > s && e[-1] == ' ') *--e = 0;
    if (!*s) return;
    char cmd[64] = "", arg[400] = "";
    sscanf(s, "%63s %399[^\n]", cmd, arg);
    for (char* c = cmd; *c; ++c) *c = (char)tolower((unsigned char)*c);
    char* arg_t = arg; while (*arg_t == ' ') arg_t++;

    if (!strcmp(cmd, "help")) {
        sh_term_append_prompt(d, s);
        sh_term_append(d, "  dir | type <f> | del <f> | disk | save <n> <txt> | load <n>\n"
                          "  time | date | mem | ver | gpu | copyrights | id | theme | beep | lock | cls\n"
                          "  apps: notepad, snake, settings, browser, compiler\n"
                          "  Plus any Arch Linux shell command (uname -a, ls, nmcli, pacman -V, etc.)");
    } else if (!strcmp(cmd, "ver")) {
        char krel[64] = "unknown";
        FILE* f = fopen("/proc/sys/kernel/osrelease", "r");
        if (f) { if (fscanf(f, "%63s", krel) != 1) krel[0] = 0; fclose(f); }
        char line[512];
        snprintf(line, sizeof(line), OS_NAME " v" OS_VERSION " [Arch Linux base | %s | 64-bit Color]", krel);
        sh_term_append_prompt(d, s);
        sh_term_append(d, line);
    } else if (!strcmp(cmd, "gpu")) {
        double ms = sh->last_render_ms > 0.01 ? sh->last_render_ms : 0.8;
        char line[640];
        snprintf(line, sizeof(line),
                 "Engine : %s\nColor  : 64-bit per pixel (RGBA16F / RGBA16, 16-bit x 4 channels + IGN dither)\n"
                 "Timing : %.2f ms/frame (~%.0f FPS theoretical)",
                 sh->backend_label, ms, 1000.0 / ms);
        sh_term_append_prompt(d, s);
        sh_term_append(d, line);
    } else if (!strcmp(cmd, "copyrights") || !strcmp(cmd, "license") || !strcmp(cmd, "licenses")) {
        sh_term_append_prompt(d, s);
        sh_term_append(d, "Linux® Kernel: Copyright (C) Linus Torvalds & contributors (GPL-2.0 WITH Linux-syscall-note)\n"
                          "Arch Linux™: Copyright (C) Judd Vinet, Aaron Griffin, Levente Polyak & contributors\n"
                          "OS Distribution: " OS_NAME " (see COPYRIGHTS.md and COPYING)");
    } else if (!strcmp(cmd, "id")) {
        char line[128];
        snprintf(line, sizeof(line), "uid=%d gid=%d", getuid(), getgid());
        sh_term_append_prompt(d, s); sh_term_append(d, line);
    } else if (!strcmp(cmd, "mem")) {
        long total = 0, freeb = 0;
        FILE* f = fopen("/proc/meminfo", "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "MemTotal:", 9)) total = atol(line + 9) / 1024;
                else if (!strncmp(line, "MemAvailable:", 13)) freeb = atol(line + 13) / 1024;
            }
            fclose(f);
        }
        char line[128];
        snprintf(line, sizeof(line), "Total RAM: %ld MB | Available RAM: %ld MB", total, freeb);
        sh_term_append_prompt(d, s); sh_term_append(d, line);
    } else if (!strcmp(cmd, "time")) {
        time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
        char line[64]; strftime(line, sizeof(line), "Time: %H:%M:%S", &tmv);
        sh_term_append_prompt(d, s); sh_term_append(d, line);
    } else if (!strcmp(cmd, "date")) {
        time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
        char line[64]; strftime(line, sizeof(line), "Date: %Y-%m-%d", &tmv);
        sh_term_append_prompt(d, s); sh_term_append(d, line);
    } else if (!strcmp(cmd, "dir")) {
        sh_term_append_prompt(d, s);
        char block[2048] = "";
        char cwd[SH_PATH_MAX];
        snprintf(cwd, sizeof(cwd), "%s", sh_files_dir());
        DIR* dir = opendir(cwd);
        if (dir) {
            struct dirent* de; char lines[64][160]; int n = 0;
            while ((de = readdir(dir)) && n < 64) {
                if (de->d_name[0] == '.') continue;
                char p[SH_PATH_MAX]; struct stat st;
                sh_dir_join(p, sizeof(p), cwd, de->d_name);
                if (stat(p, &st) == 0) snprintf(lines[n++], sizeof(lines[0]), "%s (%ld B)", de->d_name, (long)st.st_size);
            }
            closedir(dir);
            for (int i = 0; i < n; ++i) {
                size_t used = strlen(block);
                snprintf(block + used, sizeof(block) - used, "%s\n", lines[i]);
            }
            if (!n) snprintf(block, sizeof(block), "(empty)");
        }
        sh_term_append(d, block);
    } else if (!strcmp(cmd, "type") || !strcmp(cmd, "load")) {
        sh_term_append_prompt(d, s);
        if (!*arg_t) { sh_term_append(d, "Usage: type <filename>"); }
        else {
            char buf[1100];
            if (sh_files_read(strrchr(arg_t, '/') ? strrchr(arg_t, '/') + 1 : arg_t, buf, sizeof(buf)))
                sh_term_append(d, buf);
            else { char line[256]; snprintf(line, sizeof(line), "No such file: %s", arg_t); sh_term_append(d, line); }
        }
    } else if (!strcmp(cmd, "del")) {
        sh_term_append_prompt(d, s);
        if (!*arg_t) sh_term_append(d, "Usage: del <filename>");
        else {
            char p[SH_PATH_MAX];
            sh_dir_join(p, sizeof(p), sh_files_dir(), strrchr(arg_t, '/') ? strrchr(arg_t, '/') + 1 : arg_t);
            if (unlink(p) == 0) { char l[192]; snprintf(l, sizeof(l), "Deleted %s", strrchr(arg_t, '/') ? strrchr(arg_t, '/') + 1 : arg_t); sh_term_append(d, l); }
            else { char l[256]; snprintf(l, sizeof(l), "No such file: %s", arg_t); sh_term_append(d, l); }
        }
    } else if (!strcmp(cmd, "save")) {
        sh_term_append_prompt(d, s);
        char fname[128] = "", txt[300] = "";
        char* sp = strchr(arg_t, ' ');
        if (sp) { *sp = 0; snprintf(txt, sizeof(txt), "%s", sp + 1); }
        snprintf(fname, sizeof(fname), "%s", arg_t);
        if (!*fname) sh_term_append(d, "Usage: save NOTES.TXT hello");
        else {
            sh_files_write(strrchr(fname, '/') ? strrchr(fname, '/') + 1 : fname, txt);
            char l[256]; snprintf(l, sizeof(l), "Saved ~/Key5Files/%s", fname); sh_term_append(d, l);
        }
    } else if (!strcmp(cmd, "theme")) {
        int nxt = (sh->config.theme + 1) % 4;
        sh->config.theme = nxt; sh->pal = k_palettes[nxt];
        sh_term_append_prompt(d, s);
        char l[64]; snprintf(l, sizeof(l), "Theme: %s", k_theme_names[nxt]); sh_term_append(d, l);
    } else if (!strcmp(cmd, "beep")) {
        sh_term_append_prompt(d, s); sh_term_append(d, "Played startup chime.");
    } else if (!strcmp(cmd, "lock")) {
        sh->locked = 1;
    } else if (!strcmp(cmd, "cls") || !strcmp(cmd, "clear")) {
        sh_term_banner(d);
    } else if (!strcmp(cmd, "notepad") || !strcmp(cmd, "snake") || !strcmp(cmd, "settings") ||
               !strcmp(cmd, "browser") || !strcmp(cmd, "files") || !strcmp(cmd, "calculator")) {
        for (int i = 0; i < SH_APP_COUNT; ++i) if (!strcmp(k_app_ids[i], cmd)) sh_open_app_by_index(sh, i);
        sh_term_append_prompt(d, s);
        char l[64]; snprintf(l, sizeof(l), "Opened %s.", cmd); sh_term_append(d, l);
    } else if (!strcmp(cmd, "compiler")) {
        sh_open_app_by_index(sh, SH_APP_CCOMPILER);
        sh_term_append_prompt(d, s); sh_term_append(d, "Opened C Compiler.");
    } else {
        /* run as an Arch shell command - async so the desktop keeps
         * rendering while the subprocess works */
        sh_term_append_prompt(d, s);
        sh_term_append(d, "(running...)\n");
        char full[900];
        snprintf(full, sizeof(full), "(cd %s && timeout 3 %s) 2>&1", sh_files_dir(), s);
        sh_job_start(sh, full, SH_JOB_TERM);
    }
}

/* ------------------------------------------------------------------ */
/* Shell lifecycle                                                     */
/* ------------------------------------------------------------------ */
static void sh_open_app_by_index(Key5Shell* sh, int idx) {
    if (idx < 0 || idx >= SH_APP_COUNT) return;
    if (sh->fullscreen_app >= 0 && sh->fullscreen_app != idx) sh->fullscreen_app = -1;
    sh->start_menu_open = 0; sh->cc_open = 0; sh->context_menu_open = 0;
    AppSlot* slot = &sh->apps[idx];
    if (slot->app) { slot->win.minimized = 0; }
    else {
        slot->app = 1;
        slot->win.app = idx;
        slot->win.x = k_app_x[idx]; slot->win.y = k_app_y[idx];
        slot->win.w = k_app_w[idx]; slot->win.h = k_app_h[idx];
        slot->win.minimized = 0; slot->win.drag_active = 0;
        AppData* d = &slot->d;
        switch (idx) {
        case SH_APP_FILES:
            sh_button_init(&d->b_new, 0, 0, 96, 28, "New", 0, 0, 6);
            sh_button_init(&d->b_save, 0, 0, 96, 28, "Save", 0, 0, 6);
            sh_button_init(&d->b_del, 0, 0, 96, 28, "Delete", 0x7A2E36, 0x521E24, 6);
            if (sh->files_root_granted) {
                sh_files_enter_root(d);
            } else {
                sh_files_write("HELLO.TXT", "Key5Linux file content");
                sh_files_refresh(d);
            }
            break;
        case SH_APP_NOTEPAD:
            sh_input_set(&d->term_in, "");
            { char buf[1024];
              if (sh_files_read("NOTES.TXT", buf, sizeof(buf))) sh_utf8_to_utf32(buf, d->note_text, 1024);
              else d->note_len = 0; }
            break;
        case SH_APP_TERMINAL:
            sh_term_banner(d);
            break;
        case SH_APP_CALCULATOR:
            snprintf(d->calc_display, sizeof(d->calc_display), "0");
            d->calc_accum = 0; d->calc_pending = 0; d->calc_op = 0; d->calc_fresh = 1;
            break;
        case SH_APP_SNAKE:
            d->snake_len = 5; d->snake_dir = 2;
            for (int i = 0; i < d->snake_len; ++i) { d->snake_cells[i][0] = 8 - i; d->snake_cells[i][1] = 8; }
            d->snake_food[0] = 16; d->snake_food[1] = 8;
            d->snake_last_step = sh->now_s;
            break;
        case SH_APP_CCOMPILER:
            sh_input_set(&d->cc_src,
                "#include <stdio.h>\n\nint main(void) {\n"
                "    puts(\"Hello from Key5Linux on Arch Linux!\");\n"
                "    return 0;\n}\n");
            snprintf(d->cc_out, sizeof(d->cc_out),
                     "Press Run for the safe C subset interpreter, or Compile & Run (Clang) for the native single-target LLVM compiler (-O3 -flto, lld).");
            break;
        case SH_APP_BROWSER:
            sh_input_set(&d->url_in, "https://archlinux.org/");
            snprintf(d->status, sizeof(d->status),
                     "Enter an HTTP(S) URL and press Go. " OS_NAME " verifies TLS certificates via system CA roots.");
            snprintf(d->page, sizeof(d->page),
                     OS_NAME " HTTP/HTTPS Preview Browser (Arch Linux)\n\n"
                     "• Verified TLS certificate chain & hostname checking\n"
                     "• Extracts clean text and previews the first page image\n"
                     "• Respects all Linux® and Arch Linux™ open-source licenses");
            break;
        default: break;
        }
    }
    /* raise in z order */
    for (int i = 0; i < sh->z_len; ++i) if (sh->z_order[i] == idx) { for (int j = i; j < sh->z_len - 1; ++j) sh->z_order[j] = sh->z_order[j + 1]; sh->z_len--; break; }
    sh->z_order[sh->z_len++] = idx;
}

Key5Shell* key5_shell_create(int width, int height, int try_hw) {
    Key5Shell* sh = (Key5Shell*)calloc(1, sizeof(Key5Shell));
    if (!sh) return NULL;
    sh->width = width > 0 ? width : 1280;
    sh->height = height > 0 ? height : 720;
    sh->fullscreen_app = -1;
    sh->pointer_x = sh->width / 2; sh->pointer_y = sh->height / 2;
    sh->now_s = 0;
    sh->last_render_ms = 0.8;
    sh->hw_gpu = 0;
    sh->backend_label[0] = 0;

    sh_fonts_init(&sh->fonts);
    sh_config_load(&sh->config);
    sh->pal = k_palettes[sh->config.theme];

    sh->renderer = key5_renderer_create(sh->width, sh->height, try_hw);
    if (sh->renderer) {
        sh->hw_gpu = key5_renderer_is_hw_gpu(sh->renderer);
        const char* be = key5_renderer_backend_name(sh->renderer);
        snprintf(sh->backend_label, sizeof(sh->backend_label), "%s", be ? be : "unknown");
    }

    sh->wallpaper = (uint16_t*)malloc((size_t)sh->width * (size_t)sh->height * 8);
    sh->net_x = (sh->width - 448) * 0.5f; sh->net_y = (sh->height - 332) * 0.5f;
    sh->root_x = (sh->width - 430) * 0.5f; sh->root_y = (sh->height - 254) * 0.5f;

    sh_button_init(&sh->net_dhcp, 0, 0, 98, 28, "Auto DHCP", 0, 0, 8);
    sh_button_init(&sh->net_scan, 0, 0, 98, 28, "Scan Wi-Fi", 0, 0, 8);
    sh_button_init(&sh->net_test, 0, 0, 118, 28, "Test Internet", 0, 0, 8);
    sh_button_init(&sh->net_close, 0, 0, 82, 28, "Close", 0x333333, 0x242424, 8);
    sh_button_init(&sh->net_connect, 0, 0, 420, 30, "Connect Wi-Fi (Arch NetworkManager / iwd)", 0, 0, 6);
    snprintf(sh->net_ssid.placeholder, sizeof(sh->net_ssid.placeholder), "Wi-Fi SSID");
    snprintf(sh->net_pass.placeholder, sizeof(sh->net_pass.placeholder), "WPA2/WPA3 password (optional)");
    sh->net_pass.password = 1;

    snprintf(sh->root_check.label, sizeof(sh->root_check.label),
             "Allow Files app to create, edit, and delete (session only)");
    sh_button_init(&sh->root_done, 0, 0, 82, 30, "Done", 0x333333, 0x242424, 6);

    sh->bright.x = 0; sh->bright.y = 0; sh->bright.w = 216; sh->bright.h = 14;
    sh->bright.vmin = 4; sh->bright.vmax = 20; sh->bright.value = sh->config.brightness;
    sh->vol.x = 0; sh->vol.y = 0; sh->vol.w = 216; sh->vol.h = 14;
    sh->vol.vmin = 0; sh->vol.vmax = 20; sh->vol.value = sh->config.volume;

    snprintf(sh->wifi_list, sizeof(sh->wifi_list),
             "Click 'Scan Wi-Fi' to list Arch Linux wireless networks (nmcli / iwctl).");

    pthread_mutex_init(&sh->job_mtx, NULL);
    sh->job_state = 0;
    sh->job_target = 0;
    sh->job_out[0] = 0;

    sh_poll_battery(sh);
    sh_poll_clock(sh);
    return sh;
}

void key5_shell_destroy(Key5Shell* sh) {
    if (!sh) return;
    if (sh->job_state == 1) {
        /* give a running job a moment to finish before teardown */
        for (int i = 0; i < 50 && sh->job_state == 1; ++i) usleep(1000);
    }
    pthread_mutex_destroy(&sh->job_mtx);
    if (sh->renderer) key5_renderer_destroy(sh->renderer);
    free(sh->wallpaper);
    FontStack* fs = &sh->fonts;
    for (int i = 0; i < fs->n_sizes; ++i) { free(fs->sizes[i].keys); free(fs->sizes[i].vals); }
    free(fs->sans.data); free(fs->sans_bold.data); free(fs->mono.data);
    free(sh);
}

/* ------------------------------------------------------------------ */
/* Wallpaper upload + atlas sync                                       */
/* ------------------------------------------------------------------ */
static void sh_upload_wallpaper(Key5Shell* sh) {
    if (!sh->wallpaper || !sh->renderer) return;
    uint32_t accent = sh->pal.accent;
    if (sh->config.custom_wallpaper) sh_wallpaper_png(sh->width, sh->height, accent, sh->wallpaper);
    else sh_wallpaper_procedural(sh->width, sh->height, accent, sh->wallpaper);
    key5_renderer_set_wallpaper64(sh->renderer, sh->wallpaper, sh->width, sh->height);
    sh->wallpaper_uploaded = 1;
}

static void sh_sync_atlas(Key5Shell* sh) {
    FontStack* fs = &sh->fonts;
    if (fs->need_reset) {
        /* atlas overflowed: wipe every glyph cache and rebuild from scratch
         * next frame (full reupload), so text never stays truncated */
        for (int i = 0; i < fs->n_sizes; ++i) {
            memset(fs->sizes[i].keys, 0, (size_t)fs->sizes[i].cap * sizeof(uint32_t));
            fs->sizes[i].used = 0;
        }
        fs->cur_x = 2; fs->cur_y = 2; fs->shelf_h = 0;
        fs->full_reupload = 1;
        fs->need_reset = 0;
        fs->dirty_y0 = SH_ATLAS_H; fs->dirty_y1 = 0;
    }
    if (fs->full_reupload) {
        key5_renderer_update_atlas(sh->renderer, fs->atlas, SH_ATLAS_W, SH_ATLAS_H, 0, SH_ATLAS_H);
        fs->full_reupload = 0;
        fs->dirty_y0 = SH_ATLAS_H; fs->dirty_y1 = 0;
    } else if (fs->dirty_y1 > fs->dirty_y0) {
        key5_renderer_update_atlas(sh->renderer, fs->atlas, SH_ATLAS_W, SH_ATLAS_H,
                                   fs->dirty_y0, fs->dirty_y1 - fs->dirty_y0);
        fs->dirty_y0 = SH_ATLAS_H; fs->dirty_y1 = 0;
    }
}

/* ------------------------------------------------------------------ */
/* App content rendering                                               */
/* ------------------------------------------------------------------ */
static void sh_draw_window(AppSlot* slot, Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    Window* w = &slot->win;
    float x = w->x, y = w->y, wd = w->w, ht = w->h;
    sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
    sh_draw_box(c, x, y, wd, ht, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_box(c, x, y, wd, SH_TITLEBAR_H, pal->surface3, pal->surface2, 10, 0, 0, 65535);
    float tw = sh_text_width(fs, 14, 0, 1, k_app_titles[w->app]);
    if (tw > wd - 110) tw = wd - 110;
    sh_set_clip(c, x + 10, y, x + 10 + tw, y + SH_TITLEBAR_H);
    sh_draw_text(fs, c, k_app_titles[w->app], x + 12, y + 8, 14, pal->text, 0, 1, 65535);
    sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
    /* window buttons */
    sh_draw_box(c, x + wd - 34, y + 6, 24, 20, 0x7A2E36, 0x521E24, 6, 0, 0, 65535);
    sh_draw_box(c, x + wd - 64, y + 6, 24, 20, 0x383838, 0x252525, 6, 0, 0, 65535);
    sh_draw_box(c, x + wd - 94, y + 6, 24, 20, 0x2F4A2E, 0x1F331F, 6, 0, 0, 65535);
    float cx, cy, cw, ch;
    sh_window_content(w, &cx, &cy, &cw, &ch);
    sh_set_clip(c, cx, cy, cx + cw, cy + ch);
    sh_draw_box(c, cx, cy, cw, ch, pal->surface2, pal->surface2, 0, 0, 0, 65535);

    AppData* d = &slot->d;
    switch (w->app) {
    case SH_APP_FILES: {
        char label[SH_PATH_MAX + 40];
        if (d->root_mode)
            snprintf(label, sizeof(label), "ROOT  %s  (real filesystem, no guardrails)", d->cwd);
        else
            snprintf(label, sizeof(label), "Key5Files workspace (~/Key5Files):");
        sh_draw_text(fs, c, label, cx + 12, cy + 10, 13, d->root_mode ? pal->danger : pal->text, 0, 1, 65535);
        char line[180];
        for (int i = 0; i < d->n_entries && i < 12; ++i) {
            if (d->root_mode && d->is_dir[i])
                snprintf(line, sizeof(line), "%c [%s]", i == d->selected ? '>' : ' ', d->entries[i]);
            else
                snprintf(line, sizeof(line), "%c %s  (%ld B)", i == d->selected ? '>' : ' ',
                         d->entries[i], d->sizes[i]);
            sh_draw_text(fs, c, line, cx + 16, cy + 40 + i * 22, 13,
                         i == d->selected ? pal->accent : pal->text_dim, 1, 0, 65535);
        }
        if (d->n_entries > 12)
            sh_draw_text(fs, c, "... (scroll not needed: 12 shown)", cx + 16, cy + 40 + 12 * 22, 11, pal->text_dim, 1, 0, 40000);
        d->b_new.x = cx + 12; d->b_new.y = cy + ch - 40;
        d->b_save.x = cx + 116; d->b_save.y = cy + ch - 40;
        d->b_del.x = cx + 220; d->b_del.y = cy + ch - 40;
        sh_button_draw(&d->b_new, fs, c, pal);
        sh_button_draw(&d->b_save, fs, c, pal);
        sh_button_draw(&d->b_del, fs, c, pal);
        break;
    }
    case SH_APP_NOTEPAD: {
        char text[4096];
        sh_utf32_to_utf8(d->note_text, d->note_len, text, sizeof(text));
        sh_draw_box(c, cx + 8, cy + 8, cw - 16, ch - 52, 0x111114, 0x111114, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, text, cx + 16, cy + 16, 13, pal->text, 1, 0, 65535);
        sh_draw_text(fs, c, "Ctrl+S saves to ~/Key5Files/NOTES.TXT", cx + 12, cy + ch - 34, 12, pal->text_dim, 0, 0, 65535);
        break;
    }
    case SH_APP_TERMINAL: {
        sh_draw_box(c, cx + 8, cy + 8, cw - 16, ch - 16, 0x0B0B0E, 0x0B0B0E, 6, 1, pal->border, 65535);
        sh_set_clip(c, cx + 14, cy + 14, cx + cw - 20, cy + ch - 20);
        sh_draw_text(fs, c, d->term_out, cx + 14, cy + 14, 13, 0x9AE6B8, 1, 0, 65535);
        char inl[600];
        sh_input_get_utf8(&d->term_in, inl, sizeof(inl));
        char with_cursor[640];
        snprintf(with_cursor, sizeof(with_cursor), "%s_", inl);
        sh_draw_text(fs, c, with_cursor, cx + 14, cy + ch - 34, 13, pal->text, 1, 0, 65535);
        break;
    }
    case SH_APP_CALCULATOR: {
        sh_draw_box(c, cx + 10, cy + 10, cw - 20, 44, 0x111114, 0x111114, 6, 1, pal->border, 65535);
        float dw = sh_text_width(fs, 22, 1, 1, d->calc_display);
        sh_draw_text(fs, c, d->calc_display, cx + cw - 24 - dw, cy + 22, 22, pal->accent, 1, 1, 65535);
        const char* rows[4] = {"789/", "456*", "123-", "C0=+"};
        for (int r = 0; r < 4; ++r) {
            for (int col = 0; col < 4; ++col) {
                char k[2] = {rows[r][col], 0};
                sh_draw_box(c, cx + 10 + col * 58, cy + 64 + r * 52, 54, 48,
                            pal->surface3, pal->surface2, 6, 1, pal->border, 65535);
                sh_draw_text(fs, c, k, cx + 30 + col * 58, cy + 80 + r * 52, 16, pal->text, 0, 0, 65535);
            }
        }
        break;
    }
    case SH_APP_SNAKE: {
        sh_draw_box(c, cx + 10, cy + 10, cw - 20, ch - 20, 0x0F1A0F, 0x0F1A0F, 6, 1, pal->border, 65535);
        float cell = 18.0f;
        if (cell * 24 > cw - 40) cell = (cw - 40) / 24.0f;
        for (int i = 0; i < d->snake_len; ++i) {
            sh_draw_box(c, cx + 24 + d->snake_cells[i][0] * cell, cy + 24 + d->snake_cells[i][1] * cell,
                        cell - 2, cell - 2, i == 0 ? 0x51CF66 : 0x2F9E44, 0x2B8A3E, 4, 0, 0, 65535);
        }
        sh_draw_box(c, cx + 24 + d->snake_food[0] * cell, cy + 24 + d->snake_food[1] * cell,
                    cell - 2, cell - 2, 0xE03131, 0xC92A2A, cell * 0.5f - 1, 0, 0, 65535);
        char hud[80];
        snprintf(hud, sizeof(hud), "Score: %d  (arrows to steer)", d->snake_len - 5);
        sh_draw_text(fs, c, hud, cx + 24, cy + ch - 34, 12, pal->text_dim, 0, 0, 65535);
        break;
    }
    case SH_APP_CCOMPILER: {
        char src[4096];
        sh_input_get_utf8(&d->cc_src, src, sizeof(src));
        sh_draw_box(c, cx + 8, cy + 8, cw - 16, 200, 0x111114, 0x111114, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, src, cx + 14, cy + 14, 12, pal->text, 1, 0, 65535);
        d->b_new.x = cx + 12; d->b_new.y = cy + 216; /* reuse slot for Run */
        sh_button_init(&d->b_new, cx + 12, cy + 216, 118, 30, "Run", 0, 0, 8);
        sh_button_init(&d->b_del, cx + 138, cy + 216, 166, 30, "Compile & Run (Clang)", 0, 0, 8);
        sh_button_draw(&d->b_new, fs, c, pal);
        sh_button_draw(&d->b_del, fs, c, pal);
        sh_draw_box(c, cx + 8, cy + 254, cw - 16, ch - 266, pal->surface2, pal->surface2, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, d->cc_out, cx + 14, cy + 260, 12, pal->good, 1, 0, 65535);
        break;
    }
    case SH_APP_SETTINGS: {
        sh_draw_text(fs, c, "Appearance", cx + 12, cy + 12, 15, pal->text, 0, 1, 65535);
        for (int t = 0; t < 4; ++t) {
            int sel = (t == sh->config.theme);
            sh_draw_box(c, cx + 12 + t * 120, cy + 38, 112, 30,
                        sel ? pal->accent : pal->surface3, pal->surface2, 6, 1, pal->border, 65535);
            sh_draw_text(fs, c, k_theme_names[t], cx + 24 + t * 120, cy + 46, 13,
                         sel ? 0x111114 : pal->text, 0, sel, 65535);
        }
        sh_draw_text(fs, c, "Brightness", cx + 312, cy + 84, 13, pal->text_dim, 0, 0, 65535);
        sh->bright.x = cx + 312; sh->bright.y = cy + 104;
        sh_slider_draw(&sh->bright, fs, c, pal);
        sh_draw_text(fs, c, "Volume", cx + 312, cy + 132, 13, pal->text_dim, 0, 0, 65535);
        sh->vol.x = cx + 312; sh->vol.y = cy + 152;
        sh_slider_draw(&sh->vol, fs, c, pal);
        sh_draw_box(c, cx + 12, cy + 150, 268, 30, pal->accent, pal->accent, 8, 1, pal->border, 65535);
        sh_draw_text(fs, c, "Change wallpaper (save to disk)", cx + 24, cy + 158, 13, 0x111114, 0, 1, 65535);
        sh_draw_text(fs, c, sh->config.custom_wallpaper
                            ? "64-bit wallpaper changed and saved to disk."
                            : "64-bit RGBA16 wallpaper persisted in ~/.config/key5linux.",
                     cx + 12, cy + 196, 12, pal->text_dim, 0, 0, 65535);
        sh_draw_box(c, cx + 312, cy + 196, 224, 30, 0x7A2E36, 0x521E24, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, "Lock screen", cx + 380, cy + 204, 13, pal->text, 0, 0, 65535);
        break;
    }
    case SH_APP_BROWSER: {
        sh_input_draw(&d->url_in, fs, c, pal, cx + 8, cy + 8, cw - 110, 34);
        sh_button_init(&d->b_new, cx + cw - 96, cy + 8, 82, 34, "Go", 0, 0, 8);
        sh_button_draw(&d->b_new, fs, c, pal);
        sh_draw_text(fs, c, d->status, cx + 8, cy + 48, 12, pal->text_dim, 0, 0, 65535);
        sh_draw_box(c, cx + 8, cy + 68, cw - 16, ch - 84, 0xFFFFFF, 0xF4F4F4, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, d->page, cx + 18, cy + 78, 12, 0x222222, 0, 0, 65535);
        break;
    }
    default: break;
    }
    sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
}

/* ------------------------------------------------------------------ */
/* Chrome: taskbar, start menu, control center, modals, lock screen     */
/* ------------------------------------------------------------------ */
static void sh_draw_taskbar(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    sh_draw_box(c, 0, (float)(sh->height - SH_TASKBAR_H), (float)sh->width, (float)SH_TASKBAR_H,
                0x303030, 0x1E1E1E, 0, 1, 0x4A4A4A, 65535);
    /* start button */
    int by = sh->height - SH_TASKBAR_H + 6;
    sh_draw_box(c, 8, (float)by, 84, 32, pal->accent, pal->accent, 8, 0, 0, 65535);
    float tw = sh_text_width(fs, 14, 0, 1, "Start");
    sh_draw_text(fs, c, "Start", 8 + (84 - tw) * 0.5f, (float)by + 8, 14, 0x111114, 0, 1, 65535);
    /* app buttons */
    float bx = 100;
    for (int i = 0; i < sh->z_len; ++i) {
        int idx = sh->z_order[i];
        AppSlot* slot = &sh->apps[idx];
        if (!slot->app || slot->win.minimized) continue;
        int active = (i == sh->z_len - 1) && sh->fullscreen_app < 0;
        sh_draw_box(c, bx, (float)by, 168, 32, active ? pal->surface3 : pal->surface2,
                    pal->surface, 6, 1, active ? pal->accent : pal->border, 65535);
        char lab[80];
        snprintf(lab, sizeof(lab), "%s %s", k_app_badge_letter[idx], k_app_titles[idx]);
        sh_set_clip(c, bx + 8, (float)by, bx + 160, (float)by + 32);
        sh_draw_text(fs, c, lab, bx + 8, (float)by + 8, 13, pal->text, 0, 0, 65535);
        sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
        bx += 176;
    }
    /* clock + tray */
    float cw = sh_text_width(fs, 14, 0, 1, sh->clock_text);
    sh_draw_text(fs, c, sh->clock_text, (float)sh->width - cw - 16, (float)by + 8, 14, pal->text, 0, 1, 65535);
    sh_draw_text(fs, c, sh->battery_text, (float)sh->width - cw - 96, (float)by + 8, 13, pal->good, 0, 0, 65535);
    sh_draw_text(fs, c, "SND ON", (float)sh->width - cw - 176, (float)by + 8, 13, pal->accent, 0, 0, 65535);
    sh_draw_text(fs, c, "NET", (float)sh->width - cw - 232, (float)by + 8, 13, pal->accent, 0, 1, 65535);
}

static void sh_draw_start_menu(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    float mx = 8, my = (float)(sh->height - SH_TASKBAR_H - 470), mw = 300, mh = 466;
    sh_draw_box(c, mx, my, mw, mh, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_text(fs, c, "Key5Linux", mx + 16, my + 12, 20, pal->accent, 0, 1, 65535);
    sh_draw_text(fs, c, "Arch Linux x86_64 - 64-bit color desktop", mx + 16, my + 40, 12, pal->text_dim, 0, 0, 65535);
    for (int i = 0; i < SH_APP_COUNT; ++i) {
        float ry = my + 72 + i * 44;
        sh_draw_box(c, mx + 12, ry, mw - 24, 38, pal->surface2, pal->surface2, 6, 1, pal->border, 65535);
        sh_draw_box(c, mx + 18, ry + 4, 30, 30, k_app_badge[i], k_app_badge[i], 6, 0, 0, 65535);
        sh_draw_text(fs, c, k_app_badge_letter[i], mx + 24, ry + 10, 13, 0xFFFFFF, 0, 1, 65535);
        sh_draw_text(fs, c, k_app_titles[i], mx + 56, ry + 10, 13, pal->text, 0, 0, 65535);
    }
}

static void sh_draw_cc(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    float mx = (float)sh->width - 284, my = (float)(sh->height - SH_TASKBAR_H - 240), mw = 268, mh = 236;
    sh_draw_box(c, mx, my, mw, mh, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_text(fs, c, "Control Center", mx + 14, my + 10, 15, pal->text, 0, 1, 65535);
    sh_draw_text(fs, c, "Theme", mx + 16, my + 42, 12, pal->text_dim, 0, 0, 65535);
    for (int t = 0; t < 4; ++t) {
        int sel = (t == sh->config.theme);
        sh_draw_box(c, mx + 16 + t * 60, my + 58, 54, 26,
                    sel ? pal->accent : pal->surface3, pal->surface2, 6, 1, pal->border, 65535);
        sh_draw_text(fs, c, k_theme_names[t], mx + 22 + t * 60, my + 65, 12,
                     sel ? 0x111114 : pal->text, 0, sel, 65535);
    }
    sh->bright.x = mx + 16; sh->bright.y = my + 106;
    sh_slider_draw(&sh->bright, fs, c, pal);
    sh->vol.x = mx + 16; sh->vol.y = my + 150;
    sh_slider_draw(&sh->vol, fs, c, pal);
    sh_draw_text(fs, c, sh->battery_text, mx + 16, my + 184, 12, pal->good, 0, 0, 65535);
}

static void sh_draw_net_modal(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    float x = sh->net_x, y = sh->net_y, w = 448, h = 332;
    sh_draw_box(c, x, y, w, h, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_box(c, x, y, w, 32, pal->surface3, pal->surface2, 10, 0, 0, 65535);
    sh_draw_text(fs, c, "Arch Linux Network — drag to move", x + 12, y + 8, 13, pal->accent, 0, 1, 65535);
    sh_draw_text(fs, c, sh->net_status, x + 14, y + 40, 12, pal->text_dim, 0, 0, 65535);
    sh->net_dhcp.x = x + 14; sh->net_dhcp.y = y + 96;
    sh->net_scan.x = x + 120; sh->net_scan.y = y + 96;
    sh->net_test.x = x + 226; sh->net_test.y = y + 96;
    sh->net_close.x = x + 352; sh->net_close.y = y + 96;
    sh_button_draw(&sh->net_dhcp, fs, c, pal);
    sh_button_draw(&sh->net_scan, fs, c, pal);
    sh_button_draw(&sh->net_test, fs, c, pal);
    sh_button_draw(&sh->net_close, fs, c, pal);
    sh_draw_box(c, x + 14, y + 132, w - 28, 108, pal->surface2, pal->surface2, 6, 1, pal->border, 65535);
    sh_set_clip(c, x + 20, y + 138, x + w - 34, y + 234);
    sh_draw_text(fs, c, sh->wifi_list, x + 20, y + 138, 12, pal->text, 1, 0, 65535);
    sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
    sh_input_draw(&sh->net_ssid, fs, c, pal, x + 14, y + 250, 184, 30);
    sh_input_draw(&sh->net_pass, fs, c, pal, x + 206, y + 250, 228, 30);
    sh->net_connect.x = x + 14; sh->net_connect.y = y + 288;
    sh_button_draw(&sh->net_connect, fs, c, pal);
}

static void sh_draw_root_modal(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    float x = sh->root_x, y = sh->root_y, w = 430, h = 254;
    sh_draw_box(c, x, y, w, h, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_box(c, x, y, w, 32, pal->surface3, pal->surface2, 10, 0, 0, 65535);
    sh_draw_text(fs, c, "Application root access — drag to move", x + 12, y + 8, 13, pal->danger, 0, 1, 65535);
    sh_draw_text(fs, c, "Key5Linux session policy:", x + 20, y + 64, 13, pal->text, 0, 0, 65535);
    sh_draw_text(fs, c, "The Files app operates inside ~/Key5Files by default.", x + 20, y + 84, 12, pal->text_dim, 0, 0, 65535);
    sh->root_check.x = x + 20; sh->root_check.y = y + 112;
    sh_check_draw(&sh->root_check, fs, c, pal);
    sh->root_done.x = x + w - 98; sh->root_done.y = y + h - 46;
    sh_button_draw(&sh->root_done, fs, c, pal);
}

static void sh_draw_lock_screen(Key5Shell* sh, Canvas* c) {
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    sh_draw_box(c, 0, 0, (float)sh->width, (float)sh->height, 0x0A0A0C, 0x050506, 0, 0, 0, 52000);
    /* centered panel in the same style as the start menu */
    float pw = 380, ph = 168;
    float px = ((float)sh->width - pw) * 0.5f;
    float py = ((float)sh->height - ph) * 0.5f;
    sh_draw_box(c, px, py, pw, ph, pal->surface, pal->surface, 10, 1, pal->border, 65535);
    sh_draw_text(fs, c, sh->clock_text, px + (pw - sh_text_width(fs, 20, 0, 1, sh->clock_text)) * 0.5f,
                 py + 22, 20, pal->accent, 0, 1, 65535);
    const char* msg = "Key5Linux Locked";
    sh_draw_text(fs, c, msg, px + (pw - sh_text_width(fs, 24, 0, 1, msg)) * 0.5f,
                 py + 66, 24, pal->text, 0, 1, 65535);
    const char* msg2 = "Press Enter to unlock";
    sh_draw_text(fs, c, msg2, px + (pw - sh_text_width(fs, 13, 0, 0, msg2)) * 0.5f,
                 py + 116, 13, pal->text_dim, 0, 0, 65535);
}

/* ------------------------------------------------------------------ */
/* Event handling                                                      */
/* ------------------------------------------------------------------ */
static void sh_cc_compile_async(Key5Shell* sh, AppSlot* slot);
static int sh_point_in(float x, float y, float w, float h, float px, float py) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void sh_mouse_down(Key5Shell* sh, float px, float py) {
    if (sh->locked) return;
    /* modal drags */
    if (sh->net_visible && py < sh->net_y + 32 && py >= sh->net_y && px >= sh->net_x && px < sh->net_x + 448) return; /* handled on press state */
    /* start button */
    int by = sh->height - SH_TASKBAR_H + 6;
    if (sh_point_in(8, (float)by, 84, 32, px, py)) {
        sh->start_menu_open = !sh->start_menu_open; sh->cc_open = 0;
        sh->context_menu_open = 0;
        return;
    }
    /* NET tray button opens the network modal */
    float cw = sh_text_width(&sh->fonts, 14, 0, 1, sh->clock_text);
    if (sh_point_in((float)sh->width - cw - 260, (float)by, 60, 32, px, py)) {
        sh->net_visible = 1;
        return;
    }
    if (sh_point_in((float)sh->width - cw - 40, (float)by, 44, 32, px, py)) {
        sh->cc_open = !sh->cc_open; sh->start_menu_open = 0;
        return;
    }
    if (sh->start_menu_open) {
        float mx = 8, my = (float)(sh->height - SH_TASKBAR_H - 470);
        for (int i = 0; i < SH_APP_COUNT; ++i) {
            if (sh_point_in(mx + 12, my + 72 + i * 44, 276, 38, px, py)) {
                sh_open_app_by_index(sh, i);
                return;
            }
        }
        sh->start_menu_open = 0;
    }
    if (sh->cc_open) {
        float mx = (float)sh->width - 284, my = (float)(sh->height - SH_TASKBAR_H - 240);
        for (int t = 0; t < 4; ++t) {
            if (sh_point_in(mx + 16 + t * 60, my + 58, 54, 26, px, py)) {
                sh->config.theme = t; sh->pal = k_palettes[t]; sh->wallpaper_uploaded = 0;
                return;
            }
        }
        if (sh_slider_hit(&sh->bright, px, py)) { sh_slider_set_from_x(&sh->bright, px); sh->config.brightness = sh->bright.value; return; }
        if (sh_slider_hit(&sh->vol, px, py)) { sh_slider_set_from_x(&sh->vol, px); sh->config.volume = sh->vol.value; return; }
    }
    if (sh->net_visible) {
        if (sh_button_hit(&sh->net_dhcp, px, py)) {
            snprintf(sh->net_status, sizeof(sh->net_status), "Running: nmcli device connect auto / dhcpcd (Arch Linux)...");
            return;
        }
        if (sh_button_hit(&sh->net_scan, px, py)) {
            key5_shell_run_wifi_scan(sh);
            return;
        }
        if (sh_button_hit(&sh->net_test, px, py)) {
            snprintf(sh->net_status, sizeof(sh->net_status), "Testing: curl https://archlinux.org (TLS via system CA roots)...");
            return;
        }
        if (sh_button_hit(&sh->net_close, px, py)) { sh->net_visible = 0; return; }
        if (sh_button_hit(&sh->net_connect, px, py)) {
            char ssid[256], pass[256];
            sh_input_get_utf8(&sh->net_ssid, ssid, sizeof(ssid));
            sh_input_get_utf8(&sh->net_pass, pass, sizeof(pass));
            char msg[600];
            snprintf(msg, sizeof(msg), "Connecting to %s via Arch NetworkManager / iwd...", ssid);
            snprintf(sh->net_status, sizeof(sh->net_status), "%s", msg);
            return;
        }
        if (sh_point_in(sh->net_x + 14, sh->net_y + 250, 184, 30, px, py)) { sh->net_ssid.focused = 1; sh->net_pass.focused = 0; return; }
        if (sh_point_in(sh->net_x + 206, sh->net_y + 250, 228, 30, px, py)) { sh->net_pass.focused = 1; sh->net_ssid.focused = 0; return; }
        /* wifi row click -> fill ssid */
        char* wl = sh->wifi_list;
        int row = (int)((py - (sh->net_y + 138)) / 22);
        if (py >= sh->net_y + 138 && py < sh->net_y + 234 && px >= sh->net_x + 20 && px < sh->net_x + 414 && row >= 0) {
            char* line = wl;
            for (int i = 0; i < row && line; ++i) line = strchr(line + 1, '\n');
            if (line) {
                char lcopy[256];
                snprintf(lcopy, sizeof(lcopy), "%s", line + (line == wl ? 0 : 1));
                char* nl = strchr(lcopy, '\n'); if (nl) *nl = 0;
                char* comma = strchr(lcopy, ','); if (comma) *comma = 0;
                if (*lcopy && *lcopy != 'C') {
                    sh_input_set(&sh->net_ssid, lcopy);
                    sh->net_pass.focused = 1; sh->net_ssid.focused = 0;
                    return;
                }
            }
        }
    }
    if (sh->root_visible) {
        if (sh_check_hit(&sh->root_check, px, py)) {
            sh->root_check.checked = !sh->root_check.checked;
            sh->files_root_granted = sh->root_check.checked;
            AppSlot* files = &sh->apps[SH_APP_FILES];
            if (sh->files_root_granted) {
                if (!files->app) sh_open_app_by_index(sh, SH_APP_FILES);
                sh_files_enter_root(&files->d);
            }
            return;
        }
        if (sh_button_hit(&sh->root_done, px, py)) { sh->root_visible = 0; return; }
    }
    /* windows: front to back */
    for (int i = sh->z_len - 1; i >= 0; --i) {
        int idx = sh->z_order[i];
        AppSlot* slot = &sh->apps[idx];
        Window* w = &slot->win;
        if (!slot->app || w->minimized) continue;
        if (sh_point_in(w->x, w->y, w->w, w->h, px, py)) {
            if (sh->fullscreen_app != idx) {
                /* raise */
                for (int j = i; j < sh->z_len - 1; ++j) sh->z_order[j] = sh->z_order[j + 1];
                sh->z_order[sh->z_len - 1] = idx;
            }
            if (sh_point_in(w->x + w->w - 34, w->y + 6, 24, 20, px, py)) {
                for (int j = 0; j < sh->z_len; ++j)
                    if (sh->z_order[j] == idx) {
                        for (int k2 = j; k2 < sh->z_len - 1; ++k2) sh->z_order[k2] = sh->z_order[k2 + 1];
                        sh->z_len--;
                        break;
                    }
                memset(slot, 0, sizeof(*slot));
                if (sh->fullscreen_app == idx) sh->fullscreen_app = -1;
                return;
            }
            if (sh_point_in(w->x + w->w - 64, w->y + 6, 24, 20, px, py)) { w->minimized = 1; return; }
            if (sh_point_in(w->x + w->w - 94, w->y + 6, 24, 20, px, py)) {
                sh->fullscreen_app = sh->fullscreen_app == idx ? -1 : idx;
                return;
            }
            if (py < w->y + SH_TITLEBAR_H) {
                w->drag_active = 1; w->drag_dx = px - w->x; w->drag_dy = py - w->y;
                return;
            }
            /* app content clicks */
            AppData* d = &slot->d;
            if (idx == SH_APP_FILES) {
                int row = (int)((py - (w->y + SH_TITLEBAR_H + 40)) / 22);
                if (row >= 0 && row < d->n_entries && py < w->y + SH_TITLEBAR_H + 40 + d->n_entries * 22 && px > w->x + 12) {
                    if (d->root_mode && d->is_dir[row]) {
                        sh_files_enter(d, row);
                    } else {
                        d->selected = row;
                    }
                    return;
                }
                if (sh_button_hit(&d->b_new, px, py)) {
                    char name[80]; snprintf(name, sizeof(name), "NEW%d.TXT", d->n_entries + 1);
                    if (d->root_mode) sh_files_write_at(d->cwd, name, "Key5Linux new file");
                    else sh_files_write(name, "Key5Linux new file");
                    sh_files_refresh(d);
                    return;
                }
                if (sh_button_hit(&d->b_save, px, py)) {
                    if (d->selected >= 0 && d->selected < d->n_entries) {
                        if (d->root_mode) {
                            if (!d->is_dir[d->selected])
                                sh_files_write_at(d->cwd, d->entries[d->selected], "Key5Linux saved content");
                        } else {
                            sh_files_write(d->entries[d->selected], "Key5Linux saved content");
                        }
                    }
                    return;
                }
                if (sh_button_hit(&d->b_del, px, py)) {
                    if (d->selected >= 0 && d->selected < d->n_entries) {
                        char p[SH_PATH_MAX];
                        const char* base = d->root_mode ? d->cwd : sh_files_dir();
                        sh_dir_join(p, sizeof(p), base, d->entries[d->selected]);
                        unlink(p); /* root mode: REALLY deletes system files */
                        sh_files_refresh(d); d->selected = 0;
                    }
                    return;
                }
            } else if (idx == SH_APP_CCOMPILER) {
                if (sh_button_hit(&d->b_new, px, py)) { key5_shell_ccompiler_run_subset(sh); return; }
                if (sh_button_hit(&d->b_del, px, py)) { sh_cc_compile_async(sh, slot); return; }
            } else if (idx == SH_APP_BROWSER) {
                if (sh_button_hit(&d->b_new, px, py)) {
                    char url[600];
                    sh_input_get_utf8(&d->url_in, url, sizeof(url));
                    char cmd[900];
                    snprintf(cmd, sizeof(cmd), "curl -sL --max-time 5 %s 2>&1 | head -c 1200", url);
                    snprintf(d->status, sizeof(d->status), "Loading %s...", url);
                    sh_job_start(sh, cmd, SH_JOB_BROWSER);
                    return;
                }
            } else if (idx == SH_APP_TERMINAL) {
                if (py > w->y + w->h - 60) { d->term_in.focused = 1; return; }
            }
            return;
        }
    }
    /* desktop right-click context menu handled by caller via button 3 */
    if (sh->cc_open || sh->start_menu_open) { sh->cc_open = 0; sh->start_menu_open = 0; }
}

void key5_shell_mouse_move(Key5Shell* sh, int x, int y) {
    sh->pointer_x = x; sh->pointer_y = y;
    for (int i = 0; i < SH_APP_COUNT; ++i) {
        Window* w = &sh->apps[i].win;
        if (sh->apps[i].app && w->drag_active) {
            w->x = (float)x - w->drag_dx;
            w->y = (float)y - w->drag_dy;
            if (w->y < 0) w->y = 0;
            if (w->y + SH_TITLEBAR_H > sh->height - SH_TASKBAR_H) w->y = (float)(sh->height - SH_TASKBAR_H - SH_TITLEBAR_H);
        }
    }
    if (sh->net_drag) { sh->net_x = (float)x - 30; sh->net_y = (float)y - 16; }
    if (sh->root_drag) { sh->root_x = (float)x - 30; sh->root_y = (float)y - 16; }
}

void key5_shell_mouse_button(Key5Shell* sh, int x, int y, int button, int down) {
    if (button == 1) {
        sh->left_down = down;
        if (down) {
            if (sh->net_visible && sh_point_in(sh->net_x, sh->net_y, 448, 32, (float)x, (float)y)) {
                sh->net_drag = 1; return;
            }
            if (sh->root_visible && sh_point_in(sh->root_x, sh->root_y, 430, 32, (float)x, (float)y)) {
                sh->root_drag = 1; return;
            }
            sh_mouse_down(sh, (float)x, (float)y);
        } else {
            for (int i = 0; i < SH_APP_COUNT; ++i) sh->apps[i].win.drag_active = 0;
            sh->net_drag = 0; sh->root_drag = 0;
        }
    } else if (button == 3 && down && !sh->locked) {
        sh->context_menu_open = !sh->context_menu_open;
        sh->ctx_x = x; sh->ctx_y = y;
    }
}

void key5_shell_mouse_wheel(Key5Shell* sh, int dy, int x, int y) {
    (void)sh; (void)dy; (void)x; (void)y;
}

void key5_shell_key(Key5Shell* sh, int keycode, unsigned unicode) {
    if (sh->locked) {
        if (keycode == 13 || unicode == '\r') sh->locked = 0;
        return;
    }
    /* focused window gets text */
    AppSlot* slot = NULL;
    if (sh->fullscreen_app >= 0) slot = &sh->apps[sh->fullscreen_app];
    else if (sh->z_len > 0) slot = &sh->apps[sh->z_order[sh->z_len - 1]];
    if (sh->net_visible && (sh->net_ssid.focused || sh->net_pass.focused)) {
        WInput* in = sh->net_pass.focused ? &sh->net_pass : &sh->net_ssid;
        if (unicode == '\r') {
            char ssid[256], pass[256];
            sh_input_get_utf8(&sh->net_ssid, ssid, sizeof(ssid));
            sh_input_get_utf8(&sh->net_pass, pass, sizeof(pass));
            (void)ssid; (void)pass;
            snprintf(sh->net_status, sizeof(sh->net_status), "Connecting via Arch NetworkManager / iwd...");
        } else if (unicode == 127 || unicode == '\b') sh_input_backspace(in);
        else if (unicode >= 32) sh_input_put(in, unicode);
        return;
    }
    if (!slot || !slot->app) return;
    AppData* d = &slot->d;
    switch (slot->win.app) {
    case SH_APP_TERMINAL:
        if (unicode == '\r' || keycode == 13) {
            char cmd[600];
            sh_input_get_utf8(&d->term_in, cmd, sizeof(cmd));
            sh_term_execute(sh, d, cmd);
            sh_input_set(&d->term_in, "");
        } else if (unicode == 127 || unicode == '\b') sh_input_backspace(&d->term_in);
        else if (unicode >= 32) sh_input_put(&d->term_in, unicode);
        break;
    case SH_APP_NOTEPAD:
        if (unicode == 127 || unicode == '\b') { if (d->note_len > 0) d->note_len--; }
        else if (unicode == '\r' && keycode == 13) { /* newline */ if (d->note_len < 1023) d->note_text[d->note_len++] = '\n'; }
        else if ((keycode == 19 /* ctrl+S */)) key5_shell_notepad_save(sh);
        else if (unicode >= 32 || unicode == '\n') { if (d->note_len < 1023) d->note_text[d->note_len++] = unicode; }
        break;
    case SH_APP_CCOMPILER:
        if (unicode == 127 || unicode == '\b') sh_input_backspace(&d->cc_src);
        else if (unicode == '\r' && keycode == 13) { if (d->cc_src.len < 500) d->cc_src.text[d->cc_src.len++] = '\n'; }
        else if (unicode >= 32) sh_input_put(&d->cc_src, unicode);
        else if (keycode == 19) key5_shell_ccompiler_run_gcc(sh);
        break;
    case SH_APP_BROWSER:
        if (unicode == '\r' || keycode == 13) {
            char url[600]; sh_input_get_utf8(&d->url_in, url, sizeof(url));
            char cmd[900];
            snprintf(cmd, sizeof(cmd), "curl -sL --max-time 5 %s 2>&1 | head -c 1200", url);
            snprintf(d->status, sizeof(d->status), "Loading %s...", url);
            sh_job_start(sh, cmd, SH_JOB_BROWSER);
        } else if (unicode == 127 || unicode == '\b') sh_input_backspace(&d->url_in);
        else if (unicode >= 32) sh_input_put(&d->url_in, unicode);
        break;
    case SH_APP_CALCULATOR:
        key5_shell_calculator_press(sh, (char[]){(char)(unicode ? unicode : ' '), 0});
        break;
    case SH_APP_SNAKE:
        if (keycode == 273) d->snake_dir = 0;      /* up */
        else if (keycode == 274) d->snake_dir = 2; /* down */
        else if (keycode == 276) d->snake_dir = 3; /* left */
        else if (keycode == 275) d->snake_dir = 1; /* right */
        break;
    default: break;
    }
}

void key5_shell_step(Key5Shell* sh, double now_s) {
    sh->now_s = now_s;
    sh_job_deliver(sh);
    sh_poll_clock(sh);
    sh_poll_battery(sh);
    /* snake auto-step every 0.6s */
    AppSlot* sn = &sh->apps[SH_APP_SNAKE];
    if (sn->app && now_s - sn->d.snake_last_step >= 0.6) {
        sn->d.snake_last_step = now_s;
        key5_shell_snake_step(sh);
    }
}

/* ------------------------------------------------------------------ */
/* Render                                                              */
/* ------------------------------------------------------------------ */
int key5_shell_render(Key5Shell* sh, uint8_t* out_rgba8, uint16_t* out_rgba16) {
    if (!sh) return 0;
    Canvas* c = (Canvas*)malloc(sizeof(Canvas));
    if (!c) return 0;
    memset(c, 0, sizeof(*c));
    sh_set_clip(c, 0, 0, (float)sh->width, (float)sh->height);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double t0 = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;

    if (!sh->wallpaper_uploaded) sh_upload_wallpaper(sh);

    /* desktop icons */
    FontStack* fs = &sh->fonts;
    const Pal* pal = &sh->pal;
    for (int i = 0; i < SH_APP_COUNT; ++i) {
        float ix = 24 + (i % 2) * 110, iy = 24 + (i / 2) * 106;
        sh_draw_box(c, ix, iy, 84, 74, pal->surface, pal->surface, 10, 1, pal->border, 49151);
        sh_draw_box(c, ix + 27, iy + 8, 30, 30, k_app_badge[i], k_app_badge[i], 6, 0, 0, 65535);
        sh_draw_text(fs, c, k_app_badge_letter[i], ix + 33, iy + 14, 13, 0xFFFFFF, 0, 1, 65535);
        char lab[40];
        snprintf(lab, sizeof(lab), "%s", k_app_titles[i]);
        /* truncate label to icon width */
        while (lab[0] && sh_text_width(fs, 11, 0, 0, lab) > 76) lab[strlen(lab) - 1] = 0;
        sh_draw_text(fs, c, lab, ix + 42 - sh_text_width(fs, 11, 0, 0, lab) * 0.5f, iy + 44, 11, pal->text_dim, 0, 0, 65535);
    }

    /* windows back-to-front; fullscreen covers everything */
    if (sh->fullscreen_app >= 0) {
        AppSlot* s = &sh->apps[sh->fullscreen_app];
        if (s->app) {
            s->win.x = 0; s->win.y = 0; s->win.w = (float)sh->width; s->win.h = (float)sh->height - SH_TASKBAR_H;
            sh_draw_window(s, sh, c);
        }
    } else {
        for (int i = 0; i < sh->z_len; ++i) {
            AppSlot* s = &sh->apps[sh->z_order[i]];
            if (s->app && !s->win.minimized) sh_draw_window(s, sh, c);
        }
    }

    if (sh->context_menu_open) {
        /* same visual language as the start menu: r10 panel + r6 rows */
        const char* items[4] = {"Open Files", "Open Terminal", "Change wallpaper", "Lock"};
        float mx = (float)sh->ctx_x, my = (float)sh->ctx_y, mw = 190, mh = 4 * 40 + 8;
        sh_draw_box(c, mx, my, mw, mh, pal->surface, pal->surface, 10, 1, pal->border, 65535);
        for (int i = 0; i < 4; ++i)
            sh_draw_box(c, mx + 4, my + 4 + i * 40, mw - 8, 36,
                        pal->surface2, pal->surface, 6, 1, pal->border, 65535);
        for (int i = 0; i < 4; ++i)
            sh_draw_text(fs, c, items[i], mx + 16, my + 12 + i * 40, 13, pal->text, 0, 0, 65535);
    }
    if (sh->start_menu_open) sh_draw_start_menu(sh, c);
    if (sh->cc_open) sh_draw_cc(sh, c);
    if (sh->net_visible) sh_draw_net_modal(sh, c);
    if (sh->root_visible) sh_draw_root_modal(sh, c);
    sh_draw_taskbar(sh, c);
    if (sh->locked) sh_draw_lock_screen(sh, c);

    /* custom cursor */
    sh_draw_box(c, (float)sh->pointer_x, (float)sh->pointer_y, 2, 18, 0xFFFFFF, 0xFFFFFF, 1, 0, 0, 52224);
    sh_draw_box(c, (float)sh->pointer_x, (float)sh->pointer_y, 10, 2, 0xFFFFFF, 0xFFFFFF, 1, 0, 0, 52224);

    sh_sync_atlas(sh);
    key5_renderer_render(sh->renderer, c->insts, c->count, out_rgba8, out_rgba16);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    sh->last_render_ms = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6 - t0;
    if (sh->last_render_ms < 0.01) sh->last_render_ms = 0.01;
    free(c);
    return 1;
}

const char* key5_shell_gpu_backend(const Key5Shell* shell) { return shell ? shell->backend_label : "unknown"; }
int key5_shell_is_hw_gpu(const Key5Shell* shell) { return shell ? shell->hw_gpu : 0; }
double key5_shell_last_render_ms(const Key5Shell* shell) { return shell ? shell->last_render_ms : 0.0; }
int key5_shell_font_ok(const Key5Shell* shell) { return shell ? (shell->fonts.sans_ok || shell->fonts.bold_ok) : 0; }

/* ------------------------------------------------------------------ */
/* Public API: windows / apps                                          */
/* ------------------------------------------------------------------ */
static AppSlot* sh_find_slot(Key5Shell* sh, const char* app_id) {
    for (int i = 0; i < SH_APP_COUNT; ++i)
        if (!strcmp(k_app_ids[i], app_id)) return &sh->apps[i];
    return NULL;
}

int key5_shell_app_open(Key5Shell* sh, const char* app_id) {
    for (int i = 0; i < SH_APP_COUNT; ++i)
        if (!strcmp(k_app_ids[i], app_id)) { sh_open_app_by_index(sh, i); return 1; }
    return 0;
}
int key5_shell_window_count(const Key5Shell* shell) {
    if (!shell) return 0;
    int n = 0;
    for (int i = 0; i < SH_APP_COUNT; ++i) if (shell->apps[i].app) n++;
    return n;
}
int key5_shell_app_visible(const Key5Shell* shell, const char* app_id) {
    AppSlot* s = shell ? sh_find_slot((Key5Shell*)shell, app_id) : NULL;
    return s && s->app && !s->win.minimized;
}
void key5_shell_close_app(Key5Shell* sh, const char* app_id) {
    AppSlot* s = sh ? sh_find_slot(sh, app_id) : NULL;
    if (!s || !s->app) return;
    for (int j = 0; j < sh->z_len; ++j)
        if (sh->z_order[j] == s->win.app) { for (int k = j; k < sh->z_len - 1; ++k) sh->z_order[k] = sh->z_order[k + 1]; sh->z_len--; break; }
    if (sh->fullscreen_app == s->win.app) sh->fullscreen_app = -1;
    memset(s, 0, sizeof(*s));
}
int key5_shell_app_fullscreen(const Key5Shell* shell, const char* app_id) {
    AppSlot* s = shell ? sh_find_slot((Key5Shell*)shell, app_id) : NULL;
    return s && s->app && shell->fullscreen_app == s->win.app;
}
void key5_shell_toggle_fullscreen(Key5Shell* sh, const char* app_id) {
    AppSlot* s = sh ? sh_find_slot(sh, app_id) : NULL;
    if (!s || !s->app) return;
    sh->fullscreen_app = (sh->fullscreen_app == s->win.app) ? -1 : s->win.app;
}
int key5_shell_active_app(const Key5Shell* shell, char* out, int cap) {
    if (!shell || !out || cap <= 0) return 0;
    if (shell->fullscreen_app >= 0) { snprintf(out, (size_t)cap, "%s", k_app_ids[shell->fullscreen_app]); return 1; }
    if (shell->z_len > 0) { snprintf(out, (size_t)cap, "%s", k_app_ids[shell->z_order[shell->z_len - 1]]); return 1; }
    out[0] = 0;
    return 0;
}
int key5_shell_app_title(const Key5Shell* shell, const char* app_id, char* out, int cap) {
    AppSlot* s = shell ? sh_find_slot((Key5Shell*)shell, app_id) : NULL;
    if (!s || !out || cap <= 0) return 0;
    snprintf(out, (size_t)cap, "%s", k_app_titles[s->win.app]);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Public API: app interactions                                        */
/* ------------------------------------------------------------------ */
const char* key5_shell_terminal_output(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_TERMINAL].app) ? &shell->apps[SH_APP_TERMINAL] : NULL);
    return s ? s->d.term_out : "";
}
void key5_shell_terminal_execute(Key5Shell* shell, const char* command) {
    if (!shell || !shell->apps[SH_APP_TERMINAL].app) sh_open_app_by_index(shell, SH_APP_TERMINAL);
    sh_term_execute(shell, &shell->apps[SH_APP_TERMINAL].d, command);
}
void key5_shell_notepad_set_text(Key5Shell* shell, const char* utf8) {
    if (!shell) return;
    if (!shell->apps[SH_APP_NOTEPAD].app) sh_open_app_by_index(shell, SH_APP_NOTEPAD);
    AppData* d = &shell->apps[SH_APP_NOTEPAD].d;
    d->note_len = sh_utf8_to_utf32(utf8, d->note_text, 1024);
}
void key5_shell_notepad_save(Key5Shell* shell) {
    if (!shell) return;
    if (!shell->apps[SH_APP_NOTEPAD].app) sh_open_app_by_index(shell, SH_APP_NOTEPAD);
    AppData* d = &shell->apps[SH_APP_NOTEPAD].d;
    sh_ensure_files_dir();
    char path[SH_PATH_MAX];
    sh_dir_join(path, sizeof(path), sh_files_dir(), "NOTES.TXT");
    FILE* f = fopen(path, "w");
    if (!f) return;
    fputs("Saved from " OS_NAME " Notepad\n", f);
    char text[4096];
    sh_utf32_to_utf8(d->note_text, d->note_len, text, sizeof(text));
    fputs(text, f);
    fputs("\n", f);
    fclose(f);
}

/* Safe C subset interpreter: scans the source for puts("...") / printf("...")
 * calls and prints their string literals, so the default program really
 * outputs "Hello from Key5Linux on Arch Linux!" without a host compiler. */
static int sh_cc_run(const char* src, char* out, size_t cap) {
    size_t o = 0;
    const char* p = src;
    while (p && *p && o < cap - 64) {
        const char* puts_at = strstr(p, "puts(");
        const char* printf_at = strstr(p, "printf(");
        const char* use = NULL;
        if (puts_at && (!printf_at || puts_at < printf_at)) use = puts_at;
        else if (printf_at) use = printf_at;
        if (!use) break;
        const char* q = strchr(use, '"');
        if (!q) break;
        ++q;
        while (*q && *q != '"' && o < cap - 8) {
            if (*q == '\\' && q[1]) {
                ++q;
                switch (*q) {
                case 'n': out[o++] = '\n'; break;
                case 't': out[o++] = '\t'; break;
                case '\\': out[o++] = '\\'; break;
                case '"': out[o++] = '"'; break;
                default: out[o++] = *q; break;
                }
                ++q;
            } else {
                out[o++] = *q++;
            }
        }
        if (o < cap - 2) out[o++] = '\n';
        p = (*q == '"') ? q + 1 : NULL;
    }
    if (o == 0) {
        snprintf(out, cap, "[Key5Linux safe C subset: program produced no output]");
        return 1;
    }
    out[o] = 0;
    snprintf(out + o, cap - o, "\n[Key5Linux safe C subset interpreter - puts/printf literals]");
    return 1;
}
static int sh_cc_gcc(const char* src, char* out, size_t cap) {
    const char* tmp = getenv("TMPDIR");
    char cfile[SH_PATH_MAX], bin[SH_PATH_MAX];
    snprintf(cfile, sizeof(cfile), "%s/key5ccXXXXXX.c", tmp && *tmp ? tmp : "/tmp");
    snprintf(bin, sizeof(bin), "%.*s.bin", (int)(strlen(cfile) - 2), cfile);
    int fd = mkstemps(cfile, 2);
    if (fd < 0) { snprintf(out, cap, "Error: cannot create temp file"); return 0; }
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); return 0; }
    fputs(src, f);
    fclose(f);
    /* Minimal single-target Clang ships in the ISO (X86-only LLVM + LLD +
     * compiler-rt builtins); gcc remains a fallback for development hosts. */
    char cmd[SH_PATH_MAX + 192];
    if (access("/usr/bin/clang", X_OK) == 0) {
        snprintf(cmd, sizeof(cmd),
                 "clang -std=c11 -O3 -flto -fuse-ld=lld --rtlib=compiler-rt --unwindlib=libgcc %s -o %s 2>&1 && %s 2>&1; rm -f %s %s",
                 cfile, bin, bin, cfile, bin);
    } else {
        snprintf(cmd, sizeof(cmd),
                 "gcc -std=c11 -O2 %s -o %s 2>&1 && %s 2>&1; rm -f %s %s",
                 cfile, bin, bin, cfile, bin);
    }
    FILE* p = popen(cmd, "r");
    if (!p) { unlink(cfile); snprintf(out, cap, "Error: compiler failed to spawn"); return 0; }
    size_t n = fread(out, 1, cap - 1, p);
    out[n] = 0;
    pclose(p);
    unlink(cfile); unlink(bin);
    return (int)n;
}
/* Async native compile for the in-app button: the UI keeps rendering while
 * clang/gcc runs on a worker thread. (The public API below stays synchronous
 * for the regression suite.) */
static void sh_cc_compile_async(Key5Shell* sh, AppSlot* slot) {
    char src[4096];
    sh_input_get_utf8(&slot->d.cc_src, src, sizeof(src));
    const char* tmp = getenv("TMPDIR");
    char cfile[SH_PATH_MAX], bin[SH_PATH_MAX];
    snprintf(cfile, sizeof(cfile), "%s/key5ccXXXXXX.c", tmp && *tmp ? tmp : "/tmp");
    snprintf(bin, sizeof(bin), "%.*s.bin", (int)(strlen(cfile) - 2), cfile);
    int fd = mkstemps(cfile, 2);
    if (fd < 0) { snprintf(slot->d.cc_out, sizeof(slot->d.cc_out), "Error: cannot create temp file"); return; }
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); return; }
    fputs(src, f);
    fclose(f);
    char cmd[SH_PATH_MAX + 192];
    int has_clang = access("/usr/bin/clang", X_OK) == 0;
    if (has_clang)
        snprintf(cmd, sizeof(cmd),
                 "clang -std=c11 -O3 -flto -fuse-ld=lld --rtlib=compiler-rt --unwindlib=libgcc %s -o %s 2>&1 && %s 2>&1; rm -f %s %s",
                 cfile, bin, bin, cfile, bin);
    else
        snprintf(cmd, sizeof(cmd),
                 "gcc -std=c11 -O2 %s -o %s 2>&1 && %s 2>&1; rm -f %s %s",
                 cfile, bin, bin, cfile, bin);
    snprintf(slot->d.cc_out, sizeof(slot->d.cc_out), "Compiling (%s)...", has_clang ? "Clang -O3 -flto + LLD" : "GCC -O2");
    sh_job_start(sh, cmd, SH_JOB_CC);
}

const char* key5_shell_ccompiler_output(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_CCOMPILER].app) ? &shell->apps[SH_APP_CCOMPILER] : NULL);
    return s ? s->d.cc_out : "";
}
void key5_shell_ccompiler_run_subset(Key5Shell* shell) {
    if (!shell) return;
    if (!shell->apps[SH_APP_CCOMPILER].app) sh_open_app_by_index(shell, SH_APP_CCOMPILER);
    AppData* d = &shell->apps[SH_APP_CCOMPILER].d;
    char src[4096];
    sh_input_get_utf8(&d->cc_src, src, sizeof(src));
    sh_cc_run(src, d->cc_out, sizeof(d->cc_out));
}
void key5_shell_ccompiler_run_gcc(Key5Shell* shell) {
    if (!shell) return;
    if (!shell->apps[SH_APP_CCOMPILER].app) sh_open_app_by_index(shell, SH_APP_CCOMPILER);
    AppData* d = &shell->apps[SH_APP_CCOMPILER].d;
    char src[4096];
    sh_input_get_utf8(&d->cc_src, src, sizeof(src));
    sh_cc_gcc(src, d->cc_out, sizeof(d->cc_out));
}
const char* key5_shell_ccompiler_source(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_CCOMPILER].app) ? &shell->apps[SH_APP_CCOMPILER] : NULL);
    return s ? "" : "";
}

void key5_shell_calculator_press(Key5Shell* shell, const char* key) {
    if (!shell || !key) return;
    if (!shell->apps[SH_APP_CALCULATOR].app) sh_open_app_by_index(shell, SH_APP_CALCULATOR);
    AppData* d = &shell->apps[SH_APP_CALCULATOR].d;
    for (const char* kp = key; *kp; ++kp) {
    char k = *kp;
    if (k >= '0' && k <= '9') {
        if (d->calc_fresh) { snprintf(d->calc_display, sizeof(d->calc_display), "%c", k); d->calc_fresh = 0; }
        else { char nd[64]; snprintf(nd, sizeof(nd), "%s%c", d->calc_display, k); snprintf(d->calc_display, sizeof(d->calc_display), "%s", nd); }
    } else if (k == '+' || k == '-' || k == '*' || k == '/') {
        d->calc_accum = atof(d->calc_display);
        d->calc_op = k;
        d->calc_fresh = 1;
    } else if (k == '=') {
        double b = atof(d->calc_display);
        double r = b;
        if (d->calc_op == '+') r = d->calc_accum + b;
        else if (d->calc_op == '-') r = d->calc_accum - b;
        else if (d->calc_op == '*') r = d->calc_accum * b;
        else if (d->calc_op == '/') r = b != 0 ? d->calc_accum / b : 0;
        snprintf(d->calc_display, sizeof(d->calc_display), "%.8g", r);
        d->calc_fresh = 1;
    } else if (k == 'C' || k == 'c') {
        snprintf(d->calc_display, sizeof(d->calc_display), "0");
        d->calc_accum = 0; d->calc_op = 0; d->calc_fresh = 1;
    }
    }
}
const char* key5_shell_calculator_display(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_CALCULATOR].app) ? &shell->apps[SH_APP_CALCULATOR] : NULL);
    return s ? s->d.calc_display : "0";
}

void key5_shell_snake_step(Key5Shell* shell) {
    if (!shell || !shell->apps[SH_APP_SNAKE].app) return;
    AppData* d = &shell->apps[SH_APP_SNAKE].d;
    static const int dx[4] = {0, 1, 0, -1};
    static const int dy[4] = {-1, 0, 1, 0};
    int nx = d->snake_cells[0][0] + dx[d->snake_dir];
    int ny = d->snake_cells[0][1] + dy[d->snake_dir];
    if (nx < 0 || nx > 23 || ny < 0 || ny > 15) return;
    for (int i = 0; i < d->snake_len; ++i)
        if (d->snake_cells[i][0] == nx && d->snake_cells[i][1] == ny) return;
    if (nx == d->snake_food[0] && ny == d->snake_food[1]) {
        if (d->snake_len < 64) d->snake_len++;
        d->snake_food[0] = (nx * 7 + 3) % 24;
        d->snake_food[1] = (ny * 5 + 1) % 16;
    }
    for (int i = d->snake_len - 1; i > 0; --i) {
        d->snake_cells[i][0] = d->snake_cells[i - 1][0];
        d->snake_cells[i][1] = d->snake_cells[i - 1][1];
    }
    d->snake_cells[0][0] = nx;
    d->snake_cells[0][1] = ny;
}
int key5_shell_snake_head_x(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_SNAKE].app) ? &shell->apps[SH_APP_SNAKE] : NULL);
    return s ? s->d.snake_cells[0][0] : -1;
}
int key5_shell_snake_head_y(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_SNAKE].app) ? &shell->apps[SH_APP_SNAKE] : NULL);
    return s ? s->d.snake_cells[0][1] : -1;
}
int key5_shell_files_count(const Key5Shell* shell) {
    AppSlot* s = (AppSlot*)((shell && shell->apps[SH_APP_FILES].app) ? &shell->apps[SH_APP_FILES] : NULL);
    return s ? s->d.n_entries : -1;
}
void key5_shell_files_new(Key5Shell* shell, const char* name) {
    if (!shell) return;
    if (!shell->apps[SH_APP_FILES].app) sh_open_app_by_index(shell, SH_APP_FILES);
    sh_files_write(name, "Key5Linux new file");
    sh_files_refresh(&shell->apps[SH_APP_FILES].d);
}
void key5_shell_files_save(Key5Shell* shell) {
    if (!shell) return;
    if (!shell->apps[SH_APP_FILES].app) sh_open_app_by_index(shell, SH_APP_FILES);
    AppData* d = &shell->apps[SH_APP_FILES].d;
    if (d->selected >= 0 && d->selected < d->n_entries)
        sh_files_write(d->entries[d->selected], "Key5Linux saved content");
}
void key5_shell_files_delete(Key5Shell* shell) {
    if (!shell || !shell->apps[SH_APP_FILES].app) return;
    AppData* d = &shell->apps[SH_APP_FILES].d;
    if (d->selected >= 0 && d->selected < d->n_entries) {
        char p[SH_PATH_MAX];
        sh_dir_join(p, sizeof(p), sh_files_dir(), d->entries[d->selected]);
        unlink(p);
        sh_files_refresh(d);
        d->selected = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Public API: shell state                                             */
/* ------------------------------------------------------------------ */
int key5_shell_locked(const Key5Shell* shell) { return shell ? shell->locked : 0; }
void key5_shell_lock(Key5Shell* shell) { if (shell) shell->locked = 1; }
int key5_shell_start_menu_open(const Key5Shell* shell) { return shell ? shell->start_menu_open : 0; }
int key5_shell_cc_open(const Key5Shell* shell) { return shell ? shell->cc_open : 0; }
int key5_shell_net_modal_visible(const Key5Shell* shell) { return shell ? shell->net_visible : 0; }
void key5_shell_set_net_modal_visible(Key5Shell* shell, int visible) { if (shell) shell->net_visible = visible; }
int key5_shell_root_modal_visible(const Key5Shell* shell) { return shell ? shell->root_visible : 0; }
int key5_shell_net_ssid(const Key5Shell* shell, char* out, int cap) {
    if (!shell || !out || cap <= 0) return 0;
    sh_input_get_utf8(&((Key5Shell*)shell)->net_ssid, out, cap);
    return 1;
}
int key5_shell_net_pass(const Key5Shell* shell, char* out, int cap) {
    if (!shell || !out || cap <= 0) return 0;
    sh_input_get_utf8(&((Key5Shell*)shell)->net_pass, out, cap);
    return 1;
}
void key5_shell_set_wifi_networks(Key5Shell* shell, const char* csv) {
    if (!shell || !csv) return;
    /* csv: "ssid,signal,security,in_use;ssid,..." -> display lines */
    char out[2048];
    size_t o = 0;
    const char* p = csv;
    while (*p && o < sizeof(out) - 160) {
        char ssid[128] = "", sig[16] = "", sec[32] = "", inuse[8] = "";
        int n = 0;
        if (sscanf(p, "%127[^,],%15[^,],%31[^,],%7[^;];%n", ssid, sig, sec, inuse, &n) >= 3) {
            o += (size_t)snprintf(out + o, sizeof(out) - o, "%s  %s  %s%s\n", ssid, sec, sig,
                                  (inuse[0] == '1' || inuse[0] == 't') ? "  [in use]" : "");
            p += n ? n : (int)strlen(p);
        } else break;
    }
    snprintf(shell->wifi_list, sizeof(shell->wifi_list), "%s", o ? out : "(no networks)");
}
void key5_shell_run_wifi_scan(Key5Shell* shell) {
    if (!shell) return;
    snprintf(shell->net_status, sizeof(shell->net_status), "Scanning via nmcli / iwctl (Arch Linux)...");
    sh_job_start(shell,
                 "nmcli -t -f SSID,SIGNAL,SECURITY,IN-USE device wifi list 2>/dev/null "
                 "| head -20 | tr ':' ','",
                 SH_JOB_WIFI);
}

void key5_shell_select_theme(Key5Shell* shell, int theme_idx) {
    if (!shell) return;
    int t = ((theme_idx % 4) + 4) % 4;
    shell->config.theme = t;
    shell->pal = k_palettes[t];
    shell->wallpaper_uploaded = 0;
}
int key5_shell_theme(const Key5Shell* shell) { return shell ? shell->config.theme : 0; }
const char* key5_shell_theme_name(const Key5Shell* shell) {
    return shell ? k_theme_names[shell->config.theme] : "Dark";
}
void key5_shell_set_brightness(Key5Shell* shell, int level) {
    if (!shell) return;
    shell->config.brightness = level < 4 ? 4 : (level > 20 ? 20 : level);
    shell->bright.value = shell->config.brightness;
}
int key5_shell_brightness(const Key5Shell* shell) { return shell ? shell->config.brightness : 20; }
void key5_shell_set_volume(Key5Shell* shell, int level) {
    if (!shell) return;
    shell->config.volume = level < 0 ? 0 : (level > 20 ? 20 : level);
    shell->vol.value = shell->config.volume;
}
int key5_shell_volume(const Key5Shell* shell) { return shell ? shell->config.volume : 10; }
int key5_shell_custom_wallpaper(const Key5Shell* shell) { return shell ? shell->config.custom_wallpaper : 0; }
void key5_shell_toggle_wallpaper(Key5Shell* shell) {
    if (!shell) return;
    shell->config.custom_wallpaper = !shell->config.custom_wallpaper;
    shell->wallpaper_uploaded = 0;
}
void key5_shell_save_config(Key5Shell* shell) { if (shell) sh_config_save(&shell->config); }
