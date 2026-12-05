#version 450
/* Key5GPU-64 Vulkan UI fragment shader: anti-aliased SDF rounded box /
 * circle / atlas-glyph rendering with 64-bit vertical gradients, borders
 * and clip rects, blended over the RGBA16 wallpaper pass. */
layout(set = 0, binding = 1) uniform sampler2D u_atlas;

layout(location = 0) in vec2 v_px;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in vec4 v_rect;
layout(location = 3) flat in vec2 v_rad_brd;
layout(location = 4) flat in vec4 v_clip;
layout(location = 5) flat in vec4 v_top;
layout(location = 6) flat in vec4 v_bot;
layout(location = 7) flat in vec4 v_brd;
layout(location = 8) flat in uvec2 v_meta;

layout(location = 0) out vec4 frag_color;

float sd_round_box(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

void main() {
    if (v_px.x < v_clip.x || v_px.y < v_clip.y || v_px.x >= v_clip.z || v_px.y >= v_clip.w) discard;
    uint kind = v_meta.x;
    if (kind == 2u) {
        if (v_px.x < v_rect.x || v_px.y < v_rect.y || v_px.x >= v_rect.x + v_rect.z || v_px.y >= v_rect.y + v_rect.w) discard;
        vec4 tex = texture(u_atlas, v_uv);
        if ((v_meta.y & 2u) != 0u) {
            frag_color = vec4(tex.rgb, tex.a * v_top.a);
        } else {
            frag_color = vec4(v_top.rgb, tex.a * v_top.a);
        }
        return;
    }
    vec2 half_sz = v_rect.zw * 0.5;
    vec2 center = v_rect.xy + half_sz;
    float d;
    if (kind == 1u) {
        d = length(v_px - center) - min(half_sz.x, half_sz.y);
    } else {
        float r = min(v_rad_brd.x, min(half_sz.x, half_sz.y));
        d = sd_round_box(v_px - center, half_sz, r);
    }
    float outer_cov = clamp(0.5 - d, 0.0, 1.0);
    if (outer_cov <= 0.0) discard;
    float t = clamp((v_px.y - v_rect.y) / max(v_rect.w, 1.0), 0.0, 1.0);
    vec4 fill = mix(v_top, v_bot, t);
    float bw = v_rad_brd.y;
    if (bw > 0.0) {
        float inner_cov = clamp(0.5 - (d + bw), 0.0, 1.0);
        fill = mix(v_brd, fill, inner_cov);
    }
    frag_color = vec4(fill.rgb, fill.a * outer_cov);
}
