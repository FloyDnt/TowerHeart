#version 450 core

// Writes the pick id of each item as a colour; read back with glReadPixels.
// Pairs with mesh.vert, so a posed item is picked in its own pose.

in vec3 vNormal;
in vec2 vUv;

uniform uint uPickId;

out vec4 fragColor;

void main()
{
    fragColor = vec4(float(uPickId & 0xFFu), float((uPickId >> 8) & 0xFFu), float((uPickId >> 16) & 0xFFu),
                     float((uPickId >> 24) & 0xFFu)) / 255.0;
}
