#version 450 core

// Colour spaces: a diffuse map is uploaded with an sRGB internal format, so the
// sampler hands this shader linear values and mip filtering averages light,
// not bytes. Shading runs in linear space and this pass encodes the result
// back to sRGB itself instead of relying on GL_FRAMEBUFFER_SRGB, because the
// default framebuffer of the host is not sRGB-capable.

in vec3 vNormal;
in vec2 vUv;
in vec3 vWorld;
in vec4 vColor;

uniform sampler2D uDiffuse;
uniform vec4 uColor;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uAmbient;
// second directional light of an environment preset; black when unused
uniform vec3 uLight2Dir;
uniform vec3 uLight2Color;
// the point lights of a map nearest to the eye, for the terrain path only:
// the game lights its landscape with five of them in a pass of its own and
// the attenuation is 1 / (x + y * d + z * d * d) over the distance d
uniform int uPointCount;
uniform vec3 uPointPos[5];
uniform vec3 uPointColor[5];
uniform vec3 uPointAtt[5];
// linear fog over the eye distance; skipped for unlit (UI) materials and in
// the debug view modes
uniform int uFogEnabled;
uniform vec3 uFogColor;
uniform vec2 uFogRange; // start, end; end > start guaranteed by the caller
uniform vec3 uCameraPos;
uniform int uUnlit;
// the colour element of the vertices, the way the vertex programs of the
// game read it: 0 ignored, 1 the lit colour times rgb, 2 times red alone
// (the wind and tree classes, whose green and blue are deform weights)
uniform int uVertexColor;
// the material paints one colour and samples no map at all
uniform int uFlatColor;
uniform int uAlphaTest;
// the other maps of the material record, each with a switch saying it is
// bound: the normal map keeps x in alpha and y in green, the mask the alpha
// in red and the scale of the highlight in green
uniform sampler2D uNormalMap;
uniform int uHasNormalMap;
uniform sampler2D uSpecularMap;
uniform int uHasSpecularMap;
uniform sampler2D uMask;
uniform int uHasMask;
// the alpha that is tested and written is the red of the mask
uniform int uAlphaFromMask;
// exponent and multiplier of the highlight; a zero exponent draws none
uniform float uSpecularPower;
uniform float uSpecularStrength;
uniform vec3 uSpecularColor;
uniform int uSelected;
uniform vec3 uSelectTint;
// 0 = lit, 1 = unlit (overrides the material switch below), 2 = normals debug
uniform int uViewMode;

// The terrain path: the item is a tile of a map, uDiffuse holds the 4 x 4
// tile atlas of its texture set and the albedo is picked per cell instead of
// by the vertex uv. One cell of the map is one world unit, so the cell plane
// is addressed by the world position directly.
uniform int uTerrain;
uniform sampler2D uCells; // per cell bytes: palette, flags, side weights
uniform sampler2D uSideA; // colour of the side textures B1..B4, cliff faces
uniform sampler2D uSideB;
uniform sampler2D uSideC;
uniform sampler2D uSideD;
uniform float uTileSpan; // world units one atlas tile repeat covers
uniform float uSideSpan; // world units one side texture repeat covers

// keeps a tile sample off its neighbours in the atlas: four texels of a 512
// texel tile, enough for the trilinear footprint of a ground level view
const float kTileInset = 4.0 / 512.0;

out vec4 fragColor;

vec3 sideColour(int side, vec2 uv, vec2 gradX, vec2 gradY)
{
    if (side == 0) {
        return textureGrad(uSideA, uv, gradX, gradY).rgb;
    }
    if (side == 1) {
        return textureGrad(uSideB, uv, gradX, gradY).rgb;
    }
    if (side == 2) {
        return textureGrad(uSideC, uv, gradX, gradY).rgb;
    }
    return textureGrad(uSideD, uv, gradX, gradY).rgb;
}

vec3 terrainCellColour(ivec2 cell, vec2 tileGradX, vec2 tileGradY, vec2 sideGradX, vec2 sideGradY)
{
    vec4 data = texelFetch(uCells, cell, 0);
    int flags = int(data.g * 255.0 + 0.5);
    if ((flags & 2) != 0) {
        // ground: the atlas tile of the palette index, repeating every
        // uTileSpan units. The gradients come from the caller so mip selection
        // ignores the wrap seams of fract().
        int tile = int(data.r * 255.0 + 0.5) & 15;
        vec2 inner = clamp(fract(vWorld.xz / uTileSpan), vec2(kTileInset), vec2(1.0 - kTileInset));
        vec2 uv = (vec2(tile & 3, tile >> 2) + inner) * 0.25;
        return textureGrad(uDiffuse, uv, tileGradX, tileGradY).rgb;
    }
    // a cliff face: the side texture the 2 bit weights pick, laid along the
    // face (the horizontal tangent of the normal) and down the world height
    int weights = int(data.b * 255.0 + 0.5);
    int side = 0;
    int best = weights & 3;
    for (int slot = 1; slot < 4; ++slot) {
        int w = (weights >> (slot * 2)) & 3;
        if (w > best) {
            side = slot;
            best = w;
        }
    }
    vec3 n = vNormal;
    float len = length(n.xz);
    vec2 tangent = len > 1e-4 ? vec2(-n.z, n.x) / len : vec2(1.0, 0.0);
    vec2 uv = vec2(dot(vWorld.xz, tangent), -vWorld.y) / uSideSpan;
    return sideColour(side, uv, sideGradX, sideGradY);
}

