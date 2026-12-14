#version 410 core
// HDR -> display. Exposure, ACES filmic tone curve, then linear -> sRGB.

in vec2 v_NDC;

uniform sampler2D u_HDR;
uniform float u_Exposure;

out vec4 o_Color;

// Narkowicz's fit of the ACES reference rendering transform.
vec3 ACESFilm(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 LinearToSRGB(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
}

void main() {
    vec3 hdr = texture(u_HDR, v_NDC * 0.5 + 0.5).rgb;
    vec3 mapped = ACESFilm(hdr * u_Exposure);
    o_Color = vec4(LinearToSRGB(mapped), 1.0);
}
