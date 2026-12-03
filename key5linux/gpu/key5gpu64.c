/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "key5gpu64.h"

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* --- Minimal OpenGL 3.3 Core constants & dynamic function pointer types --- */
typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FALSE                0
#define GL_TRUE                 1
#define GL_TRIANGLES            0x0004
#define GL_TRIANGLE_STRIP       0x0005
#define GL_SRC_ALPHA            0x0302
#define GL_ONE_MINUS_SRC_ALPHA  0x0303
#define GL_TEXTURE_2D           0x0DE1
#define GL_UNSIGNED_BYTE        0x1401
#define GL_UNSIGNED_SHORT       0x1403
#define GL_FLOAT                0x1406
#define GL_RGBA                 0x1908
#define GL_VENDOR               0x1F00
#define GL_RENDERER             0x1F01
#define GL_NEAREST              0x2600
#define GL_LINEAR               0x2601
#define GL_TEXTURE_MAG_FILTER   0x2800
#define GL_TEXTURE_MIN_FILTER   0x2801
#define GL_TEXTURE_WRAP_S       0x2802
#define GL_TEXTURE_WRAP_T       0x2803
#define GL_CLAMP_TO_EDGE        0x812F
#define GL_RGBA8                0x8058
#define GL_RGBA16               0x805B
#define GL_RGBA16F              0x881A
#define GL_HALF_FLOAT           0x140B
#define GL_BLEND                0x0BE2
#define GL_COLOR_BUFFER_BIT     0x00004000
#define GL_TEXTURE0             0x84C0
#define GL_TEXTURE1             0x84C1
#define GL_ARRAY_BUFFER         0x8892
#define GL_STREAM_DRAW          0x88E0
#define GL_FRAGMENT_SHADER      0x8B30
#define GL_VERTEX_SHADER        0x8B31
#define GL_COMPILE_STATUS       0x8B81
#define GL_LINK_STATUS          0x8B82
#define GL_FRAMEBUFFER          0x8D40
#define GL_COLOR_ATTACHMENT0    0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_UNPACK_ALIGNMENT     0x0CF5
#define GL_PACK_ALIGNMENT       0x0D05

typedef struct {
    void* lib_gl;
    void* lib_egl;
    const unsigned char* (*GetString)(GLenum);
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*ClearColor)(float, float, float, float);
    void (*Clear)(GLbitfield);
    void (*Enable)(GLenum);
    void (*Disable)(GLenum);
    void (*BlendFunc)(GLenum, GLenum);
    void (*PixelStorei)(GLenum, GLint);
    void (*GenTextures)(GLsizei, GLuint*);
    void (*DeleteTextures)(GLsizei, const GLuint*);
    void (*BindTexture)(GLenum, GLuint);
    void (*ActiveTexture)(GLenum);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    void (*TexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*);
    void (*GenFramebuffers)(GLsizei, GLuint*);
    void (*DeleteFramebuffers)(GLsizei, const GLuint*);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (*CheckFramebufferStatus)(GLenum);
    GLuint (*CreateShader)(GLenum);
    void (*ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
    void (*CompileShader)(GLuint);
    void (*GetShaderiv)(GLuint, GLenum, GLint*);
    void (*DeleteShader)(GLuint);
    GLuint (*CreateProgram)(void);
    void (*AttachShader)(GLuint, GLuint);
    void (*LinkProgram)(GLuint);
    void (*GetProgramiv)(GLuint, GLenum, GLint*);
    void (*UseProgram)(GLuint);
    void (*DeleteProgram)(GLuint);
    GLint (*GetUniformLocation)(GLuint, const GLchar*);
    void (*Uniform1i)(GLint, GLint);
    void (*Uniform2f)(GLint, float, float);
    void (*GenVertexArrays)(GLsizei, GLuint*);
    void (*DeleteVertexArrays)(GLsizei, const GLuint*);
    void (*BindVertexArray)(GLuint);
    void (*GenBuffers)(GLsizei, GLuint*);
    void (*DeleteBuffers)(GLsizei, const GLuint*);
    void (*BindBuffer)(GLenum, GLuint);
    void (*BufferData)(GLenum, GLsizeiptr, const void*, GLenum);
    void (*EnableVertexAttribArray)(GLuint);
    void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void (*VertexAttribIPointer)(GLuint, GLint, GLenum, GLsizei, const void*);
    void (*VertexAttribDivisor)(GLuint, GLuint);
    void (*DrawArrays)(GLenum, GLint, GLsizei);
    void (*DrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
    void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
} GLFuncs;

/* --- GLSL 330 Core Shaders (64-bit GL_RGBA16F FBO + Instanced SDF Uber-Shader) --- */
static const char* k_bg_vs =
    "#version 330 core\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 pos = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    v_uv = vec2(pos.x, 1.0 - pos.y);\n"
    "    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char* k_bg_fs =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "    frag_color = texture(u_tex, v_uv);\n"
    "}\n";

static const char* k_resolve_fs =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_hdr64;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "    /* Flip Y back for OpenGL FBO texture and apply Interleaved Gradient Noise dither */\n"
    "    vec4 col = texture(u_hdr64, vec2(v_uv.x, 1.0 - v_uv.y));\n"
    "    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "    col.rgb += (ign - 0.5) / 255.0;\n"
    "    frag_color = vec4(clamp(col.rgb, 0.0, 1.0), 1.0);\n"
    "}\n";

static const char* k_ui_vs =
    "#version 330 core\n"
    "layout(location = 0) in vec4 a_rect;\n"
    "layout(location = 1) in vec2 a_rad_brd;\n"
    "layout(location = 2) in vec4 a_clip;\n"
    "layout(location = 3) in vec4 a_uv;\n"
    "layout(location = 4) in vec4 a_top;\n"
    "layout(location = 5) in vec4 a_bot;\n"
    "layout(location = 6) in vec4 a_brd;\n"
    "layout(location = 7) in uvec2 a_meta;\n"
    "uniform vec2 u_screen;\n"
    "out vec2 v_px;\n"
    "out vec2 v_uv;\n"
    "flat out vec4 v_rect;\n"
    "flat out vec2 v_rad_brd;\n"
    "flat out vec4 v_clip;\n"
    "flat out vec4 v_top;\n"
    "flat out vec4 v_bot;\n"
    "flat out vec4 v_brd;\n"
    "flat out uvec2 v_meta;\n"
    "void main() {\n"
    "    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
    "    vec2 p = (a_rect.xy - 1.0) + corner * (a_rect.zw + 2.0);\n"
    "    v_px = p;\n"
    "    vec2 rel = (p - a_rect.xy) / max(a_rect.zw, vec2(1.0));\n"
    "    v_uv = mix(a_uv.xy, a_uv.zw, rel);\n"
    "    v_rect = a_rect;\n"
    "    v_rad_brd = a_rad_brd;\n"
    "    v_clip = a_clip;\n"
    "    v_top = a_top;\n"
    "    v_bot = a_bot;\n"
    "    v_brd = a_brd;\n"
    "    v_meta = a_meta;\n"
    "    vec2 ndc = vec2(p.x / u_screen.x * 2.0 - 1.0, 1.0 - p.y / u_screen.y * 2.0);\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "}\n";

