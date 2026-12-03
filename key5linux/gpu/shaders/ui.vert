#version 450
/* Key5GPU-64 Vulkan UI vertex shader.
 * Reads packed 88-byte Key5Instance64 descriptors from a std430 SSBO
 * (22 uints per instance, matching the C struct layout exactly) and
 * expands one instanced quad per descriptor. 64-bit RGBA16 colors are
 * carried as normalized floats (u16 / 65535.0).
 */
layout(push_constant) uniform PC {
    vec2 u_screen;
} pc;

layout(std430, set = 0, binding = 0) readonly buffer Insts {
    uint d[];
};

layout(location = 0) out vec2 v_px;
layout(location = 1) out vec2 v_uv;
layout(location = 2) flat out vec4 v_rect;
layout(location = 3) flat out vec2 v_rad_brd;
layout(location = 4) flat out vec4 v_clip;
layout(location = 5) flat out vec4 v_top;
layout(location = 6) flat out vec4 v_bot;
layout(location = 7) flat out vec4 v_brd;
layout(location = 8) flat out uvec2 v_meta;

vec4 u16pair_to_vec4(uint lo, uint hi) {
    return vec4(float(lo & 0xFFFFu), float(lo >> 16u),
                float(hi & 0xFFFFu), float(hi >> 16u)) * (1.0 / 65535.0);
}

void main() {
    uint k = gl_InstanceIndex * 22u;
    vec4 a_rect = vec4(uintBitsToFloat(d[k + 0u]), uintBitsToFloat(d[k + 1u]),
                       uintBitsToFloat(d[k + 2u]), uintBitsToFloat(d[k + 3u]));
    vec4 a_clip = vec4(uintBitsToFloat(d[k + 6u]), uintBitsToFloat(d[k + 7u]),
                       uintBitsToFloat(d[k + 8u]), uintBitsToFloat(d[k + 9u]));
    vec4 a_uv = vec4(uintBitsToFloat(d[k + 10u]), uintBitsToFloat(d[k + 11u]),
                     uintBitsToFloat(d[k + 12u]), uintBitsToFloat(d[k + 13u]));
    vec2 a_rad_brd = vec2(uintBitsToFloat(d[k + 4u]), uintBitsToFloat(d[k + 5u]));
    v_top = u16pair_to_vec4(d[k + 14u], d[k + 15u]);
    v_bot = u16pair_to_vec4(d[k + 16u], d[k + 17u]);
    v_brd = u16pair_to_vec4(d[k + 18u], d[k + 19u]);
    v_meta = uvec2(d[k + 20u], d[k + 21u]);

    vec2 corner = vec2(
        float((gl_VertexIndex == 1) || (gl_VertexIndex == 3) || (gl_VertexIndex == 4)),
        float((gl_VertexIndex == 2) || (gl_VertexIndex == 4) || (gl_VertexIndex == 5)));
    vec2 p = (a_rect.xy - 1.0) + corner * (a_rect.zw + 2.0);
    v_px = p;
    vec2 rel = (p - a_rect.xy) / max(a_rect.zw, vec2(1.0));
    v_uv = mix(a_uv.xy, a_uv.zw, rel);
    v_rect = a_rect;
    v_rad_brd = a_rad_brd;
    v_clip = a_clip;

    vec2 ndc = vec2(p.x / pc.u_screen.x * 2.0 - 1.0, 1.0 - p.y / pc.u_screen.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
