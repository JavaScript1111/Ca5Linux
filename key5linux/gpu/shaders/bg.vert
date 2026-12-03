#version 450
/* Key5GPU-64 Vulkan fullscreen wallpaper pass: one big triangle covering the
 * RGBA16 target, sampling the 64-bit RGBA16 wallpaper texture. */
layout(location = 0) out vec2 v_uv;

void main() {
    vec2 pos = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    /* Vulkan NDC maps y=-1 to the first framebuffer row, so v runs down the
     * texture exactly like the SIMD tile rasterizer (top-down, no GL flip). */
    v_uv = vec2(pos.x, pos.y);
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
