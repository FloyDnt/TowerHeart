#pragma once

// Built-in GLSL sources (OpenGL 4.5 core). Kept in code so the renderer has
// no run-time file dependencies; larger effects can move to resources later.
namespace th::render::shaders {

inline constexpr const char* kMeshVertex = R"(#version 450 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in uvec4 aBones;
layout(location = 4) in vec4 aWeights;

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform int uSkinned;
uniform mat4 uBones[128];

out vec3 vNormal;
out vec2 vUv;
out vec3 vWorldPos;

void main()
{
    vec4 pos = vec4(aPosition, 1.0);
    vec3 nrm = aNormal;
    if (uSkinned != 0) {
        mat4 skin = uBones[aBones.x] * aWeights.x + uBones[aBones.y] * aWeights.y +
                    uBones[aBones.z] * aWeights.z + uBones[aBones.w] * aWeights.w;
        pos = skin * pos;
        nrm = mat3(skin) * nrm;
    }
    vec4 world = uModel * pos;
    vWorldPos = world.xyz;
    vNormal = normalize(mat3(uModel) * nrm);
    vUv = aUv;
    gl_Position = uViewProj * world;
}
)";

inline constexpr const char* kMeshFragment = R"(#version 450 core
in vec3 vNormal;
in vec2 vUv;
in vec3 vWorldPos;

uniform sampler2D uDiffuse;
uniform int uHasTexture;
uniform vec4 uColor;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uAmbient;
uniform int uUnlit;
uniform int uAlphaTest;
uniform int uSelected;
uniform vec3 uCameraPos;

out vec4 fragColor;

void main()
{
    vec4 base = uColor;
    if (uHasTexture != 0) {
        base *= texture(uDiffuse, vUv);
    }
    if (uAlphaTest != 0 && base.a < 0.5) {
        discard;
    }
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) {
        n = -n;
    }
    vec3 color = base.rgb;
    if (uUnlit == 0) {
        vec3 l = normalize(-uLightDir);
        float diffuse = max(dot(n, l), 0.0);
        vec3 v = normalize(uCameraPos - vWorldPos);
        vec3 h = normalize(l + v);
        float spec = pow(max(dot(n, h), 0.0), 32.0) * 0.15;
        color = base.rgb * (uAmbient + uLightColor * diffuse) + uLightColor * spec;
    }
    if (uSelected != 0) {
        color = mix(color, vec3(1.0, 0.8, 0.2), 0.35);
    }
    fragColor = vec4(color, base.a);
}
)";

inline constexpr const char* kLineVertex = R"(#version 450 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
uniform mat4 uModel;
uniform mat4 uViewProj;
out vec4 vColor;
void main()
{
    vColor = aColor;
    gl_Position = uViewProj * uModel * vec4(aPosition, 1.0);
}
)";

inline constexpr const char* kLineFragment = R"(#version 450 core
in vec4 vColor;
out vec4 fragColor;
void main()
{
    fragColor = vColor;
}
)";

/// Writes the pick id of each item as a colour; read back with glReadPixels.
inline constexpr const char* kPickFragment = R"(#version 450 core
in vec3 vNormal;
in vec2 vUv;
in vec3 vWorldPos;
uniform uint uPickId;
out vec4 fragColor;
void main()
{
    fragColor = vec4(float(uPickId & 0xFFu), float((uPickId >> 8) & 0xFFu), float((uPickId >> 16) & 0xFFu),
                     float((uPickId >> 24) & 0xFFu)) / 255.0;
}
)";

} // namespace th::render::shaders
