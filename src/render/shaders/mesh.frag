#version 450 core

// Colour spaces: a diffuse map is uploaded with an sRGB internal format, so the
// sampler hands this shader linear values and mip filtering averages light,
// not bytes. Shading runs in linear space and this pass encodes the result
// back to sRGB itself instead of relying on GL_FRAMEBUFFER_SRGB, because the
// default framebuffer of the host is not sRGB-capable.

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
// 0 = lit, 1 = unlit (overrides the material switch below), 2 = normals debug
uniform int uViewMode;

out vec4 fragColor;

vec3 encodeSrgb(vec3 linear)
{
    vec3 low = linear * 12.92;
    vec3 high = 1.055 * pow(max(linear, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(low, high, step(vec3(0.0031308), linear));
}

void main()
{
    if (uViewMode == 2) {
        // vNormal already carries the skin deformation of mesh.vert, so a
        // posed mesh shows its posed normals, not its rest ones
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing) {
            n = -n;
        }
        fragColor = vec4(n * 0.5 + 0.5, 1.0);
        return;
    }
    vec4 base = uColor * texture(uDiffuse, vUv);
    if (uAlphaTest != 0 && base.a < 0.5) {
        discard;
    }
    vec3 color = base.rgb;
    if (uUnlit == 0 && uViewMode != 1) {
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
