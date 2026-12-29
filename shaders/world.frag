#version 450

layout(set = 0, binding = 0) uniform sampler2D u_atlas;

struct PointLight {
    vec4 pos_radius;   // xyz = world pos (m), w = radius (m)
    vec4 color_int;    // rgb = color, w = intensity
};

layout(std140, set = 0, binding = 1) uniform LightingUbo {
    vec4 style_params;     // x = style (0=Enhanced, 1=Classic1995, 2=Retro3DO), y = dynamic_lighting (0/1), z = light_count, w = shadow_count
    vec4 ambient_mood;     // rgb = arena/city ambient mood tint, w = mood strength (0..1)
    vec4 spot_pos_range;   // xyz = flashlight pos (m), w = range (m) (0 = disabled)
    vec4 spot_dir_cos;     // xyz = flashlight dir (normalized), w = outer cone cos
    vec4 spot_color_inner; // rgb = flashlight color, w = inner cone cos
    PointLight lights[16];
    vec4 shadows[24];      // xyz = caster world pos (m), w = shadow radius (m)
} u_light;

layout(push_constant) uniform PushConstants {
    mat4 view_proj;
    vec4 eye_pos_fog_end;    // xyz = camera world pos (m), w = fog end (m)
    vec4 fog_color_start;    // rgb = fog color, w = fog start (m)
    vec4 flags;              // x = alpha cutoff, y = city brightness, z = time_sec, w = pass_kind (0=wall, 1=floor/sky, 2=sprite)
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec3 in_world_pos;
layout(location = 2) in vec2 in_shade_bright;

layout(location = 0) out vec4 out_color;

// Authentic 4x4 Bayer ordered dither matrix for 3DO 15-bit RGB555 Retro mode
float bayer4x4(ivec2 p) {
    int x = p.x & 3;
    int y = p.y & 3;
    int idx = (y << 2) | x;
    const float m[16] = float[16](
         0.0/16.0,  8.0/16.0,  2.0/16.0, 10.0/16.0,
        12.0/16.0,  4.0/16.0, 14.0/16.0,  6.0/16.0,
         3.0/16.0, 11.0/16.0,  1.0/16.0,  9.0/16.0,
        15.0/16.0,  7.0/16.0, 13.0/16.0,  5.0/16.0
    );
    return m[idx] - 0.5;
}

void main() {
    bool is_relief_25d = (pc.flags.w > 2.5);
    vec2 sample_uv = in_uv;

    // Method 2: 2.5D Depth-Displaced + Normal-Mapped Relief Sprite (analytical silhouette-pillow + luminance relief)
    vec3 relief_normal = vec3(0.0, 0.0, 1.0);
    if (is_relief_25d) {
        vec2 texel = 1.0 / vec2(textureSize(u_atlas, 0));
        vec4 c0 = texture(u_atlas, in_uv);
        if (pc.flags.x > 0.0 && c0.a < pc.flags.x) {
            discard;
        }
        // Sample 4-neighbor alpha & luminance to build a rounded 2.5D pillow + muscle-bump normal
        vec4 cL = texture(u_atlas, in_uv - vec2(texel.x * 2.0, 0.0));
        vec4 cR = texture(u_atlas, in_uv + vec2(texel.x * 2.0, 0.0));
        vec4 cU = texture(u_atlas, in_uv - vec2(0.0, texel.y * 2.0));
        vec4 cD = texture(u_atlas, in_uv + vec2(0.0, texel.y * 2.0));
        vec4 cL2 = texture(u_atlas, in_uv - vec2(texel.x * 5.0, 0.0));
        vec4 cR2 = texture(u_atlas, in_uv + vec2(texel.x * 5.0, 0.0));
        vec4 cU2 = texture(u_atlas, in_uv - vec2(0.0, texel.y * 5.0));
        vec4 cD2 = texture(u_atlas, in_uv + vec2(0.0, texel.y * 5.0));

        float h0 = (dot(c0.rgb, vec3(0.299, 0.587, 0.114)) * 0.55 + 0.45) * c0.a;
        float hL = (dot(cL.rgb, vec3(0.299, 0.587, 0.114)) * 0.55 + 0.45) * cL.a;
        float hR = (dot(cR.rgb, vec3(0.299, 0.587, 0.114)) * 0.55 + 0.45) * cR.a;
        float hU = (dot(cU.rgb, vec3(0.299, 0.587, 0.114)) * 0.55 + 0.45) * cU.a;
        float hD = (dot(cD.rgb, vec3(0.299, 0.587, 0.114)) * 0.55 + 0.45) * cD.a;

        // Broad silhouette pillow gradient + fine luminance bump gradient
        float gx = (hR - hL) * 2.2 + (cR2.a - cL2.a) * 1.4;
        float gy = (hD - hU) * 2.2 + (cD2.a - cU2.a) * 1.4;
        relief_normal = normalize(vec3(-gx, gy, 1.0));

        // Subtle view-angle stereo parallax UV shift inside opaque interior
        vec3 vdir = normalize(pc.eye_pos_fog_end.xyz - in_world_pos);
        float interior = cL.a * cR.a * cU.a * cD.a;
        vec2 pshift = vec2(vdir.x * 0.00055, -vdir.y * 0.00045) * (h0 * interior);
        vec4 shifted = texture(u_atlas, in_uv + pshift);
        if (shifted.a >= pc.flags.x) {
            sample_uv = in_uv + pshift;
        }
    }

    vec4 tex = texture(u_atlas, sample_uv);
    if (pc.flags.x > 0.0 && tex.a < pc.flags.x) {
        discard;
    }

    float style_mode = u_light.style_params.x;
    bool is_enhanced = (style_mode < 0.5);
    bool is_retro_3do = (style_mode > 1.5);

    float tag = in_shade_bright.y;
    bool is_water = (tag > 0.15 && tag < 0.35);
    bool is_sky = (tag > 0.40 && tag < 0.65);
    bool is_emissive = (tag > 0.75);

    float dist = length(in_world_pos - pc.eye_pos_fog_end.xyz);
    float fog_start = pc.fog_color_start.w;
    float fog_end = pc.eye_pos_fog_end.w;
    float fog_t = clamp((dist - fog_start) / max(0.001, fog_end - fog_start), 0.0, 1.0);
    if (is_emissive || is_sky) {
        fog_t = 0.0;
    }

    vec3 final_rgb;
    if (!is_enhanced) {
        // Authentic 1995 flat shading & linear distance fog
        vec3 lit = tex.rgb * in_shade_bright.x * pc.flags.y;
        final_rgb = mix(lit, pc.fog_color_start.rgb, fog_t);
        if (is_retro_3do) {
            // Ordered 4x4 Bayer dither + 3DO 15-bit RGB555 quantization
            float d = bayer4x4(ivec2(gl_FragCoord.xy)) / 31.0;
            final_rgb = floor(clamp(final_rgb + d, 0.0, 1.0) * 31.0 + 0.5) / 31.0;
        }
    } else if (is_sky) {
        // Cyberpunk gradient sky dome blended with scrolling retail clouds
        float elev = clamp((in_world_pos.y - 3.5) / 14.0, 0.0, 1.0);
        vec3 horizon_col = mix(vec3(0.06, 0.14, 0.28), u_light.ambient_mood.rgb * 0.42, 0.45);
        vec3 zenith_col = vec3(0.015, 0.012, 0.055);
        vec3 sky_grad = mix(horizon_col, zenith_col, pow(elev, 0.75));
        vec3 cloud_lit = tex.rgb * in_shade_bright.x * max(0.45, pc.flags.y);
        final_rgb = mix(sky_grad, cloud_lit + sky_grad * 0.45, 0.68);
    } else {
        vec3 mood_tint = mix(vec3(1.0), u_light.ambient_mood.rgb, clamp(u_light.ambient_mood.w, 0.0, 1.0));
        float base_shade = in_shade_bright.x * pc.flags.y;

        // Ground contact AO where city walls meet the street (y = 0)
        float ao = 1.0;
        if (u_light.style_params.y > 0.5 && pc.flags.w < 0.5 && !is_emissive) {
            ao = mix(0.68, 1.0, smoothstep(0.0, 0.95, in_world_pos.y));
        }

        // Soft circular contact blob shadows under rithms & props on floor tiles
        float shadow = 1.0;
        if (u_light.style_params.y > 0.5 && pc.flags.w > 0.5 && pc.flags.w < 1.5 && in_world_pos.y < 0.15) {
            int scount = int(u_light.style_params.w + 0.5);
            for (int i = 0; i < 24; ++i) {
                if (i >= scount) break;
                vec4 sh = u_light.shadows[i];
                float sd = length(in_world_pos.xz - sh.xz);
                if (sd < sh.w) {
                    float s_fac = 1.0 - smoothstep(sh.w * 0.22, sh.w, sd);
                    shadow *= (1.0 - 0.52 * s_fac);
                }
            }
        }

        vec3 accum_light = vec3(base_shade * ao * shadow) * mood_tint;

        // Dynamic real-time point lights (projectiles, explosions, potflames, torches, pickups, muzzle flash, boss aura)
        if (u_light.style_params.y > 0.5 && !is_emissive) {
            int lcount = int(u_light.style_params.z + 0.5);
            for (int i = 0; i < 16; ++i) {
                if (i >= lcount) break;
                vec4 pr = u_light.lights[i].pos_radius;
                vec4 ci = u_light.lights[i].color_int;
                float d = length(in_world_pos - pr.xyz);
                if (d < pr.w) {
                    float att = 1.0 - (d / pr.w);
                    att = att * att;
                    accum_light += ci.rgb * (ci.w * att);
                }
            }

            // VR wrist / weapon flashlight spotlight cone
            if (u_light.spot_pos_range.w > 0.01) {
                vec3 to_frag = in_world_pos - u_light.spot_pos_range.xyz;
                float sd = length(to_frag);
                if (sd < u_light.spot_pos_range.w && sd > 0.001) {
                    vec3 ldir = to_frag / sd;
                    float cos_ang = dot(ldir, u_light.spot_dir_cos.xyz);
                    float cone = smoothstep(u_light.spot_dir_cos.w, u_light.spot_color_inner.w, cos_ang);
                    float ratt = 1.0 - (sd / u_light.spot_pos_range.w);
                    accum_light += u_light.spot_color_inner.rgb * (cone * ratt * ratt * 1.15);
                }
            }
        }

        vec3 lit = tex.rgb * accum_light;

        // Method 2: 2.5D Depth-Relief normal-mapped key/rim lighting & subtle specular sheen
        if (is_relief_25d && !is_emissive) {
            vec3 key_dir = normalize(vec3(0.45, 0.55, 0.70));
            float ndl = clamp(dot(relief_normal, key_dir), 0.0, 1.0);
            float rim = pow(1.0 - clamp(relief_normal.z, 0.0, 1.0), 2.0);
            float spec = pow(clamp(dot(relief_normal, normalize(key_dir + vec3(0.0, 0.0, 1.0))), 0.0, 1.0), 14.0);
            lit = lit * (0.68 + 0.58 * ndl) + tex.rgb * vec3(0.18, 0.48, 0.65) * (rim * 0.55) + vec3(0.22) * spec;
        }

        // Lake water specular shimmer & cyber-horizon reflection
        if (is_water) {
            float t = pc.flags.z;
            float w1 = sin(in_world_pos.x * 2.1 + t * 2.8) * cos(in_world_pos.z * 2.3 - t * 2.1);
            float w2 = sin((in_world_pos.x - in_world_pos.z) * 3.4 + t * 3.9);
            float spec = pow(clamp(0.5 + 0.35 * w1 + 0.25 * w2, 0.0, 1.0), 5.0);
            vec3 view_dir = normalize(pc.eye_pos_fog_end.xyz - in_world_pos);
            float fresnel = pow(1.0 - clamp(abs(view_dir.y), 0.0, 1.0), 3.0);
            lit += vec3(0.12, 0.48, 0.72) * (spec * 0.42 + fresnel * 0.22);
        }

        // Soft highlight roll-off to keep saturated neon lights clean without clipping
        lit = lit / (vec3(1.0) + max(lit - vec3(0.90), vec3(0.0)) * 0.45);

        vec3 enhanced_fog = mix(pc.fog_color_start.rgb, u_light.ambient_mood.rgb * 0.10, 0.35);
        final_rgb = mix(lit, enhanced_fog, fog_t);
    }

    out_color = vec4(final_rgb, tex.a);
}
