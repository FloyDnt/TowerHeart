#version 450 core

// Shared vertex stage: also builds the pick and outline programs, paired with
// pick.frag and outline.frag respectively.

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in uvec3 aBones;  // bone bytes, indices into the palette
layout(location = 4) in vec2 aWeights; // weight bytes, normalised to byte / 255
layout(location = 5) in mat4 aInstance; // takes locations 5..8, one per instance
layout(location = 9) in uint aInstanceId; // pick id of the copy, zero without one

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform int uInfluences; // bones blended per vertex: 0 (static), 2 or 3
uniform int uInstanced;  // the draw carries aInstance, uModel is its local part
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
// world position, read by the terrain path of the shaded stage
out vec3 vWorld;
// read by the pick stage alone; the shaded and outline stages ignore it
flat out uint vInstanceId;

void main()
{
    vec4 pos = vec4(aPosition, 1.0);
    vec3 nrm = aNormal;
    if (uInfluences != 0) {
        // the last weight is not stored: it completes the sum to one. A bone
        // repeated across influences folds, because the matrices blend
        mat4 skin;
        if (uInfluences == 3) {
            skin = uBones[aBones.x] * aWeights.x + uBones[aBones.y] * aWeights.y +
                   uBones[aBones.z] * (1.0 - aWeights.x - aWeights.y);
        } else {
            skin = uBones[aBones.x] * aWeights.x + uBones[aBones.y] * (1.0 - aWeights.x);
        }
        pos = skin * pos;
        nrm = mat3(skin) * nrm;
    }
    // the instance matrix places the copy, uModel keeps the space change of
    // the mesh, so the copy is placed after the mesh has been brought upright
    mat4 model = uInstanced != 0 ? aInstance * uModel : uModel;
    vec4 world = model * pos;
    vNormal = mat3(model) * nrm;
    vUv = aUv;
    vWorld = world.xyz;
    vInstanceId = aInstanceId;
    gl_Position = uViewProj * world;
    // the selection hull grows along the projected normal and scales with w, so
    // its border keeps the same pixel width whatever the distance
    vec2 grow = (uViewProj * vec4(vNormal, 0.0)).xy;
    float len = length(grow);
    if (len > 1e-6) {
        gl_Position.xy += grow / len * uOutline * gl_Position.w;
    }
}