vec3 terrainColour()
{
    // Both gradients are taken here, in uniform control flow, and handed down:
    // the branches below diverge per fragment, where implicit derivatives are
    // undefined. The side gradient rides a proxy coordinate (distance instead
    // of the face tangent), which keeps the right magnitude for mip selection.
    vec2 tile = vWorld.xz / (uTileSpan * 4.0);
    vec2 tileGradX = dFdx(tile);
    vec2 tileGradY = dFdy(tile);
    vec2 side = vec2(length(vWorld.xz), -vWorld.y) / uSideSpan;
    vec2 sideGradX = dFdx(side);
    vec2 sideGradY = dFdy(side);

    // the paint sits on the cells, which are the vertices of the grid; a
    // fragment between four of them blends their colours bilinearly, the
    // soft transition the game shows between two kinds of ground
    ivec2 last = textureSize(uCells, 0) - 2;
    ivec2 cell = clamp(ivec2(floor(vWorld.xz)), ivec2(0), last);
    vec2 f = clamp(vWorld.xz - vec2(cell), 0.0, 1.0);
    vec3 c00 = terrainCellColour(cell, tileGradX, tileGradY, sideGradX, sideGradY);
    vec3 c10 = terrainCellColour(cell + ivec2(1, 0), tileGradX, tileGradY, sideGradX, sideGradY);
    vec3 c01 = terrainCellColour(cell + ivec2(0, 1), tileGradX, tileGradY, sideGradX, sideGradY);
    vec3 c11 = terrainCellColour(cell + ivec2(1, 1), tileGradX, tileGradY, sideGradX, sideGradY);
    return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
}

// The normal of the map in the tangent frame of the surface. The frame comes
// from the screen space derivatives of position and uv, so it needs no
// tangent attribute and follows the uv orientation of the mesh by itself.
vec3 perturbedNormal(vec3 normal, vec3 mapped)
{
    vec3 dp1 = dFdx(vWorld);
    vec3 dp2 = dFdy(vWorld);
    vec2 duv1 = dFdx(vUv);
    vec2 duv2 = dFdy(vUv);
    vec3 dp2perp = cross(dp2, normal);
    vec3 dp1perp = cross(normal, dp1);
    vec3 tangent = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 bitangent = dp2perp * duv1.y + dp1perp * duv2.y;
    float longest = max(dot(tangent, tangent), dot(bitangent, bitangent));
    if (longest <= 0.0) {
        return normal;
    }
    float invMax = inversesqrt(longest);
    mat3 frame = mat3(tangent * invMax, bitangent * invMax, normal);
    return normalize(frame * mapped);
}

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
    // the alpha of the atlas is a specular mask, not coverage, so the terrain
    // path answers opaque
    vec4 base = uColor;
    if (uFlatColor == 0) {
        base *= (uTerrain != 0 ? vec4(terrainColour(), 1.0) : texture(uDiffuse, vUv));
    }
    vec4 maskTexel = uHasMask != 0 ? texture(uMask, vUv) : vec4(1.0);
    // the alpha the game tests and blends with: the colour map, or the red of
    // the mask on the classes that keep it there; the blend value of the
    // record rides in uColor.a either way
    float alpha = uAlphaFromMask != 0 ? maskTexel.r * uColor.a : base.a;
    if (uAlphaTest != 0 && alpha < 0.5) {
        discard;
    }
    vec3 color = base.rgb;
    if (uUnlit == 0 && uViewMode != 1) {
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing) {
            n = -n;
        }
        if (uHasNormalMap != 0) {
            // two channels stored, the third rebuilt: x in alpha, y in green
            vec2 xy = texture(uNormalMap, vUv).ag * 2.0 - 1.0;
            n = perturbedNormal(n, vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0))));
        }
        float lambert = max(dot(n, normalize(-uLightDir)), 0.0);
        float fill = max(dot(n, normalize(-uLight2Dir)), 0.0);
        vec3 tint = uVertexColor == 1 ? vColor.rgb : (uVertexColor == 2 ? vColor.rrr : vec3(1.0));
        color = base.rgb * (uAmbient + uLightColor * lambert + uLight2Color * fill) * tint;
        if (uTerrain != 0) {
            vec3 pointSum = vec3(0.0);
            for (int i = 0; i < uPointCount; ++i) {
                vec3 toLight = uPointPos[i] - vWorld;
                float d = length(toLight);
                float facing = max(dot(n, toLight / max(d, 1e-4)), 0.0);
                pointSum += uPointColor[i] * facing / (uPointAtt[i].x + uPointAtt[i].y * d + uPointAtt[i].z * d * d);
            }
            color += base.rgb * pointSum;
        }
        if (uSpecularPower > 0.0) {
            // the highlight of the game: the light reflected about the normal
            // against the view, raised to the power, in the colour of the
            // specular map and scaled by the green of the mask
            vec3 view = normalize(uCameraPos - vWorld);
            vec3 light = normalize(-uLightDir);
            float highlight = pow(max(dot(reflect(-light, n), view), 0.0), uSpecularPower) * uSpecularStrength;
            vec3 tint = uHasSpecularMap != 0 ? texture(uSpecularMap, vUv).rgb : uSpecularColor;
            color += highlight * tint * maskTexel.g * uLightColor;
        }
        if (uFogEnabled != 0) {
            float f = clamp((distance(vWorld, uCameraPos) - uFogRange.x) / (uFogRange.y - uFogRange.x), 0.0, 1.0);
            color = mix(color, uFogColor, f);
        }
    }
    if (uSelected != 0) {
        // light enough that the map of the item still reads under the tint; the
        // border around the silhouette is what says which item is selected
        color = mix(color, uSelectTint, 0.22);
    }
    fragColor = vec4(encodeSrgb(color), alpha);
}
