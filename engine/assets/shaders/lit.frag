#version 410 core
// Ember built-in PBR shader (fragment). Virtual path: engine/shaders/lit.frag
//
// Metallic/roughness PBR, as glTF defines it:
//   - Cook-Torrance specular: GGX distribution, Smith-Schlick geometry, Schlick Fresnel
//   - Lambert diffuse
//   - one shadowed directional light (the sun) + up to 8 point lights
//   - ambient from the sky: hemisphere diffuse + an analytic specular "environment"
// Output is linear HDR; the tone-mapping pass turns it into displayable colour.
// Edit a copy at <exe folder>/engine/shaders/lit.frag and press F5 to reload.

#define MAX_POINT_LIGHTS 8
const float PI = 3.14159265359;

in vec3 v_WorldPos;
in vec3 v_Normal;
in vec4 v_Tangent;
in vec2 v_UV;

// --- Scene (set by the Renderer) ---------------------------------------------------
uniform vec3 u_CameraPos;
uniform vec3 u_LightDir;          // direction the sun's light travels
uniform vec3 u_LightColor;        // sun colour * intensity (0 = no sun)
uniform vec3 u_SkyZenith;         // sky colours, also used as ambient light
uniform vec3 u_SkyHorizon;
uniform vec3 u_GroundColor;
uniform float u_AmbientIntensity;
uniform float u_FogDensity;
uniform int u_PointLightCount;
uniform vec3 u_PointLightPos[MAX_POINT_LIGHTS];
uniform vec3 u_PointLightColor[MAX_POINT_LIGHTS];
uniform float u_PointLightRange[MAX_POINT_LIGHTS];

uniform sampler2DShadow u_ShadowMap;
uniform mat4 u_LightViewProj;
uniform int u_ShadowsEnabled;
uniform float u_ShadowTexel;      // 1 / shadow map size
uniform float u_ShadowNormalBias; // world units
uniform float u_ShadowDistance;

// --- Material (defaults come from Material::CreateLit) -----------------------------
uniform sampler2D u_AlbedoMap;            // sRGB
uniform sampler2D u_MetallicRoughnessMap; // G = roughness, B = metallic (linear)
uniform sampler2D u_NormalMap;            // tangent space (linear)
uniform sampler2D u_OcclusionMap;         // R = ambient occlusion (linear)
uniform sampler2D u_EmissiveMap;          // sRGB
uniform vec4 u_BaseColor;
uniform float u_Metallic;
uniform float u_Roughness;
uniform vec3 u_Emissive;
uniform float u_NormalScale;
uniform float u_OcclusionStrength;
uniform float u_AlphaCutoff;              // > 0 enables alpha testing
uniform vec3 u_RimColor;                  // rim light (edges facing away from the camera glow); 0 = off

out vec4 o_Color;

// --- BRDF ---------------------------------------------------------------------------
float DistributionGGX(float NdotH, float a) {
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}
float GeometrySmith(float NdotV, float NdotL, float roughness) {
    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0; // Schlick-GGX, direct lighting
    return (NdotV / (NdotV * (1.0 - k) + k)) * (NdotL / (NdotL * (1.0 - k) + k));
}
vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

vec3 DirectLight(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, vec3 F0) {
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NdotV = max(dot(N, V), 1e-4);
    float NdotH = max(dot(N, H), 0.0);
    float a = roughness * roughness;

    vec3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);
    vec3 specular = DistributionGGX(NdotH, a) * GeometrySmith(NdotV, NdotL, roughness) * F / (4.0 * NdotV * NdotL + 1e-4);
    vec3 kD = (1.0 - F) * (1.0 - metallic); // metals have no diffuse
    return (kD * albedo / PI + specular) * radiance * NdotL;
}

// Sky colour in a direction (matches sky.frag, without the sun disk).
vec3 SkyColor(vec3 dir) {
    float y = dir.y;
    vec3 sky = mix(u_SkyHorizon, u_SkyZenith, pow(clamp(y, 0.0, 1.0), 0.5));
    vec3 ground = mix(u_SkyHorizon, u_GroundColor, clamp(-y * 4.0, 0.0, 1.0));
    return y >= 0.0 ? sky : ground;
}

// Karis' analytic approximation of the pre-integrated environment BRDF (split-sum).
vec3 EnvBRDFApprox(vec3 F0, float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    vec2 AB = vec2(-1.04, 1.04) * a004 + r.zw;
    return F0 * AB.x + AB.y;
}

