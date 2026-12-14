#version 410 core
// Blinn-Phong with an albedo texture. Edit this file next to the .exe and press F5 to reload.

in vec3 v_WorldPos;
in vec3 v_Normal;
in vec2 v_UV;

// Scene (set by Renderer::SetScene)
uniform vec3 u_CameraPos;
uniform vec3 u_LightDir;      // direction the light travels (world space)
uniform vec3 u_LightColor;
uniform vec3 u_AmbientColor;
uniform vec3 u_FogColor;
uniform float u_FogDensity;

// Material
uniform sampler2D u_AlbedoMap; // sRGB texture: the GPU converts it to linear when sampled
uniform vec3 u_Tint;
uniform float u_Shininess;
uniform float u_SpecularStrength;

out vec4 o_Color;

void main() {
    vec3 albedo = texture(u_AlbedoMap, v_UV).rgb * u_Tint;

    vec3 N = normalize(v_Normal);
    if (!gl_FrontFacing) N = -N;
    vec3 L = normalize(-u_LightDir);
    vec3 V = normalize(u_CameraPos - v_WorldPos);
    vec3 H = normalize(L + V);

    float diffuse = max(dot(N, L), 0.0);
    float specular = diffuse > 0.0 ? pow(max(dot(N, H), 0.0), u_Shininess) : 0.0;

    // Hemisphere ambient: sky from above, darker bounce from below
    vec3 ambient = mix(u_AmbientColor * 0.5, u_AmbientColor, N.y * 0.5 + 0.5);

    vec3 color = albedo * (ambient + diffuse * u_LightColor) + specular * u_SpecularStrength * u_LightColor;

    float dist = length(u_CameraPos - v_WorldPos);
    float fog = 1.0 - exp(-dist * u_FogDensity);
    color = mix(color, u_FogColor, fog);

    o_Color = vec4(color, 1.0); // GL_FRAMEBUFFER_SRGB converts linear -> sRGB on write
}
