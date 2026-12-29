#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_shade_bright;  // x = lighting shade (0..1), y = surface tag (0=lit, 0.25=water, 0.5=sky, 1.0=emissive)

layout(push_constant) uniform PushConstants {
    mat4 view_proj;
    vec4 eye_pos_fog_end;    // xyz = camera world pos (m), w = fog end (m)
    vec4 fog_color_start;    // rgb = fog color, w = fog start (m)
    vec4 flags;              // x = alpha cutoff, y = city brightness, z = time_sec, w = pass_kind (0=wall, 1=floor/sky, 2=sprite)
} pc;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec3 out_world_pos;
layout(location = 2) out vec2 out_shade_bright;

void main() {
    out_uv = in_uv;
    out_world_pos = in_pos;
    out_shade_bright = in_shade_bright;
    gl_Position = pc.view_proj * vec4(in_pos, 1.0);
}