static const char* k_ui_fs =
    "#version 330 core\n"
    "in vec2 v_px;\n"
    "in vec2 v_uv;\n"
    "flat in vec4 v_rect;\n"
    "flat in vec2 v_rad_brd;\n"
    "flat in vec4 v_clip;\n"
    "flat in vec4 v_top;\n"
    "flat in vec4 v_bot;\n"
    "flat in vec4 v_brd;\n"
    "flat in uvec2 v_meta;\n"
    "uniform sampler2D u_atlas;\n"
    "out vec4 frag_color;\n"
    "float sdRoundBox(vec2 p, vec2 b, float r) {\n"
    "    vec2 q = abs(p) - b + vec2(r);\n"
    "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "}\n"
    "void main() {\n"
    "    if (v_px.x < v_clip.x || v_px.y < v_clip.y || v_px.x >= v_clip.z || v_px.y >= v_clip.w) discard;\n"
    "    uint kind = v_meta.x;\n"
    "    if (kind == 2u) {\n"
    "        if (v_px.x < v_rect.x || v_px.y < v_rect.y || v_px.x >= v_rect.x + v_rect.z || v_px.y >= v_rect.y + v_rect.w) discard;\n"
    "        vec4 tex = texture(u_atlas, v_uv);\n"
    "        if ((v_meta.y & 2u) != 0u) {\n"
    "            frag_color = vec4(tex.rgb, tex.a * v_top.a);\n"
    "        } else {\n"
    "            frag_color = vec4(v_top.rgb, tex.a * v_top.a);\n"
    "        }\n"
    "        return;\n"
    "    }\n"
    "    vec2 half_sz = v_rect.zw * 0.5;\n"
    "    vec2 center = v_rect.xy + half_sz;\n"
    "    float d;\n"
    "    if (kind == 1u) {\n"
    "        d = length(v_px - center) - min(half_sz.x, half_sz.y);\n"
    "    } else {\n"
    "        float r = min(v_rad_brd.x, min(half_sz.x, half_sz.y));\n"
    "        d = sdRoundBox(v_px - center, half_sz, r);\n"
    "    }\n"
    "    float outer_cov = clamp(0.5 - d, 0.0, 1.0);\n"
    "    if (outer_cov <= 0.0) discard;\n"
    "    float t = clamp((v_px.y - v_rect.y) / max(v_rect.w, 1.0), 0.0, 1.0);\n"
    "    vec4 fill = mix(v_top, v_bot, t);\n"
    "    float bw = v_rad_brd.y;\n"
    "    if (bw > 0.0) {\n"
    "        float inner_cov = clamp(0.5 - (d + bw), 0.0, 1.0);\n"
    "        fill = mix(v_brd, fill, inner_cov);\n"
    "    }\n"
    "    frag_color = vec4(fill.rgb, fill.a * outer_cov);\n"
    "}\n";

/* --- Tile-Based Multi-Threaded C11 SIMD 64-bit Engine structures --- */
#define TILE_SIZE        64
#define MAX_WORKERS      8
#define MAX_BINS_INITIAL 256

typedef struct {
    int* indices;
    int count;
    int cap;
} TileBin;

struct Key5Renderer64 {
    int width;
    int height;
    bool hw_gl_ready;
    char backend_desc[160];
    double last_frame_ms;

    /* Hardware OpenGL 3.3 Core state (GL_RGBA16F 64-bit FBO) */
    GLFuncs gl;
    GLuint fbo64;
    GLuint fbo_tex64;
    GLuint wp_tex64;
    GLuint atlas_tex;
    GLuint prog_bg;
    GLuint prog_ui;
    GLuint prog_resolve;
    GLuint vao_empty;
    GLuint vao_ui;
    GLuint vbo_ui;
    GLint u_ui_screen;
    GLint u_ui_atlas;
    GLint u_bg_tex;
    GLint u_res_tex;

    /* 64-bit RGBA16 Wallpaper & RGBA8 Glyph/Icon Atlas in host RAM for SIMD engine */
    uint16_t* wp_rgba16;
    int wp_w, wp_h;

    uint8_t* atlas_rgba8;
    int atlas_w, atlas_h;

    uint16_t* internal_hdr64; /* width * height * 4 uint16_t (64-bit per pixel) */

    /* Persistent worker thread pool + tile bins */
    int tiles_x;
    int tiles_y;
    int total_tiles;
    TileBin* bins;

    int num_threads;
    pthread_t workers[MAX_WORKERS];
    pthread_mutex_t mtx;
    pthread_cond_t cv_start;
    pthread_cond_t cv_done;
    bool shutdown_workers;
    uint64_t job_generation;
    int next_tile;
    int completed_workers;

    /* Current frame job pointers */
    const Key5Instance64* cur_instances;
    int cur_instance_count;
    uint8_t* cur_out_rgba8;
    uint16_t* cur_out_rgba16;
};

static double now_ms_monotonic(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* --- Dynamic OpenGL 3.3 loader --- */
typedef void* (*PFN_glXGetProcAddress)(const unsigned char*);
typedef void* (*PFN_eglGetProcAddress)(const char*);

static void* resolve_gl_sym(GLFuncs* g, PFN_glXGetProcAddress glx_gpa, PFN_eglGetProcAddress egl_gpa, const char* name) {
    void* p = NULL;
    if (g->lib_gl) p = dlsym(g->lib_gl, name);
    if (!p && glx_gpa) p = glx_gpa((const unsigned char*)name);
    if (!p && egl_gpa) p = egl_gpa(name);
    return p;
}

static GLuint compile_gl_program(GLFuncs* g, const char* vs_src, const char* fs_src) {
    GLuint vs = g->CreateShader(GL_VERTEX_SHADER);
    g->ShaderSource(vs, 1, &vs_src, NULL);
    g->CompileShader(vs);
    GLint ok = 0;
    g->GetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        g->DeleteShader(vs);
        return 0;
    }
    GLuint fs = g->CreateShader(GL_FRAGMENT_SHADER);
    g->ShaderSource(fs, 1, &fs_src, NULL);
    g->CompileShader(fs);
    g->GetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        g->DeleteShader(vs);
        g->DeleteShader(fs);
        return 0;
    }
    GLuint prog = g->CreateProgram();
    g->AttachShader(prog, vs);
    g->AttachShader(prog, fs);
    g->LinkProgram(prog);
    g->DeleteShader(vs);
    g->DeleteShader(fs);
    g->GetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        g->DeleteProgram(prog);
        return 0;
    }
    return prog;
}

