#version 450
/* Key5GPU-64 Vulkan resolve pass: sample the 64-bit RGBA16 frame and apply
 * Interleaved Gradient Noise dithering while converting to the RGBA8
 * scanout target (eliminates 8-bit gradient banding). */
layout(set = 0, binding = 3) uniform sampler2D u_hdr64;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 frag_color;

void main() {
    vec4 col = texture(u_hdr64, v_uv);
    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    col.rgb += vec3((ign - 0.5) / 255.0);
    frag_color = vec4(clamp(col.rgb, 0.0, 1.0), 1.0);
}
