#version 450 core

// Writes the pick id of each item as a colour; read back with glReadPixels.
// Pairs with mesh.vert, so a posed item is picked in its own pose.

in vec3 vNormal;
in vec2 vUv;
flat in uint vInstanceId;

uniform uint uPickId;
// the batch hands one id per copy, so the item wide uPickId says nothing
uniform int uInstancePick;
// cut out the same texels the shaded pass does, or a leaf answers over the
// whole of its quad and hides what stands behind the hole
uniform sampler2D uDiffuse;
uniform int uAlphaTest;
// the alpha of Metal, Relief and Overlord is the red channel of the mask
uniform sampler2D uMask;
uniform int uAlphaFromMask;

out vec4 fragColor;

void main()
{
    if (uAlphaTest != 0) {
        float alpha = uAlphaFromMask != 0 ? texture(uMask, vUv).r : texture(uDiffuse, vUv).a;
        if (alpha < 0.5) {
            discard;
        }
    }
    uint id = uInstancePick != 0 ? vInstanceId : uPickId;
    fragColor = vec4(float(id & 0xFFu), float((id >> 8) & 0xFFu), float((id >> 16) & 0xFFu),
                     float((id >> 24) & 0xFFu)) / 255.0;
}
