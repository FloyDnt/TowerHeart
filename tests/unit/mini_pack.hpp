#pragma once

#include "image_builders.hpp"

#include <th/geometry/model.hpp>

#include <string>
#include <string_view>
#include <vector>

// One self contained pack that carries a whole model: a skinned mesh, a three
// bone skeleton, a two frame clip and a material naming a BC1 texture. Every
// number is exact in float, so a test may check poses and skinned positions
// bit for bit; the renderer tests use the same pack to draw a model without a
// single file of the game.
namespace th::test {

/// Declaration + one vertex block written by hand instead of `vertexBlock`,
/// so each vertex can carry the exact position and bone weight the hand
/// computed answers of the tests assume.
struct SkinVertex
{
    f32 position[3];
    u8 boneIndex; // full weight on this palette entry, the other two unused
};

inline Bytes vertexBufferBytes(const std::vector<SkinVertex>& vertices)
{
    ByteWriter w;
    for (const SkinVertex& v : vertices) {
        w.f32v(v.position[0]);
        w.f32v(v.position[1]);
        w.f32v(v.position[2]); // position
        w.f32v(0);
        w.f32v(1);
        w.f32v(0); // normal, flat and unused
        w.f32v(0);
        w.f32v(0); // uv, the texture is a single colour
        w.u8v(v.boneIndex);
        w.u8v(0);
        w.u8v(0); // three bone indices, as the records of the game carry them
        w.u8v(255);
        w.u8v(0); // two weights: all of it on the first index, the third implied
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(0); // tangent, unused
    }
    return w.take();
}

/// Element 13 of the mesh: one identity matrix per palette entry, so the
/// skinned position of a vertex is exactly the world matrix of its bone.
inline ListBuilder identityBindBlock(i32 count)
{
    ByteWriter data;
    for (i32 i = 0; i < count; ++i) {
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                data.f32v(row == col ? 1.0f : 0.0f);
            }
        }
    }
    ListBuilder inner;
    inner.add(21, i32Bytes(count));
    inner.add(22, data.buffer());
    ListBuilder block;
    block.addList(24, inner);
    return block;
}

/// The mesh record: three vertices, one per bone of the skeleton below, a
/// triangle over them and a material reference that still needs the "[]"
/// namespace substituted, the case `mesh_tests.cpp` leaves untested otherwise.
/// The triangle spans the bones, so a pose visibly moves it.
inline Bytes skinMeshRecord()
{
    const std::vector<SkinVertex> vertices{
        {{5.0f, 0.0f, 0.0f}, 0}, // rides the root
        {{1.0f, 0.0f, 0.0f}, 1}, // rides the mid bone, which the clip turns
        {{0.0f, 1.0f, 0.0f}, 2}, // rides the tip
    };
    const Bytes vertexBytes = vertexBufferBytes(vertices);

    ListBuilder vertexBlock;
    vertexBlock.addList(20, declarationBlock(static_cast<i32>(kGameSkinnedStride), true, true));
    vertexBlock.add(21, i32Bytes(static_cast<i32>(vertices.size())));
    vertexBlock.add(22, vertexBytes);

    ListBuilder geometry;
    geometry.addList(10, indexBlock(1, {0, 1, 2}));
    geometry.addList(11, vertexBlock);
    geometry.addList(13, identityBindBlock(3));
    geometry.add(14, obbBytes(0, 0, 0));
    geometry.add(16, obbBytes(0, 0, 0));
    geometry.addList(18, referenceBlock("[]MAT\\0", "Material"));

    ListBuilder record;
    record.add(20, std::string_view{"[TEST]MESH\\1"});
    record.add(21, std::string_view{"Body"});
    record.add(19, i32Bytes(-1));
    record.addList(1, geometry);
    return recordBytes({53, 0, 65, 0}, record);
}

/// A single BC1 block: an opaque red to blue ramp. The pixel math is covered
/// elsewhere; here the chain only has to resolve and decode.
inline Bytes bc1Block()
{
    ByteWriter w;
    w.u16v(0xF800); // c0: red
    w.u16v(0x001F); // c1: blue
    w.u32v(0);      // every texel picks c0
    return w.take();
}

inline Bytes diffuseTextureRecord()
{
    TextureOptions options;
    options.chunk = "[TEST]TX\\0";
    options.name = "Colour.dds";
    options.levels = {LevelSpec{4, 4, kCodeDxt1, bc1Block()}};
    return pixelTextureRecord(options);
}

/// Three bones ten units apart along X, identity rest rotation, so the rest
/// world matrices are plain translations and the frame world matrices below
/// come out exact once the mid bone spins 180 degrees around Z.
inline std::vector<BoneSpec> chainSkeleton()
{
    BoneSpec root;
    root.name = "Root";
    root.skinId = 0;
    root.child = 1;

    BoneSpec mid;
    mid.name = "Mid";
    mid.translation[0] = 10.0f;
    mid.skinId = 1;
    mid.parent = 0;
    mid.child = 2;

    BoneSpec tip;
    tip.name = "Tip";
    tip.translation[0] = 10.0f;
    tip.skinId = 2;
    tip.parent = 1;

    return {root, mid, tip};
}

/// Two rotation frames on the mid bone: identity, then 180 degrees around Z
/// (z = 32767, w = 0), both exactly representable, at 10 fps. No position
/// keys: the bone keeps its rest translation throughout.
inline Bytes clipAnimationRecord()
{
    TrackOptions mid;
    mid.bone = "Mid";
    mid.durationUs = 100000;
    mid.framesPerUs = 1e-5f;
    mid.rotations = {{0, 0, 0, false}, {0, 0, 32767, false}};

    AnimationOptions clip;
    clip.chunk = "[TEST]ANIM\\1";
    clip.name = "Turn";
    clip.durationUs = 100000;
    clip.fps = 10.0f;
    clip.tracks = {mid};
    return animationRecord(clip);
}

inline Bytes modelRecordBytes()
{
    MeshSlot body;
    body.chunk = "[]MESH\\1";
    body.name = "Body";
    body.materialChunk = "[]MAT\\0";
    body.skinIds = {0, 1, 2};

    ModelOptions model;
    model.slots = {body};
    model.bones = chainSkeleton();
    model.animationChunks = {"[]ANIM\\1"};
    return modelRecord(model);
}

inline MaterialOptions diffuseMaterial()
{
    MaterialOptions material;
    material.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};
    return material;
}

inline Bytes miniPack()
{
    return packOf({skinMeshRecord(), diffuseTextureRecord(), materialRecord(diffuseMaterial()), modelRecordBytes(),
                   clipAnimationRecord()},
                  "Mini Pack");
}

} // namespace th::test
