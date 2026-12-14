#version 410 core
// Shadow-map depth pass (fragment). Only alpha-tested materials do work here, so leaves
// and fences cast leaf- and fence-shaped shadows; depth is written automatically.

in vec2 v_UV;

uniform sampler2D u_AlbedoMap;
uniform vec4 u_BaseColor;
uniform float u_AlphaCutoff;

void main() {
    if (u_AlphaCutoff > 0.0 && texture(u_AlbedoMap, v_UV).a * u_BaseColor.a < u_AlphaCutoff) discard;
}
