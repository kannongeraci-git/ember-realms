#version 410 core
// Procedural sky: horizon-to-zenith gradient, darker ground below the horizon, and a sun disk
// with a soft glow. Drawn into the HDR buffer after the opaque geometry.

in vec2 v_NDC;

uniform mat4 u_InvViewProjection;
uniform vec3 u_SkyZenith;
uniform vec3 u_SkyHorizon;
uniform vec3 u_GroundColor;
uniform float u_AmbientIntensity; // the sky is drawn at the same brightness it lights the scene with
uniform vec3 u_LightDir;
uniform vec3 u_LightColor;
uniform float u_SunSize;          // cosine-space radius of the disk, e.g. 0.9995

out vec4 o_Color;

void main() {
    vec4 farPoint = u_InvViewProjection * vec4(v_NDC, 1.0, 1.0);
    vec4 nearPoint = u_InvViewProjection * vec4(v_NDC, -1.0, 1.0);
    vec3 dir = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);

    float y = dir.y;
    vec3 sky = mix(u_SkyHorizon, u_SkyZenith, pow(clamp(y, 0.0, 1.0), 0.5));
    vec3 ground = mix(u_SkyHorizon, u_GroundColor, clamp(-y * 4.0, 0.0, 1.0));
    vec3 color = (y >= 0.0 ? sky : ground) * u_AmbientIntensity;

    float cosSun = dot(dir, normalize(-u_LightDir));
    float disk = smoothstep(u_SunSize, u_SunSize + 0.0002, cosSun);
    float glow = pow(max(cosSun, 0.0), 300.0) * 0.6 + pow(max(cosSun, 0.0), 12.0) * 0.08;
    color += u_LightColor * (disk * 40.0 + glow);

    o_Color = vec4(color, 1.0);
}