// --- Shadows -------------------------------------------------------------------------
float SunShadow(vec3 N, vec3 L) {
    if (u_ShadowsEnabled == 0) return 1.0;
    float dist = length(u_CameraPos - v_WorldPos);
    if (dist > u_ShadowDistance) return 1.0;

    // Normal-offset bias: push the lookup point off the surface, more at grazing angles.
    float NdotL = clamp(dot(N, L), 0.0, 1.0);
    vec3 p = v_WorldPos + N * u_ShadowNormalBias * (1.0 - NdotL + 0.2);
    vec4 ls = u_LightViewProj * vec4(p, 1.0);
    vec3 c = ls.xyz / ls.w * 0.5 + 0.5;
    if (c.z >= 1.0 || any(lessThan(c.xy, vec2(0.0))) || any(greaterThan(c.xy, vec2(1.0)))) return 1.0;

    // 4x4 PCF; each tap is a hardware 2x2 bilinear comparison -> soft, stable edges.
    float sum = 0.0;
    for (int x = -1; x <= 2; ++x)
        for (int y = -1; y <= 2; ++y)
            sum += texture(u_ShadowMap, vec3(c.xy + (vec2(x, y) - 0.5) * u_ShadowTexel, c.z));
    float shadow = sum / 16.0;

    float fade = smoothstep(u_ShadowDistance * 0.85, u_ShadowDistance, dist); // no hard cut-off
    return mix(shadow, 1.0, fade);
}

void main() {
    vec4 base = texture(u_AlbedoMap, v_UV) * u_BaseColor;
    if (u_AlphaCutoff > 0.0 && base.a < u_AlphaCutoff) discard;

    vec3 mr = texture(u_MetallicRoughnessMap, v_UV).rgb;
    float roughness = clamp(u_Roughness * mr.g, 0.045, 1.0);
    float metallic = clamp(u_Metallic * mr.b, 0.0, 1.0);
    float ao = mix(1.0, texture(u_OcclusionMap, v_UV).r, u_OcclusionStrength);

    // Normal mapping: tangent-space normal -> world space via the TBN basis.
    vec3 N = normalize(v_Normal);
    vec3 T = v_Tangent.xyz - N * dot(N, v_Tangent.xyz);
    if (dot(T, T) > 1e-8) {
        T = normalize(T);
        vec3 B = cross(N, T) * (v_Tangent.w < 0.0 ? -1.0 : 1.0);
        vec3 tn = texture(u_NormalMap, v_UV).xyz * 2.0 - 1.0;
        tn.xy *= u_NormalScale;
        N = normalize(mat3(T, B, N) * tn);
    }
    if (!gl_FrontFacing) N = -N; // double-sided materials

    vec3 V = normalize(u_CameraPos - v_WorldPos);
    vec3 albedo = base.rgb;
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // Sun (with shadow)
    vec3 L = normalize(-u_LightDir);
    vec3 color = DirectLight(N, V, L, u_LightColor * SunShadow(N, L), albedo, metallic, roughness, F0);

    // Point lights: inverse-square falloff, windowed to reach exactly zero at the range.
    for (int i = 0; i < u_PointLightCount; ++i) {
        vec3 toLight = u_PointLightPos[i] - v_WorldPos;
        float d = length(toLight);
        float x = d / u_PointLightRange[i];
        float window = clamp(1.0 - x * x * x * x, 0.0, 1.0);
        float attenuation = window * window / (d * d + 1.0);
        color += DirectLight(N, V, toLight / max(d, 1e-4), u_PointLightColor[i] * attenuation,
                             albedo, metallic, roughness, F0);
    }

    // Ambient from the sky: diffuse from the hemisphere, specular from the reflected direction
    // (blurred toward the average sky colour as roughness rises).
    float NdotV = max(dot(N, V), 1e-4);
    vec3 irradiance = mix(u_GroundColor, mix(u_SkyHorizon, u_SkyZenith, 0.5), N.y * 0.5 + 0.5);
    vec3 R = reflect(-V, N);
    vec3 prefiltered = mix(SkyColor(R), irradiance, roughness * roughness);
    vec3 kD = (1.0 - FresnelSchlick(NdotV, F0)) * (1.0 - metallic);
    vec3 ambient = (kD * albedo * irradiance + prefiltered * EnvBRDFApprox(F0, roughness, NdotV)) * u_AmbientIntensity;
    color += ambient * ao;

    color += texture(u_EmissiveMap, v_UV).rgb * u_Emissive;

    // Rim light: lifts characters off the ground, like a back light on a stage.
    float rim = pow(1.0 - NdotV, 3.0);
    color += u_RimColor * rim * (0.35 + 0.65 * clamp(N.y + 0.6, 0.0, 1.0));

    // Distance fog toward the horizon colour
    float fog = 1.0 - exp(-length(u_CameraPos - v_WorldPos) * u_FogDensity);
    color = mix(color, u_SkyHorizon * u_AmbientIntensity, fog);

    o_Color = vec4(color, 1.0); // linear HDR
}
