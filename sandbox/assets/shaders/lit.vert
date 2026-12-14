#version 410 core

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_UV;

uniform mat4 u_Model;
uniform mat3 u_NormalMatrix;
uniform mat4 u_ViewProjection;
uniform vec2 u_UVScale;   // material: texture repeat

out vec3 v_WorldPos;
out vec3 v_Normal;
out vec2 v_UV;

void main() {
    vec4 world = u_Model * vec4(a_Position, 1.0);
    v_WorldPos = world.xyz;
    v_Normal = u_NormalMatrix * a_Normal;
    v_UV = a_UV * u_UVScale;
    gl_Position = u_ViewProjection * world;
}