static void setup_gl_fbo64(Key5Renderer64* ctx) {
    GLFuncs* g = &ctx->gl;
    if (ctx->fbo_tex64) g->DeleteTextures(1, &ctx->fbo_tex64);
    if (ctx->fbo64) g->DeleteFramebuffers(1, &ctx->fbo64);

    g->GenTextures(1, &ctx->fbo_tex64);
    g->BindTexture(GL_TEXTURE_2D, ctx->fbo_tex64);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    /* Allocate genuine 64-bit per pixel (GL_RGBA16F: 16-bit float x 4 channels) FBO texture */
    g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, ctx->width, ctx->height, 0, GL_RGBA, GL_HALF_FLOAT, NULL);

    g->GenFramebuffers(1, &ctx->fbo64);
    g->BindFramebuffer(GL_FRAMEBUFFER, ctx->fbo64);
    g->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ctx->fbo_tex64, 0);
    GLenum st = g->CheckFramebufferStatus(GL_FRAMEBUFFER);
    g->BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        ctx->hw_gl_ready = false;
    }
}

static bool try_init_hw_gl(Key5Renderer64* ctx) {
    GLFuncs* g = &ctx->gl;
    g->lib_gl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!g->lib_gl) g->lib_gl = dlopen("libOpenGL.so.0", RTLD_LAZY | RTLD_LOCAL);
    g->lib_egl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!g->lib_gl && !g->lib_egl) return false;

    PFN_glXGetProcAddress glx_gpa = g->lib_gl ? (PFN_glXGetProcAddress)dlsym(g->lib_gl, "glXGetProcAddress") : NULL;
    PFN_eglGetProcAddress egl_gpa = g->lib_egl ? (PFN_eglGetProcAddress)dlsym(g->lib_egl, "eglGetProcAddress") : NULL;

    #define LOAD_GL(field, sym) do { \
        *(void**)(&g->field) = resolve_gl_sym(g, glx_gpa, egl_gpa, sym); \
        if (!g->field) return false; \
    } while (0)

    LOAD_GL(GetString, "glGetString");
    LOAD_GL(Viewport, "glViewport");
    LOAD_GL(ClearColor, "glClearColor");
    LOAD_GL(Clear, "glClear");
    LOAD_GL(Enable, "glEnable");
    LOAD_GL(Disable, "glDisable");
    LOAD_GL(BlendFunc, "glBlendFunc");
    LOAD_GL(PixelStorei, "glPixelStorei");
    LOAD_GL(GenTextures, "glGenTextures");
    LOAD_GL(DeleteTextures, "glDeleteTextures");
    LOAD_GL(BindTexture, "glBindTexture");
    LOAD_GL(ActiveTexture, "glActiveTexture");
    LOAD_GL(TexParameteri, "glTexParameteri");
    LOAD_GL(TexImage2D, "glTexImage2D");
    LOAD_GL(TexSubImage2D, "glTexSubImage2D");
    LOAD_GL(GenFramebuffers, "glGenFramebuffers");
    LOAD_GL(DeleteFramebuffers, "glDeleteFramebuffers");
    LOAD_GL(BindFramebuffer, "glBindFramebuffer");
    LOAD_GL(FramebufferTexture2D, "glFramebufferTexture2D");
    LOAD_GL(CheckFramebufferStatus, "glCheckFramebufferStatus");
    LOAD_GL(CreateShader, "glCreateShader");
    LOAD_GL(ShaderSource, "glShaderSource");
    LOAD_GL(CompileShader, "glCompileShader");
    LOAD_GL(GetShaderiv, "glGetShaderiv");
    LOAD_GL(DeleteShader, "glDeleteShader");
    LOAD_GL(CreateProgram, "glCreateProgram");
    LOAD_GL(AttachShader, "glAttachShader");
    LOAD_GL(LinkProgram, "glLinkProgram");
    LOAD_GL(GetProgramiv, "glGetProgramiv");
    LOAD_GL(UseProgram, "glUseProgram");
    LOAD_GL(DeleteProgram, "glDeleteProgram");
    LOAD_GL(GetUniformLocation, "glGetUniformLocation");
    LOAD_GL(Uniform1i, "glUniform1i");
    LOAD_GL(Uniform2f, "glUniform2f");
    LOAD_GL(GenVertexArrays, "glGenVertexArrays");
    LOAD_GL(DeleteVertexArrays, "glDeleteVertexArrays");
    LOAD_GL(BindVertexArray, "glBindVertexArray");
    LOAD_GL(GenBuffers, "glGenBuffers");
    LOAD_GL(DeleteBuffers, "glDeleteBuffers");
    LOAD_GL(BindBuffer, "glBindBuffer");
    LOAD_GL(BufferData, "glBufferData");
    LOAD_GL(EnableVertexAttribArray, "glEnableVertexAttribArray");
    LOAD_GL(VertexAttribPointer, "glVertexAttribPointer");
    LOAD_GL(VertexAttribIPointer, "glVertexAttribIPointer");
    LOAD_GL(VertexAttribDivisor, "glVertexAttribDivisor");
    LOAD_GL(DrawArrays, "glDrawArrays");
    LOAD_GL(DrawArraysInstanced, "glDrawArraysInstanced");
    LOAD_GL(ReadPixels, "glReadPixels");
    #undef LOAD_GL

    const unsigned char* renderer_str = g->GetString(GL_RENDERER);
    if (!renderer_str) return false; /* No active GL context bound on this thread */

    ctx->prog_bg = compile_gl_program(g, k_bg_vs, k_bg_fs);
    ctx->prog_ui = compile_gl_program(g, k_ui_vs, k_ui_fs);
    ctx->prog_resolve = compile_gl_program(g, k_bg_vs, k_resolve_fs);
    if (!ctx->prog_bg || !ctx->prog_ui || !ctx->prog_resolve) return false;

    ctx->u_bg_tex = g->GetUniformLocation(ctx->prog_bg, "u_tex");
    ctx->u_res_tex = g->GetUniformLocation(ctx->prog_resolve, "u_hdr64");
    ctx->u_ui_screen = g->GetUniformLocation(ctx->prog_ui, "u_screen");
    ctx->u_ui_atlas = g->GetUniformLocation(ctx->prog_ui, "u_atlas");

    g->GenVertexArrays(1, &ctx->vao_empty);
    g->GenVertexArrays(1, &ctx->vao_ui);
    g->GenBuffers(1, &ctx->vbo_ui);
    g->BindVertexArray(ctx->vao_ui);
    g->BindBuffer(GL_ARRAY_BUFFER, ctx->vbo_ui);

    GLsizei stride = (GLsizei)sizeof(Key5Instance64);
    g->EnableVertexAttribArray(0);
    g->VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Key5Instance64, x));
    g->VertexAttribDivisor(0, 1);

    g->EnableVertexAttribArray(1);
    g->VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Key5Instance64, radius));
    g->VertexAttribDivisor(1, 1);

    g->EnableVertexAttribArray(2);
    g->VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Key5Instance64, clip_x1));
    g->VertexAttribDivisor(2, 1);

    g->EnableVertexAttribArray(3);
    g->VertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Key5Instance64, uv_x1));
    g->VertexAttribDivisor(3, 1);

    /* Normalized 16-bit unsigned integer attributes -> 64-bit color precision in shader */
    g->EnableVertexAttribArray(4);
    g->VertexAttribPointer(4, 4, GL_UNSIGNED_SHORT, GL_TRUE, stride, (const void*)offsetof(Key5Instance64, top_rgba));
    g->VertexAttribDivisor(4, 1);

    g->EnableVertexAttribArray(5);
    g->VertexAttribPointer(5, 4, GL_UNSIGNED_SHORT, GL_TRUE, stride, (const void*)offsetof(Key5Instance64, bot_rgba));
    g->VertexAttribDivisor(5, 1);

    g->EnableVertexAttribArray(6);
    g->VertexAttribPointer(6, 4, GL_UNSIGNED_SHORT, GL_TRUE, stride, (const void*)offsetof(Key5Instance64, brd_rgba));
    g->VertexAttribDivisor(6, 1);

    g->EnableVertexAttribArray(7);
    g->VertexAttribIPointer(7, 2, 0x1405 /* GL_UNSIGNED_INT */, stride, (const void*)offsetof(Key5Instance64, kind));
    g->VertexAttribDivisor(7, 1);

    g->BindVertexArray(0);
    ctx->hw_gl_ready = true;
    setup_gl_fbo64(ctx);
    if (!ctx->hw_gl_ready) return false;

    snprintf(ctx->backend_desc, sizeof(ctx->backend_desc),
             "Key5GPU-64 OpenGL 3.3 (%s) | 64-bit GL_RGBA16F", (const char*)renderer_str);
    return true;
}

