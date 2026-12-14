#version 410 core
// Ember built-in PBR shader (vertex). Virtual path: engine/shaders/lit.vert
// Every draw is instanced: the model and normal matrices arrive per instance.
// Skinned meshes (u_Skinned = 1) first move each vertex by up to four bones.

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_UV;
layout(location = 3) in vec4 a_Tangent;      // xyz tangent, w = bitangent sign
layout(location = 4) in mat4 a_Model;        // per instance (locations 4-7)
layout(location = 8) in mat3 a_NormalMatrix; // per instance (locations 8-10)
layout(location = 11) in vec4 a_Joints;      // skinned meshes: bone indices
layout(location = 12) in vec4 a_Weights;     // skinned meshes: bone weights

uniform mat4 u_ViewProjection;
uniform vec2 u_UVScale;   // material: texture repeat
uniform int u_Skinned;

layout(std140) uniform Bones {
    mat4 u_Bones[128];
};

out vec3 v_WorldPos;
out vec3 v_Normal;
out vec4 v_Tangent;
out vec2 v_UV;

void main() {
    vec4 position = vec4(a_Position, 1.0);
    vec3 normal = a_Normal;
    vec3 tangent = a_Tangent.xyz;
    if (u_Skinned != 0) {
        mat4 skin = a_Weights.x * u_Bones[int(a_Joints.x)] + a_Weights.y * u_Bones[int(a_Joints.y)] +
                    a_Weights.z * u_Bones[int(a_Joints.z)] + a_Weights.w * u_Bones[int(a_Joints.w)];
        position = skin * position;
        normal = mat3(skin) * normal;
        tangent = mat3(skin) * tangent;
    }
    vec4 world = a_Model * position;
    v_WorldPos = world.xyz;
    v_Normal = a_NormalMatrix * normal;
    v_Tangent = vec4(mat3(a_Model) * tangent, a_Tangent.w);
    v_UV = a_UV * u_UVScale;
    gl_Position = u_ViewProjection * world;
}
