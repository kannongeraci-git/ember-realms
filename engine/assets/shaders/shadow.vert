#version 410 core
// Shadow-map depth pass (vertex). Same instanced layout (and skinning) as lit.vert.

layout(location = 0) in vec3 a_Position;
layout(location = 2) in vec2 a_UV;
layout(location = 4) in mat4 a_Model;
layout(location = 11) in vec4 a_Joints;
layout(location = 12) in vec4 a_Weights;

uniform mat4 u_LightViewProj;
uniform vec2 u_UVScale;
uniform int u_Skinned;

layout(std140) uniform Bones {
    mat4 u_Bones[128];
};

out vec2 v_UV;

void main() {
    vec4 position = vec4(a_Position, 1.0);
    if (u_Skinned != 0) {
        mat4 skin = a_Weights.x * u_Bones[int(a_Joints.x)] + a_Weights.y * u_Bones[int(a_Joints.y)] +
                    a_Weights.z * u_Bones[int(a_Joints.z)] + a_Weights.w * u_Bones[int(a_Joints.w)];
        position = skin * position;
    }
    v_UV = a_UV * u_UVScale;
    gl_Position = u_LightViewProj * a_Model * position;
}
