#version 450

layout(set = 0, binding = 0) uniform sampler2D u_tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 t = texture(u_tex, in_uv);
    out_color = t * in_color;
    if (out_color.a < 0.01) {
        discard;
    }
}
