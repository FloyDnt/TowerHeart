#version 450 core

// Flat colour for the selection hull: mesh.vert already grew the silhouette in
// clip space, this fragment only fills it with the display colour selected.

uniform vec4 uColor;

out vec4 fragColor;

void main()
{
    fragColor = uColor;
}
