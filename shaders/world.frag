#version 450

layout(set = 0, binding = 0) uniform sampler2D u_atlas;

layout(push_constant) uniform PushConstants {
    mat4 view_proj;
    vec4 eye_pos_fog_end;    // xyz = camera world pos (m), w = fog end (m)
    vec4 fog_color_start;    // rgb = fog color, w = fog start (m)
    vec4 flags;              // x = alpha cutoff, y = city brightness
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec3 in_world_pos;
layout(location = 2) in vec2 in_shade_bright;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 tex = texture(u_atlas, in_uv);
    if (pc.flags.x > 0.0 && tex.a < pc.flags.x) {
        discard;
    }

    float dist = length(in_world_pos - pc.eye_pos_fog_end.xyz);
    float fog_start = pc.fog_color_start.w;
    float fog_end = pc.eye_pos_fog_end.w;
    float fog_t = clamp((dist - fog_start) / max(0.001, fog_end - fog_start), 0.0, 1.0);
    // Preserve bright light sources (e.g. potflames) through distance fade.
    fog_t *= (1.0 - clamp(in_shade_bright.y, 0.0, 1.0));

    vec3 lit = tex.rgb * in_shade_bright.x * pc.flags.y;
    vec3 final_rgb = mix(lit, pc.fog_color_start.rgb, fog_t);
    out_color = vec4(final_rgb, tex.a);
}
