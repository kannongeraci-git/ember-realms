#version 410 core
// Particles (vertex): one camera-facing quad per instance, built from gl_VertexID.
// Virtual path: engine/shaders/particle.vert

layout(location = 0) in vec4 a_PositionSize;    // world position, radius
layout(location = 1) in vec4 a_Color;           // HDR rgb, alpha
layout(location = 2) in vec4 a_VelocityStretch; // world velocity, stretch factor
layout(location = 3) in vec4 a_Misc;            // rotation, shape, seed

uniform mat4 u_View;
uniform mat4 u_Projection;

out vec2 v_Corner;
out vec4 v_Color;
flat out int v_Shape;
out float v_Seed;

const vec2 kCorners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    vec2 c = kCorners[gl_VertexID];
    vec4 viewPos = u_View * vec4(a_PositionSize.xyz, 1.0);
    float size = a_PositionSize.w;
    vec2 offset;
    vec2 screenVel = (mat3(u_View) * a_VelocityStretch.xyz).xy;
    float speed = length(screenVel);
    if (a_VelocityStretch.w > 0.0 && speed > 1e-4) {
        // Stretch along the on-screen direction of motion (sparks, rain).
        vec2 dir = screenVel / speed;
        vec2 side = vec2(-dir.y, dir.x);
        offset = dir * c.x * (size + speed * a_VelocityStretch.w) + side * c.y * size;
    } else {
        float r = a_Misc.x;
        offset = mat2(cos(r), sin(r), -sin(r), cos(r)) * c * size;
    }
    viewPos.xy += offset;
    gl_Position = u_Projection * viewPos;
    v_Corner = c;
    v_Color = a_Color;
    v_Shape = int(a_Misc.y + 0.5);
    v_Seed = a_Misc.z;
}
