#pragma once

// Built-in GLSL sources (OpenGL 4.5 core). Kept in code so the renderer has
// no run-time file dependencies; larger effects can move to resources later.
//
// Colour spaces: a diffuse map is uploaded with an sRGB internal format, so the
// sampler hands the shader linear values and mip filtering averages light, not
// bytes. Shading therefore runs in linear space and the mesh pass encodes the
// result back to sRGB itself instead of relying on GL_FRAMEBUFFER_SRGB: the
// pick pass writes exact ids into a target of the same kind, and the grid, the
// background and the selection hull are authored as display colours which a
// framebuffer wide encode would brighten.
namespace th::render::shaders {

inline constexpr const char* kMeshVertex = R"(#version 450 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in uvec3 aBones;  // three bone bytes, indices into the palette
layout(location = 4) in vec2 aWeights; // two weight bytes, normalised to byte / 255

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform int uSkinned;
uniform vec2 uOutline; // clip space silhouette growth, zero on a plain draw

// One entry per palette slot, inverseBind * world of the named bone. The
// row-vector matrices went up with their bytes kept, so mat4 * vec4 here IS
// the row product vertex * matrix; the matrix stands left of the vector.
layout(std140, binding = 0) uniform BonePalette
{
    mat4 uBones[128];
};

out vec3 vNormal;
out vec2 vUv;

void main()
{
    vec4 pos = vec4(aPosition, 1.0);
    vec3 nrm = aNormal;
    if (uSkinned != 0) {
        // the files store two weights; the third completes the sum to one, and
        // a bone repeated across influences folds because matrices blend
        float last = 1.0 - aWeights.x - aWeights.y;
        mat4 skin = uBones[aBones.x] * aWeights.x + uBones[aBones.y] * aWeights.y + uBones[aBones.z] * last;
        pos = skin * pos;
        nrm = mat3(skin) * nrm;
    }
    vec4 world = uModel * pos;
    vNormal = mat3(uModel) * nrm;
    vUv = aUv;
    gl_Position = uViewProj * world;
    // the selection hull grows along the projected normal and scales with w, so
    // its border keeps the same pixel width whatever the distance
    vec2 grow = (uViewProj * vec4(vNormal, 0.0)).xy;
    float len = length(grow);
    if (len > 1e-6) {
        gl_Position.xy += grow / len * uOutline * gl_Position.w;
    }
}
)";

inline constexpr const char* kMeshFragment = R"(#version 450 core
in vec3 vNormal;
in vec2 vUv;

uniform sampler2D uDiffuse;
uniform vec4 uColor;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uAmbient;
uniform int uUnlit;
uniform int uAlphaTest;
uniform int uSelected;
uniform vec3 uSelectTint;

out vec4 fragColor;

vec3 encodeSrgb(vec3 linear)
{
    vec3 low = linear * 12.92;
    vec3 high = 1.055 * pow(max(linear, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(low, high, step(vec3(0.0031308), linear));
}

void main()
{
    vec4 base = uColor * texture(uDiffuse, vUv);
    if (uAlphaTest != 0 && base.a < 0.5) {
        discard;
    }
    vec3 color = base.rgb;
    if (uUnlit == 0) {
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing) {
            n = -n;
        }
        float lambert = max(dot(n, normalize(-uLightDir)), 0.0);
        color = base.rgb * (uAmbient + uLightColor * lambert);
    }
    if (uSelected != 0) {
        // light enough that the map of the item still reads under the tint; the
        // border around the silhouette is what says which item is selected
        color = mix(color, uSelectTint, 0.22);
    }
    fragColor = vec4(encodeSrgb(color), base.a);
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

/// Flat colour for the selection hull: the vertex stage grew the silhouette,
/// the fragment only fills it with the display colour of the selection.
inline constexpr const char* kFlatFragment = R"(#version 450 core
uniform vec4 uColor;
out vec4 fragColor;
void main()
{
    fragColor = uColor;
}
)";

/// Writes the pick id of each item as a colour; read back with glReadPixels.
inline constexpr const char* kPickFragment = R"(#version 450 core
in vec3 vNormal;
in vec2 vUv;
uniform uint uPickId;
out vec4 fragColor;
void main()
{
    fragColor = vec4(float(uPickId & 0xFFu), float((uPickId >> 8) & 0xFFu), float((uPickId >> 16) & 0xFFu),
                     float((uPickId >> 24) & 0xFFu)) / 255.0;
}
)";

} // namespace th::render::shaders
