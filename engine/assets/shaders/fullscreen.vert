#version 410 core
// One triangle that covers the whole screen; no vertex buffer needed (uses gl_VertexID).
// The depth is set to the far plane so the sky only fills pixels nothing else covered.

out vec2 v_NDC;

void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0; // (-1,-1) (3,-1) (-1,3)
    v_NDC = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
