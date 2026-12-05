#version 450
/* Key5GPU-64 Vulkan wallpaper fragment: straight 64-bit RGBA16 sample. */
layout(set = 0, binding = 2) uniform sampler2D u_wallpaper;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 frag_color;

void main() {
    frag_color = texture(u_wallpaper, v_uv);
}
