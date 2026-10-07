#version 450 core

// The sky grid of an environment preset: five bands from the horizon (row 0)
// to the zenith (row 4) by eight sectors of 45 degrees of azimuth, looked up
// by the direction of the fragment and interpolated between the four
// nearest cells. Column c is centred on c * 45 degrees of atan2(z, x) past
// uAzimuthOffset. Below the horizon the frame keeps its clear colour, the
// fog the horizon band fades into; the colours are the stored gamma bytes
// and go to the frame as they are, like the clear colour.

in vec2 vNdc;

uniform mat4 uInvViewProj;
uniform vec3 uColors[40];
uniform vec4 uBackground;
uniform float uAzimuthOffset;

out vec4 fragColor;

void main()
{
    vec4 near = uInvViewProj * vec4(vNdc, -1.0, 1.0);
    vec4 far = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(far.xyz / far.w - near.xyz / near.w);
    float elevation = asin(clamp(dir.y, -1.0, 1.0));
    if (elevation <= 0.0) {
        fragColor = uBackground;
        return;
    }
    float row = clamp(elevation / (0.5 * 3.14159265) * 4.0, 0.0, 4.0);
    float column = mod((degrees(atan(dir.z, dir.x)) - uAzimuthOffset) / 45.0, 8.0);
    int c0 = int(floor(column));
    int c1 = (c0 + 1) % 8;
    float tc = column - floor(column);
    int r0 = int(floor(row));
    int r1 = min(r0 + 1, 4);
    float tr = row - floor(row);
    vec3 low = mix(uColors[r0 * 8 + c0], uColors[r0 * 8 + c1], tc);
    vec3 high = mix(uColors[r1 * 8 + c0], uColors[r1 * 8 + c1], tc);
    fragColor = vec4(mix(low, high, tr), 1.0);
}