/* --- Analytical SDF + 64-bit RGBA16 Tile Rasterizer --- */
static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float sd_round_box(float px, float py, float bx, float by, float r) {
    float qx = fabsf(px) - bx + r;
    float qy = fabsf(py) - by + r;
    float mx = qx > 0.0f ? qx : 0.0f;
    float my = qy > 0.0f ? qy : 0.0f;
    float outside = sqrtf(mx * mx + my * my);
    float inside = (qx > qy ? qx : qy);
    if (inside > 0.0f) inside = 0.0f;
    return inside + outside - r;
}

static void render_single_tile_64(Key5Renderer64* ctx, int tile_idx) {
    int tx = tile_idx % ctx->tiles_x;
    int ty = tile_idx / ctx->tiles_x;
    int x0 = tx * TILE_SIZE;
    int y0 = ty * TILE_SIZE;
    int x1 = x0 + TILE_SIZE;
    int y1 = y0 + TILE_SIZE;
    if (x1 > ctx->width) x1 = ctx->width;
    if (y1 > ctx->height) y1 = ctx->height;
    int tw = x1 - x0;
    int th = y1 - y0;

    /* L1-cache-resident 64-bit RGBA16 tile buffer (64 * 64 * 8 = 32 KB, 8-byte aligned!) */
    _Alignas(16) uint16_t tile64[TILE_SIZE * TILE_SIZE * 4];
    const TileBin* bin = &ctx->bins[tile_idx];

    /* TBDR Opaque Occlusion Culling: scan front-to-back to find the topmost opaque box covering this entire tile */
    int start_bi = 0;
    for (int bi = bin->count - 1; bi >= 0; --bi) {
        const Key5Instance64* inst = &ctx->cur_instances[bin->indices[bi]];
        if (inst->kind == KEY5_PRIM_BOX && inst->top_rgba[3] == 65535u && inst->bot_rgba[3] == 65535u) {
            float margin = inst->radius + inst->border_width + 1.0f;
            float ox0 = (inst->x + margin) > inst->clip_x1 ? (inst->x + margin) : inst->clip_x1;
            float oy0 = (inst->y + margin) > inst->clip_y1 ? (inst->y + margin) : inst->clip_y1;
            float ox1 = (inst->x + inst->w - margin) < inst->clip_x2 ? (inst->x + inst->w - margin) : inst->clip_x2;
            float oy1 = (inst->y + inst->h - margin) < inst->clip_y2 ? (inst->y + inst->h - margin) : inst->clip_y2;
            if (ox0 <= (float)x0 && oy0 <= (float)y0 && ox1 >= (float)x1 && oy1 >= (float)y1) {
                start_bi = bi;
                break;
            }
        }
    }

    /* 1. Initialize tile from 64-bit RGBA16 wallpaper only if not occluded by an opaque window */
    if (start_bi == 0) {
        if (ctx->wp_rgba16 && ctx->wp_w == ctx->width && ctx->wp_h == ctx->height) {
            for (int row = 0; row < th; ++row) {
                const uint16_t* src = ctx->wp_rgba16 + ((size_t)(y0 + row) * (size_t)ctx->width + (size_t)x0) * 4u;
                memcpy(&tile64[row * TILE_SIZE * 4], src, (size_t)tw * 4u * sizeof(uint16_t));
            }
        } else if (ctx->wp_rgba16 && ctx->wp_w > 0 && ctx->wp_h > 0) {
            for (int row = 0; row < th; ++row) {
                int sy = ((y0 + row) * ctx->wp_h) / ctx->height;
                for (int col = 0; col < tw; ++col) {
                    int sx = ((x0 + col) * ctx->wp_w) / ctx->width;
                    const uint16_t* src = &ctx->wp_rgba16[((size_t)sy * (size_t)ctx->wp_w + (size_t)sx) * 4u];
                    uint16_t* dst = &tile64[(row * TILE_SIZE + col) * 4];
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = 65535u;
                }
            }
        } else {
            for (int i = 0; i < TILE_SIZE * TILE_SIZE; ++i) {
                tile64[i * 4 + 0] = 0x1111u;
                tile64[i * 4 + 1] = 0x1111u;
                tile64[i * 4 + 2] = 0x1414u;
                tile64[i * 4 + 3] = 65535u;
            }
        }
    }

    /* 2. Composite non-occluded 64-bit instances over this tile */
    for (int bi = start_bi; bi < bin->count; ++bi) {
        const Key5Instance64* inst = &ctx->cur_instances[bin->indices[bi]];

        float ix0 = inst->x > inst->clip_x1 ? inst->x : inst->clip_x1;
        float iy0 = inst->y > inst->clip_y1 ? inst->y : inst->clip_y1;
        float ix1 = (inst->x + inst->w) < inst->clip_x2 ? (inst->x + inst->w) : inst->clip_x2;
        float iy1 = (inst->y + inst->h) < inst->clip_y2 ? (inst->y + inst->h) : inst->clip_y2;

        int px0 = (int)floorf(ix0);
        int py0 = (int)floorf(iy0);
        int px1 = (int)ceilf(ix1);
        int py1 = (int)ceilf(iy1);
        if (px0 < x0) px0 = x0;
        if (py0 < y0) py0 = y0;
        if (px1 > x1) px1 = x1;
        if (py1 > y1) py1 = y1;
        if (px0 >= px1 || py0 >= py1) continue;

        if (inst->kind == KEY5_PRIM_ATLAS) {
            if (!ctx->atlas_rgba8 || ctx->atlas_w <= 0 || ctx->atlas_h <= 0) continue;
            float inv_w = 1.0f / (inst->w > 0.001f ? inst->w : 1.0f);
            float inv_h = 1.0f / (inst->h > 0.001f ? inst->h : 1.0f);
            bool full_rgba = (inst->flags & 2u) != 0u;
            uint32_t tr = inst->top_rgba[0];
            uint32_t tg = inst->top_rgba[1];
            uint32_t tb = inst->top_rgba[2];
            uint32_t ta = inst->top_rgba[3];

            for (int py = py0; py < py1; ++py) {
                float v = inst->uv_y1 + ((float)py + 0.5f - inst->y) * inv_h * (inst->uv_y2 - inst->uv_y1);
                int ty_px = (int)(v * (float)ctx->atlas_h);
                if (ty_px < 0) ty_px = 0;
                if (ty_px >= ctx->atlas_h) ty_px = ctx->atlas_h - 1;

                uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
                for (int px = px0; px < px1; ++px) {
                    float u = inst->uv_x1 + ((float)px + 0.5f - inst->x) * inv_w * (inst->uv_x2 - inst->uv_x1);
                    int tx_px = (int)(u * (float)ctx->atlas_w);
                    if (tx_px < 0) tx_px = 0;
                    if (tx_px >= ctx->atlas_w) tx_px = ctx->atlas_w - 1;

                    const uint8_t* tex = &ctx->atlas_rgba8[((size_t)ty_px * (size_t)ctx->atlas_w + (size_t)tx_px) * 4u];
                    uint32_t tex_a16 = (uint32_t)tex[3] * 257u;
                    uint32_t alpha = (tex_a16 * ta + 32767u) / 65535u;
                    if (alpha == 0u) continue;

                    uint32_t sr = full_rgba ? ((uint32_t)tex[0] * 257u) : tr;
                    uint32_t sg = full_rgba ? ((uint32_t)tex[1] * 257u) : tg;
                    uint32_t sb = full_rgba ? ((uint32_t)tex[2] * 257u) : tb;

                    uint16_t* d = &row_dst[(px - x0) * 4];
                    uint32_t inv_a = 65535u - alpha;
                    d[0] = (uint16_t)((sr * alpha + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                    d[1] = (uint16_t)((sg * alpha + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                    d[2] = (uint16_t)((sb * alpha + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                }
            }
            continue;
        }

        /* Fast path: opaque/translucent axis-aligned sharp box with no radius & no border */
        if (inst->kind == KEY5_PRIM_BOX && inst->radius <= 0.01f && inst->border_width <= 0.01f) {
            float inv_h = 1.0f / (inst->h > 1.0f ? inst->h : 1.0f);
            for (int py = py0; py < py1; ++py) {
                uint32_t t16 = (uint32_t)(clampf(((float)py + 0.5f - inst->y) * inv_h, 0.0f, 1.0f) * 65535.0f);
                uint32_t it16 = 65535u - t16;
                uint32_t sr = ((uint32_t)inst->top_rgba[0] * it16 + (uint32_t)inst->bot_rgba[0] * t16 + 32767u) / 65535u;
                uint32_t sg = ((uint32_t)inst->top_rgba[1] * it16 + (uint32_t)inst->bot_rgba[1] * t16 + 32767u) / 65535u;
                uint32_t sb = ((uint32_t)inst->top_rgba[2] * it16 + (uint32_t)inst->bot_rgba[2] * t16 + 32767u) / 65535u;
                uint32_t sa = ((uint32_t)inst->top_rgba[3] * it16 + (uint32_t)inst->bot_rgba[3] * t16 + 32767u) / 65535u;
                if (sa == 0u) continue;

                uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
                if (sa == 65535u) {
                    for (int px = px0; px < px1; ++px) {
                        uint16_t* d = &row_dst[(px - x0) * 4];
                        d[0] = (uint16_t)sr;
                        d[1] = (uint16_t)sg;
                        d[2] = (uint16_t)sb;
                    }
                } else {
                    uint32_t inv_a = 65535u - sa;
                    for (int px = px0; px < px1; ++px) {
                        uint16_t* d = &row_dst[(px - x0) * 4];
                        d[0] = (uint16_t)((sr * sa + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                        d[1] = (uint16_t)((sg * sa + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                        d[2] = (uint16_t)((sb * sa + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                    }
                }
            }
            continue;
        }

        /* Analytical SDF path with packed 64-bit interior span fast-path for rounded boxes */
        float hw = inst->w * 0.5f;
        float hh = inst->h * 0.5f;
        float cx = inst->x + hw;
        float cy = inst->y + hh;
        float max_r = hw < hh ? hw : hh;
        float rad = inst->radius < max_r ? inst->radius : max_r;
        float bw = inst->border_width;
        float inv_h = 1.0f / (inst->h > 1.0f ? inst->h : 1.0f);

        int inner_x0 = px1, inner_x1 = px0;
        int inner_y0 = py1, inner_y1 = py0;
        if (inst->kind == KEY5_PRIM_BOX) {
            float inset = rad + bw + 1.0f;
            int cand_x0 = (int)ceilf(inst->x + inset);
            int cand_x1 = (int)floorf(inst->x + inst->w - inset);
            int cand_y0 = (int)ceilf(inst->y + bw + 1.0f);
            int cand_y1 = (int)floorf(inst->y + inst->h - bw - 1.0f);
            int corner_y0 = (int)ceilf(inst->y + inset);
            int corner_y1 = (int)floorf(inst->y + inst->h - inset);
            if (cand_x0 < px0) cand_x0 = px0;
            if (cand_x1 > px1) cand_x1 = px1;
            if (cand_x0 < cand_x1 && corner_y0 < corner_y1) {
                inner_x0 = cand_x0;
                inner_x1 = cand_x1;
                inner_y0 = corner_y0;
                inner_y1 = corner_y1;
            }
            (void)cand_y0;
            (void)cand_y1;
        }

        for (int py = py0; py < py1; ++py) {
            float fy = (float)py + 0.5f;
            uint32_t t16 = (uint32_t)(clampf((fy - inst->y) * inv_h, 0.0f, 1.0f) * 65535.0f);
            uint32_t it16 = 65535u - t16;
            uint32_t gr = ((uint32_t)inst->top_rgba[0] * it16 + (uint32_t)inst->bot_rgba[0] * t16 + 32767u) / 65535u;
            uint32_t gg = ((uint32_t)inst->top_rgba[1] * it16 + (uint32_t)inst->bot_rgba[1] * t16 + 32767u) / 65535u;
            uint32_t gb = ((uint32_t)inst->top_rgba[2] * it16 + (uint32_t)inst->bot_rgba[2] * t16 + 32767u) / 65535u;
            uint32_t ga = ((uint32_t)inst->top_rgba[3] * it16 + (uint32_t)inst->bot_rgba[3] * t16 + 32767u) / 65535u;

            uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
            bool in_inner_y = (py >= inner_y0 && py < inner_y1);

            for (int px = px0; px < px1; ++px) {
                if (in_inner_y && px == inner_x0 && inner_x0 < inner_x1) {
                    if (ga == 65535u) {
                        uint64_t packed64 = (uint64_t)gr | ((uint64_t)gg << 16) | ((uint64_t)gb << 32) | (65535ULL << 48);
                        uint64_t* dst64 = (uint64_t*)&row_dst[(inner_x0 - x0) * 4];
                        int span = inner_x1 - inner_x0;
                        for (int k = 0; k < span; ++k) {
                            dst64[k] = packed64;
                        }
                    } else if (ga > 0u) {
                        uint32_t inv_a = 65535u - ga;
                        for (int sx = inner_x0; sx < inner_x1; ++sx) {
                            uint16_t* d = &row_dst[(sx - x0) * 4];
                            d[0] = (uint16_t)((gr * ga + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                            d[1] = (uint16_t)((gg * ga + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                            d[2] = (uint16_t)((gb * ga + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                        }
                    }
                    px = inner_x1 - 1;
                    continue;
                }

                float fx = (float)px + 0.5f;
                float dist;
                if (inst->kind == KEY5_PRIM_CIRCLE) {
                    float dx = fx - cx;
                    float dy = fy - cy;
                    dist = sqrtf(dx * dx + dy * dy) - max_r;
                } else {
                    dist = sd_round_box(fx - cx, fy - cy, hw, hh, rad);
                }
                float outer_cov = clampf(0.5f - dist, 0.0f, 1.0f);
                if (outer_cov <= 0.0f) continue;

                uint32_t sr = gr, sg = gg, sb = gb, sa = ga;
                if (bw > 0.0f) {
                    uint32_t icov = (uint32_t)(clampf(0.5f - (dist + bw), 0.0f, 1.0f) * 65535.0f);
                    uint32_t bcov = 65535u - icov;
                    sr = (sr * icov + (uint32_t)inst->brd_rgba[0] * bcov + 32767u) / 65535u;
                    sg = (sg * icov + (uint32_t)inst->brd_rgba[1] * bcov + 32767u) / 65535u;
                    sb = (sb * icov + (uint32_t)inst->brd_rgba[2] * bcov + 32767u) / 65535u;
                    sa = (sa * icov + (uint32_t)inst->brd_rgba[3] * bcov + 32767u) / 65535u;
                }

                uint32_t cov16 = (uint32_t)(outer_cov * 65535.0f);
                uint32_t alpha = (sa * cov16 + 32767u) / 65535u;
                if (alpha == 0u) continue;

                uint16_t* d = &row_dst[(px - x0) * 4];
                if (alpha >= 65534u) {
                    d[0] = (uint16_t)sr;
                    d[1] = (uint16_t)sg;
                    d[2] = (uint16_t)sb;
                } else {
                    uint32_t inv_a = 65535u - alpha;
                    d[0] = (uint16_t)((sr * alpha + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                    d[1] = (uint16_t)((sg * alpha + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                    d[2] = (uint16_t)((sb * alpha + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                }
            }
        }
    }

    /* 3. Write out 64-bit RGBA16 buffer and IGN-dithered scanout buffer */
    if (ctx->cur_out_rgba16) {
        for (int row = 0; row < th; ++row) {
            uint16_t* dst64 = ctx->cur_out_rgba16 + ((size_t)(y0 + row) * (size_t)ctx->width + (size_t)x0) * 4u;
            memcpy(dst64, &tile64[row * TILE_SIZE * 4], (size_t)tw * 4u * sizeof(uint16_t));
        }
    }
    if (ctx->cur_out_rgba8) {
        for (int row = 0; row < th; ++row) {
            int sy = y0 + row;
            uint8_t* dst8 = ctx->cur_out_rgba8 + ((size_t)sy * (size_t)ctx->width + (size_t)x0) * 4u;
            const uint16_t* src64 = &tile64[row * TILE_SIZE * 4];
            for (int col = 0; col < tw; ++col) {
                int sx = x0 + col;
                /* Fast integer Bayer/IGN-like 8-bit dither from 16-bit color (eliminates 8-bit gradient banding!) */
                uint32_t hash = ((uint32_t)sx * 73u ^ (uint32_t)sy * 151u) & 255u;
                int32_t dither = (int32_t)hash - 128;
                int32_t r = ((int32_t)src64[col * 4 + 0] + dither);
                int32_t g = ((int32_t)src64[col * 4 + 1] + dither);
                int32_t b = ((int32_t)src64[col * 4 + 2] + dither);
                if (r < 0) r = 0; else if (r > 65535) r = 65535;
                if (g < 0) g = 0; else if (g > 65535) g = 65535;
                if (b < 0) b = 0; else if (b > 65535) b = 65535;
                dst8[col * 4 + 0] = (uint8_t)((uint32_t)r / 257u);
                dst8[col * 4 + 1] = (uint8_t)((uint32_t)g / 257u);
                dst8[col * 4 + 2] = (uint8_t)((uint32_t)b / 257u);
                dst8[col * 4 + 3] = 255u;
            }
        }
    }
}

static void* worker_thread_main(void* arg) {
    Key5Renderer64* ctx = (Key5Renderer64*)arg;
    uint64_t seen_gen = 0;
    for (;;) {
        pthread_mutex_lock(&ctx->mtx);
        while (!ctx->shutdown_workers && ctx->job_generation == seen_gen) {
            pthread_cond_wait(&ctx->cv_start, &ctx->mtx);
        }
        if (ctx->shutdown_workers) {
            pthread_mutex_unlock(&ctx->mtx);
            return NULL;
        }
        seen_gen = ctx->job_generation;
        pthread_mutex_unlock(&ctx->mtx);

        for (;;) {
            int tile = __sync_fetch_and_add(&ctx->next_tile, 1);
            if (tile >= ctx->total_tiles) break;
            render_single_tile_64(ctx, tile);
        }

        pthread_mutex_lock(&ctx->mtx);
        ctx->completed_workers++;
        if (ctx->completed_workers >= ctx->num_threads) {
            pthread_cond_signal(&ctx->cv_done);
        }
        pthread_mutex_unlock(&ctx->mtx);
    }
}

static void alloc_tile_bins(Key5Renderer64* ctx) {
    ctx->tiles_x = (ctx->width + TILE_SIZE - 1) / TILE_SIZE;
    ctx->tiles_y = (ctx->height + TILE_SIZE - 1) / TILE_SIZE;
    ctx->total_tiles = ctx->tiles_x * ctx->tiles_y;
    ctx->bins = (TileBin*)calloc((size_t)ctx->total_tiles, sizeof(TileBin));
    for (int i = 0; i < ctx->total_tiles; ++i) {
        ctx->bins[i].cap = MAX_BINS_INITIAL;
        ctx->bins[i].indices = (int*)malloc(sizeof(int) * (size_t)ctx->bins[i].cap);
    }
}

static void free_tile_bins(Key5Renderer64* ctx) {
    if (!ctx->bins) return;
    for (int i = 0; i < ctx->total_tiles; ++i) {
        free(ctx->bins[i].indices);
    }
    free(ctx->bins);
    ctx->bins = NULL;
}

Key5Renderer64* key5_renderer_create(int width, int height, int try_hw_gl) {
    Key5Renderer64* ctx = (Key5Renderer64*)calloc(1, sizeof(Key5Renderer64));
    if (!ctx) return NULL;
    ctx->width = width > 0 ? width : 1280;
    ctx->height = height > 0 ? height : 720;

    if (try_hw_gl) {
        try_init_hw_gl(ctx);
    }

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    ctx->num_threads = (ncpu > 1) ? ((ncpu > MAX_WORKERS) ? MAX_WORKERS : (int)ncpu) : 2;

    alloc_tile_bins(ctx);
    pthread_mutex_init(&ctx->mtx, NULL);
    pthread_cond_init(&ctx->cv_start, NULL);
    pthread_cond_init(&ctx->cv_done, NULL);

    for (int i = 0; i < ctx->num_threads; ++i) {
        pthread_create(&ctx->workers[i], NULL, worker_thread_main, ctx);
    }

    if (!ctx->hw_gl_ready) {
        snprintf(ctx->backend_desc, sizeof(ctx->backend_desc),
                 "Key5GPU-64 SIMD Tile Engine (%d threads) | 64-bit RGBA16", ctx->num_threads);
    }
    return ctx;
}

void key5_renderer_destroy(Key5Renderer64* ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mtx);
    ctx->shutdown_workers = true;
    pthread_cond_broadcast(&ctx->cv_start);
    pthread_mutex_unlock(&ctx->mtx);
    for (int i = 0; i < ctx->num_threads; ++i) {
        pthread_join(ctx->workers[i], NULL);
    }
    pthread_mutex_destroy(&ctx->mtx);
    pthread_cond_destroy(&ctx->cv_start);
    pthread_cond_destroy(&ctx->cv_done);
    free_tile_bins(ctx);

    if (ctx->hw_gl_ready) {
        GLFuncs* g = &ctx->gl;
        if (ctx->fbo_tex64) g->DeleteTextures(1, &ctx->fbo_tex64);
        if (ctx->wp_tex64) g->DeleteTextures(1, &ctx->wp_tex64);
        if (ctx->atlas_tex) g->DeleteTextures(1, &ctx->atlas_tex);
        if (ctx->fbo64) g->DeleteFramebuffers(1, &ctx->fbo64);
        if (ctx->vbo_ui) g->DeleteBuffers(1, &ctx->vbo_ui);
        if (ctx->vao_ui) g->DeleteVertexArrays(1, &ctx->vao_ui);
        if (ctx->vao_empty) g->DeleteVertexArrays(1, &ctx->vao_empty);
        if (ctx->prog_bg) g->DeleteProgram(ctx->prog_bg);
        if (ctx->prog_ui) g->DeleteProgram(ctx->prog_ui);
        if (ctx->prog_resolve) g->DeleteProgram(ctx->prog_resolve);
    }
    if (ctx->gl.lib_gl) dlclose(ctx->gl.lib_gl);
    if (ctx->gl.lib_egl) dlclose(ctx->gl.lib_egl);
    free(ctx->wp_rgba16);
    free(ctx->atlas_rgba8);
    free(ctx->internal_hdr64);
    free(ctx);
}

void key5_renderer_resize(Key5Renderer64* ctx, int width, int height) {
    if (!ctx || width <= 0 || height <= 0) return;
    if (width == ctx->width && height == ctx->height) return;
    free_tile_bins(ctx);
    ctx->width = width;
    ctx->height = height;
    alloc_tile_bins(ctx);
    if (ctx->hw_gl_ready) {
        setup_gl_fbo64(ctx);
    }
}

int key5_renderer_is_hw_gpu(const Key5Renderer64* ctx) {
    return (ctx && ctx->hw_gl_ready) ? 1 : 0;
}

const char* key5_renderer_backend_name(const Key5Renderer64* ctx) {
    return ctx ? ctx->backend_desc : "uninitialized";
}

double key5_renderer_last_frame_ms(const Key5Renderer64* ctx) {
    return ctx ? ctx->last_frame_ms : 0.0;
}

void key5_renderer_set_wallpaper64(
    Key5Renderer64* ctx,
    const uint16_t* rgba16_pixels,
    int width,
    int height
) {
    if (!ctx || !rgba16_pixels || width <= 0 || height <= 0) return;
    size_t bytes = (size_t)width * (size_t)height * 4u * sizeof(uint16_t);
    uint16_t* copy = (uint16_t*)malloc(bytes);
    if (!copy) return;
    memcpy(copy, rgba16_pixels, bytes);
    free(ctx->wp_rgba16);
    ctx->wp_rgba16 = copy;
    ctx->wp_w = width;
    ctx->wp_h = height;

    if (ctx->hw_gl_ready) {
        GLFuncs* g = &ctx->gl;
        if (!ctx->wp_tex64) g->GenTextures(1, &ctx->wp_tex64);
        g->BindTexture(GL_TEXTURE_2D, ctx->wp_tex64);
        g->PixelStorei(GL_UNPACK_ALIGNMENT, 2);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16, width, height, 0, GL_RGBA, GL_UNSIGNED_SHORT, rgba16_pixels);
    }
}

void key5_renderer_update_atlas(
    Key5Renderer64* ctx,
    const uint8_t* rgba8_pixels,
    int width,
    int height,
    int dirty_y,
    int dirty_h
) {
    if (!ctx || !rgba8_pixels || width <= 0 || height <= 0) return;
    size_t total = (size_t)width * (size_t)height * 4u;
    bool realloc_tex = (!ctx->atlas_rgba8 || ctx->atlas_w != width || ctx->atlas_h != height);
    if (realloc_tex) {
        uint8_t* buf = (uint8_t*)malloc(total);
        if (!buf) return;
        memcpy(buf, rgba8_pixels, total);
        free(ctx->atlas_rgba8);
        ctx->atlas_rgba8 = buf;
        ctx->atlas_w = width;
        ctx->atlas_h = height;
    } else if (dirty_h > 0 && dirty_y >= 0 && dirty_y + dirty_h <= height) {
        size_t row_bytes = (size_t)width * 4u;
        size_t off = (size_t)dirty_y * row_bytes;
        memcpy(ctx->atlas_rgba8 + off, rgba8_pixels + off, (size_t)dirty_h * row_bytes);
    }

    if (ctx->hw_gl_ready) {
        GLFuncs* g = &ctx->gl;
        if (!ctx->atlas_tex) g->GenTextures(1, &ctx->atlas_tex);
        g->BindTexture(GL_TEXTURE_2D, ctx->atlas_tex);
        g->PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (realloc_tex) {
            g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba8_pixels);
        } else if (dirty_h > 0) {
            const uint8_t* sub = rgba8_pixels + (size_t)dirty_y * (size_t)width * 4u;
            g->TexSubImage2D(GL_TEXTURE_2D, 0, 0, dirty_y, width, dirty_h, GL_RGBA, GL_UNSIGNED_BYTE, sub);
        }
    }
}

void key5_renderer_render(
    Key5Renderer64* ctx,
    const Key5Instance64* instances,
    int instance_count,
    uint8_t* out_scanout_rgba8,
    uint16_t* out_hdr_rgba16
) {
    if (!ctx) return;
    double t0 = now_ms_monotonic();

    if (ctx->hw_gl_ready) {
        GLFuncs* g = &ctx->gl;
        /* Pass 1: Render 64-bit wallpaper + 1-call instanced SDF UI into GL_RGBA16F FBO */
        g->BindFramebuffer(GL_FRAMEBUFFER, ctx->fbo64);
        g->Viewport(0, 0, ctx->width, ctx->height);
        g->Disable(GL_BLEND);
        g->ClearColor(0.066f, 0.066f, 0.078f, 1.0f);
        g->Clear(GL_COLOR_BUFFER_BIT);

        if (ctx->wp_tex64) {
            g->UseProgram(ctx->prog_bg);
            g->ActiveTexture(GL_TEXTURE0);
            g->BindTexture(GL_TEXTURE_2D, ctx->wp_tex64);
            g->Uniform1i(ctx->u_bg_tex, 0);
            g->BindVertexArray(ctx->vao_empty);
            g->DrawArrays(GL_TRIANGLES, 0, 3);
        }

        if (instances && instance_count > 0) {
            g->Enable(GL_BLEND);
            g->BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            g->UseProgram(ctx->prog_ui);
            g->Uniform2f(ctx->u_ui_screen, (float)ctx->width, (float)ctx->height);
            g->ActiveTexture(GL_TEXTURE0);
            g->BindTexture(GL_TEXTURE_2D, ctx->atlas_tex);
            g->Uniform1i(ctx->u_ui_atlas, 0);
            g->BindVertexArray(ctx->vao_ui);
            g->BindBuffer(GL_ARRAY_BUFFER, ctx->vbo_ui);
            g->BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)instance_count * sizeof(Key5Instance64)), instances, GL_STREAM_DRAW);
            g->DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, instance_count);
        }

        if (out_hdr_rgba16) {
            g->PixelStorei(GL_PACK_ALIGNMENT, 2);
            g->ReadPixels(0, 0, ctx->width, ctx->height, GL_RGBA, GL_UNSIGNED_SHORT, out_hdr_rgba16);
        }

        /* Pass 2: Resolve 64-bit GL_RGBA16F FBO -> display swapchain with IGN dithering */
        g->BindFramebuffer(GL_FRAMEBUFFER, 0);
        g->Viewport(0, 0, ctx->width, ctx->height);
        g->Disable(GL_BLEND);
        g->UseProgram(ctx->prog_resolve);
        g->ActiveTexture(GL_TEXTURE0);
        g->BindTexture(GL_TEXTURE_2D, ctx->fbo_tex64);
        g->Uniform1i(ctx->u_res_tex, 0);
        g->BindVertexArray(ctx->vao_empty);
        g->DrawArrays(GL_TRIANGLES, 0, 3);

        if (out_scanout_rgba8) {
            g->PixelStorei(GL_PACK_ALIGNMENT, 1);
            g->ReadPixels(0, 0, ctx->width, ctx->height, GL_RGBA, GL_UNSIGNED_BYTE, out_scanout_rgba8);
        }
        ctx->last_frame_ms = now_ms_monotonic() - t0;
        return;
    }

    /* Multi-threaded C11 SIMD 64-bit Tile-Based Rasterizer */
    for (int t = 0; t < ctx->total_tiles; ++t) {
        ctx->bins[t].count = 0;
    }
    for (int i = 0; i < instance_count; ++i) {
        const Key5Instance64* inst = &instances[i];
        float x0 = inst->x > inst->clip_x1 ? inst->x : inst->clip_x1;
        float y0 = inst->y > inst->clip_y1 ? inst->y : inst->clip_y1;
        float x1 = (inst->x + inst->w) < inst->clip_x2 ? (inst->x + inst->w) : inst->clip_x2;
        float y1 = (inst->y + inst->h) < inst->clip_y2 ? (inst->y + inst->h) : inst->clip_y2;
        if (x0 >= x1 || y0 >= y1) continue;

        int tx0 = (int)floorf(x0) / TILE_SIZE;
        int ty0 = (int)floorf(y0) / TILE_SIZE;
        int tx1 = ((int)ceilf(x1) - 1) / TILE_SIZE;
        int ty1 = ((int)ceilf(y1) - 1) / TILE_SIZE;
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 >= ctx->tiles_x) tx1 = ctx->tiles_x - 1;
        if (ty1 >= ctx->tiles_y) ty1 = ctx->tiles_y - 1;

        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                TileBin* b = &ctx->bins[ty * ctx->tiles_x + tx];
                if (b->count >= b->cap) {
                    b->cap *= 2;
                    b->indices = (int*)realloc(b->indices, sizeof(int) * (size_t)b->cap);
                }
                b->indices[b->count++] = i;
            }
        }
    }

    pthread_mutex_lock(&ctx->mtx);
    ctx->cur_instances = instances;
    ctx->cur_instance_count = instance_count;
    ctx->cur_out_rgba8 = out_scanout_rgba8;
    ctx->cur_out_rgba16 = out_hdr_rgba16;
    ctx->next_tile = 0;
    ctx->completed_workers = 0;
    ctx->job_generation++;
    pthread_cond_broadcast(&ctx->cv_start);
    while (ctx->completed_workers < ctx->num_threads) {
        pthread_cond_wait(&ctx->cv_done, &ctx->mtx);
    }
    pthread_mutex_unlock(&ctx->mtx);

    ctx->last_frame_ms = now_ms_monotonic() - t0;
}
