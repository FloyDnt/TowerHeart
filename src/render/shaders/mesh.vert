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
layout(location = 10) in vec3 aAnchor; // sprite sheets: the point the quad of the vertex expands around
layout(location = 11) in vec4 aColor; // the colour element, rgba; white where the mesh has none

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform int uInfluences; // bones blended per vertex: 0 (static), 2 or 3
uniform int uInstanced;  // the draw carries aInstance, uModel is its local part
uniform vec2 uOutline; // clip space silhouette growth, zero on a plain draw
// The draw is a sprite sheet: the anchor goes through the model matrix and
// the position is a corner offset in the plane of the sprite, x to the right
// and z upwards, laid along the axes of the camera so the quad faces the
// viewer. The game does the same with a rotation matrix it hands its Tree
// shader; the sheet keeps y for depth, which only moves the quad along the
// line of sight.
uniform int uSprite;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uCameraBack;

// One entry per palette slot, inverseBind * world of the named bone. The
// row-vector matrices went up with their bytes kept, so mat4 * vec4 here IS
// the row product vertex * matrix; the matrix stands left of the vector.
layout(std140, binding = 0) uniform BonePalette
{
    mat4 uBones[128];
};

out vec3 vNormal;
out vec2 vUv;
out vec4 vColor;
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
    if (uSprite != 0) {
        vec4 anchor = model * vec4(aAnchor, 1.0);
        world = vec4(anchor.xyz + uCameraRight * aPosition.x + uCameraUp * aPosition.z + uCameraBack * aPosition.y,
                     1.0);
        vNormal = uCameraBack;
    }
    vUv = aUv;
    vColor = aColor;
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
