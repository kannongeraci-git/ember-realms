#version 410 core
// Particles (fragment): procedural shapes, so no textures are needed.
//   0 soft  - a round gaussian blob
//   1 smoke - a blob broken up by value noise (fire, smoke, dust)
//   2 spark - a hot core with a faint halo

in vec2 v_Corner;
in vec4 v_Color;
flat in int v_Shape;
in float v_Seed;

uniform int u_Additive; // 1: premultiplied, blended with ONE, ONE

out vec4 o_Color;

float Hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float Noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash(i), Hash(i + vec2(1, 0)), u.x), mix(Hash(i + vec2(0, 1)), Hash(i + vec2(1, 1)), u.x), u.y);
}

void main() {
    float d2 = dot(v_Corner, v_Corner);
    if (d2 > 1.0) discard;
    float a;
    if (v_Shape == 2) {
        a = exp(-d2 * 14.0) + 0.25 * exp(-d2 * 3.0);
    } else {
        a = exp(-d2 * 3.5) * (1.0 - smoothstep(0.75, 1.0, d2));
        if (v_Shape == 1) {
            vec2 p = v_Corner * 2.2 + vec2(v_Seed * 37.0, v_Seed * 91.0);
            float n = 0.6 * Noise(p) + 0.3 * Noise(p * 2.1 + 5.3) + 0.1 * Noise(p * 4.3 + 1.7);
            a *= smoothstep(0.15, 0.75, n + 0.35 - d2 * 0.3);
        }
    }
    a *= v_Color.a;
    if (u_Additive != 0) o_Color = vec4(v_Color.rgb * a, 0.0);
    else o_Color = vec4(v_Color.rgb, a);
}
