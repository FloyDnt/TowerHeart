#version 450 core

// The sky pass: one triangle over the whole frame, built from the vertex id
// without a buffer, placed on the far plane so that everything drawn after
// it lands in front.

out vec2 vNdc;

void main()
{
    const vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    vNdc = corners[gl_VertexID];
    gl_Position = vec4(vNdc, 1.0, 1.0);
}
