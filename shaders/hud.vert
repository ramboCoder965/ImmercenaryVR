#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(push_constant) uniform HudPush {
    mat4 mvp;
} pc;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;

void main() {
    out_uv = in_uv;
    out_color = in_color;
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
}
