#pragma once

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Synthetic geometry packs for the unit tests. Records are built element by
// element so that a test can bend one value and leave everything else valid.
namespace th::test {

/// Position 12 + normal 12 + uv 8 + two bone indices + one weight + tangent 16.
inline constexpr u32 kSkinnedStride = 51;
/// The same vertex without the bone columns.
inline constexpr u32 kRigidStride = 48;
/// The rigid vertex with the four byte colour element in front of the tangent.
inline constexpr u32 kColoredRigidStride = 52;
/// Position 12 + normal 12 + uv 8 + three bone indices + two weights + tangent
/// 16: the wider of the two bone column shapes of the game.
inline constexpr u32 kGameSkinnedStride = 53;
inline constexpr i32 kVertexCount = 3;

inline Bytes u8Bytes(u8 value)
{
    ByteWriter w;
    w.u8v(value);
    return w.take();
}

inline Bytes i32Bytes(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

inline Bytes i32ArrayBytes(const std::vector<i32>& values)
{
    ByteWriter w;
    for (i32 value : values) {
        w.i32v(value);
    }
    return w.take();
}

/// Declaration element: usage index, stream, usage, type.
inline void element(ByteWriter& w, u8 usageIndex, u8 stream, u8 usage, u8 type)
{
    w.u8v(usageIndex);
    w.u8v(stream);
    w.u8v(usage);
    w.u8v(type);
}

/// `gameBoneColumns` writes five bone columns (three indices, two weights)
/// instead of three (two and one). Both shapes occur in the installation, on
/// 1332 and 62 skinned meshes; the last weight is never stored. `color` adds
/// the four byte colour element in front of the tangent.
inline Bytes declarationBytes(bool skinned, bool gameBoneColumns = false, bool color = false)
{
    ByteWriter w;
    element(w, 0, 0, 1, 2); // position
    element(w, 0, 0, 4, 2); // normal
    element(w, 0, 0, 5, 1); // uv
    if (skinned) {
        element(w, 0, 0, 11, 4); // bone index 0
        element(w, 1, 0, 11, 4); // bone index 1
        if (gameBoneColumns) {
            element(w, 2, 0, 11, 4); // bone index 2
        }
        element(w, 0, 1, 10, 7); // bone weight 0, the last weight is implied
        if (gameBoneColumns) {
            element(w, 1, 1, 10, 7); // bone weight 1
        }
    }
    if (color) {
        element(w, 0, 0, 6, 15); // colour
    }
    element(w, 0, 0, 9, 3); // tangent
    return w.take();
}

/// `kind` is the first byte of the declaration, 1 on all but 119 meshes.
inline ListBuilder declarationBlock(i32 stride, bool skinned, bool gameBoneColumns = false, bool color = false,
                                    u8 kind = 1)
{
    const Bytes elements = declarationBytes(skinned, gameBoneColumns, color);
    ListBuilder block;
    block.add(20, u8Bytes(kind));
    block.add(21, i32Bytes(stride));
    block.add(22, i32Bytes(static_cast<i32>(elements.size() / 4)));
    block.add(23, elements);
    return block;
}

/// Colour bytes of vertex `i` in file order: blue, green, red, alpha.
inline u8 vertexColorByte(i32 i, int channel)
{
    return channel == 3 ? static_cast<u8>(255) : static_cast<u8>(11 + 10 * channel + i);
}

/// Vertices in declaration order; values differ per vertex so a wrong offset
/// cannot pass unnoticed.
inline Bytes vertexBytes(i32 count, bool skinned, bool color = false)
{
    ByteWriter w;
    for (i32 i = 0; i < count; ++i) {
        const f32 f = static_cast<f32>(i);
        w.f32v(f);
        w.f32v(f + 0.5f);
        w.f32v(f + 1.0f); // position
        w.f32v(0);
        w.f32v(1);
        w.f32v(0); // normal
        w.f32v(f * 0.25f);
        w.f32v(0.5f); // uv
        if (skinned) {
            w.u8v(static_cast<u8>(1 + i)); // bone index 0
            w.u8v(static_cast<u8>(4 + i)); // bone index 1
            w.u8v(64);                     // bone weight 0
        }
        if (color) {
            for (int channel = 0; channel < 4; ++channel) {
                w.u8v(vertexColorByte(i, channel));
            }
        }
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(-1); // tangent
    }
    return w.take();
}

inline ListBuilder vertexBlock(i32 declaredCount, i32 storedCount, i32 stride, bool skinned, bool color = false,
                               u8 kind = 1)
{
    ListBuilder block;
    block.addList(20, declarationBlock(stride, skinned, false, color, kind));
    block.add(21, i32Bytes(declaredCount));
    block.add(22, vertexBytes(storedCount, skinned, color));
    return block;
}

inline ListBuilder indexBlock(u8 primitive, const std::vector<u16>& indices)
{
    ByteWriter data;
    for (u16 index : indices) {
        data.u16v(index);
    }
    ListBuilder block;
    block.add(20, u8Bytes(primitive));
    block.add(21, i32Bytes(static_cast<i32>(indices.size())));
    block.add(22, data.buffer());
    return block;
}

/// Element 13 with the inverse bind matrices only, the shape a skinned mesh has.
inline Bytes obbBytes(f32 centerX, f32 centerY, f32 centerZ);

/// Element 13: the inverse bind matrices (24) and, when `localNodes` is not
/// zero, that many local nodes (20 the root, 21/22 the nodes, 23 the node of
/// the mesh) in one chain parent -> child, the first `matrices` of them
/// carrying a bind matrix and a bone box (25) each. `nodeTurn` gives the root
/// node the quarter turn of skin space, (x, y, z) -> (x, -z, y), as its
/// matrix, the way the records of the game hang a prop on a bone.
inline ListBuilder skinBlock(i32 matrices, i32 localNodes = 0, bool nodeTurn = false)
{
    ByteWriter data;
    for (i32 i = 0; i < matrices; ++i) {
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                data.f32v(row == col ? 1.0f : static_cast<f32>(i));
            }
        }
    }
    ListBuilder inner;
    inner.add(21, i32Bytes(matrices));
    inner.add(22, data.buffer());

    ListBuilder block;
    if (localNodes > 0) {
        block.add(20, i32Bytes(0));
        block.add(21, i32Bytes(localNodes));
        ByteWriter nodes;
        for (i32 i = 0; i < localNodes; ++i) {
            const std::string name = "node" + std::to_string(i);
            for (u64 k = 0; k < 32; ++k) {
                nodes.u8v(k < name.size() ? static_cast<u8>(name[k]) : 0);
            }
            for (int row = 0; row < 4; ++row) {
                for (int col = 0; col < 4; ++col) {
                    f32 value = row == col ? 1.0f : 0.0f;
                    if (nodeTurn && i == 0 && (row == 1 || row == 2)) {
                        // rows 1 and 2 of the quarter turn: (0, 0, 1) and (0, -1, 0)
                        value = (row == 1 && col == 2) ? 1.0f : ((row == 2 && col == 1) ? -1.0f : 0.0f);
                    }
                    nodes.f32v(value);
                }
            }
            for (int k = 0; k < 3; ++k) {
                nodes.f32v(1.0f); // scale
            }
            nodes.f32v(static_cast<f32>(i)); // translation
            nodes.f32v(0.0f);
            nodes.f32v(0.0f);
            nodes.f32v(0.0f); // quaternion
            nodes.f32v(0.0f);
            nodes.f32v(0.0f);
            nodes.f32v(1.0f);
            nodes.i32v(i < matrices ? i : -1);           // bind matrix
            nodes.i32v(i < matrices ? i : -1);           // bone box
            nodes.i32v(i - 1);                           // parent
            nodes.i32v(-1);                              // next sibling
            nodes.i32v(i + 1 < localNodes ? i + 1 : -1); // first child
            nodes.i32v(i + 1 < localNodes ? 0 : 1);      // flag
        }
        block.add(22, nodes.buffer());
        block.add(23, i32Bytes(localNodes - 1));
    }
    block.addList(24, inner);
    if (localNodes > 0) {
        ByteWriter boxes;
        for (i32 i = 0; i < matrices; ++i) {
            const Bytes box = obbBytes(static_cast<f32>(i), 0.0f, 0.0f);
            boxes.bytes(ByteSpan(box));
        }
        ListBuilder boneBoxes;
        boneBoxes.add(21, i32Bytes(matrices));
        boneBoxes.add(22, boxes.buffer());
        block.addList(25, boneBoxes);
    }
    return block;
}

/// Element 15 over `triangles` triangles: one node is a lone leaf holding
/// them all; three are a root whose two leaves split them in half. The order
/// is the identity, or reversed when `shuffled`.
inline ListBuilder bvhBlock(int nodeCount, i32 triangles, bool shuffled)
{
    ByteWriter nodes;
    const auto node = [&nodes](f32 centerX, u16 first, u16 second) {
        const Bytes box = obbBytes(centerX, 0.0f, 0.0f);
        nodes.bytes(ByteSpan(box));
        nodes.u16v(first);
        nodes.u16v(second);
    };
    const u16 all = static_cast<u16>(triangles);
    if (nodeCount == 1) {
        node(0.0f, 0, static_cast<u16>(0x8000u | all));
    } else {
        const u16 half = static_cast<u16>(all / 2);
        node(0.0f, 1, 2);
        node(-1.0f, 0, static_cast<u16>(0x8000u | half));
        node(1.0f, half, static_cast<u16>(0x8000u | (all - half)));
    }
    ByteWriter order;
    for (i32 i = 0; i < triangles; ++i) {
        order.u16v(static_cast<u16>(shuffled ? triangles - 1 - i : i));
    }
    ListBuilder inner;
    inner.add(22, i32Bytes(triangles));
    inner.add(23, order.buffer());
    ListBuilder block;
    block.add(20, i32Bytes(nodeCount));
    block.add(21, nodes.buffer());
    block.addList(22, inner);
    return block;
}

/// Axis aligned box of half sizes (2, 3, 4) around the given centre.
inline Bytes obbBytes(f32 centerX, f32 centerY, f32 centerZ)
{
    ByteWriter w;
    w.f32v(1);
    w.f32v(0);
    w.f32v(0);
    w.f32v(0);
    w.f32v(1);
    w.f32v(0);
    w.f32v(0);
    w.f32v(0);
    w.f32v(1); // axes
    w.f32v(2);
    w.f32v(3);
    w.f32v(4); // half sizes
    w.f32v(centerX);
    w.f32v(centerY);
    w.f32v(centerZ); // centre
    return w.take();
}

inline ListBuilder referenceBlock(std::string_view chunk, std::string_view name)
{
    ListBuilder block;
    block.add(20, chunk);
    block.add(21, name);
    return block;
}

/// Wrapped record block: a list whose element 1 holds the records, the shape
/// fields 30 and 35 of a model use.
inline ListBuilder wrappedRecords(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (size_t i = 0; i < records.size(); ++i) {
        inner.add(static_cast<u32>(i), records[i]);
    }
    ListBuilder outer;
    outer.addList(1, inner);
    return outer;
}

inline Bytes recordBytes(const std::array<u8, 4>& flag, const ListBuilder& fields)
{
    ByteWriter w;
    w.bytes(flag.data(), flag.size());
    w.bytes(fields.build());
    return w.take();
}

struct MeshOptions
{
    std::string chunk = "[TEST]MESH\\1";
    std::string name = "Synthetic";
    bool skinned = true;
    i32 matrices = 2; // element 13 is left out when this is zero
    i32 declaredVertices = kVertexCount;
    i32 storedVertices = kVertexCount;
    i32 stride = static_cast<i32>(kSkinnedStride);
    u8 primitive = 1;
    std::vector<u16> indices{0, 1, 2};
    f32 boundsCenter[3] = {10.0f, 11.0f, 12.0f};
    f32 gameBoundsCenter[3] = {20.0f, 21.0f, 22.0f};
    bool hasMaterial = true; // element 18 is left out when this is false
    std::string materialChunk = "[TEST]MAT\\0";
    /// Element 15: 0 leaves it out, 1 writes a lone leaf, 3 a root with two
    /// leaves; `bvhShuffled` reverses the triangle order.
    int bvhNodes = 0;
    bool bvhShuffled = false;
    /// Field 50: one box per centre x, left out when empty.
    std::vector<f32> boxCenters;
    /// Field 51, written when the radius is above zero.
    f32 sphere[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    /// Element 13: that many local nodes in one chain, none by default.
    i32 localNodes = 0;
    /// The root of the chain carries the quarter turn of skin space.
    bool nodeTurn = false;
    /// The colour element, four bytes in front of the tangent; the stride
    /// has to grow by four with it.
    bool color = false;
    /// First byte of the declaration.
    u8 declarationKind = 1;
};

inline Bytes meshRecord(const MeshOptions& options)
{
    ListBuilder geometry;
    geometry.addList(10, indexBlock(options.primitive, options.indices));
    geometry.addList(11, vertexBlock(options.declaredVertices, options.storedVertices, options.stride, options.skinned,
                                     options.color, options.declarationKind));
    if (options.matrices > 0 || options.localNodes > 0) {
        geometry.addList(13, skinBlock(options.matrices, options.localNodes, options.nodeTurn));
    }
    geometry.add(14, obbBytes(options.boundsCenter[0], options.boundsCenter[1], options.boundsCenter[2]));
    if (options.bvhNodes > 0) {
        geometry.addList(15,
                         bvhBlock(options.bvhNodes, static_cast<i32>(options.indices.size() / 3), options.bvhShuffled));
    }
    geometry.add(16, obbBytes(options.gameBoundsCenter[0], options.gameBoundsCenter[1], options.gameBoundsCenter[2]));
    if (options.hasMaterial) {
        geometry.addList(18, referenceBlock(options.materialChunk, "Stone"));
    }

    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    record.add(19, i32Bytes(-1));
    record.addList(1, geometry);
    if (!options.boxCenters.empty()) {
        ByteWriter boxes;
        for (const f32 centerX : options.boxCenters) {
            const Bytes box = obbBytes(centerX, 0.0f, 0.0f);
            boxes.bytes(ByteSpan(box));
        }
        ListBuilder array;
        array.add(21, i32Bytes(static_cast<i32>(options.boxCenters.size())));
        array.add(22, boxes.buffer());
        record.addList(50, array);
    }
    if (options.sphere[3] > 0.0f) {
        ByteWriter sphere;
        for (const f32 value : options.sphere) {
            sphere.f32v(value);
        }
        record.add(51, sphere.buffer());
    }
    return recordBytes({53, 0, 65, 0}, record);
}

/// One bone of a synthetic skeleton. The matrix is the identity rotation with
/// the translation in the last row, the way the files compose it.
struct BoneSpec
{
    std::string name = "Bone";
    f32 translation[3] = {0, 0, 0};
    i32 skinId = -1;
    i32 parent = -1;
    i32 sibling = -1;
    i32 child = -1;
    i32 tail = 0; // the fifth i32, always zero in the files
    /// A scale baked into the matrix, the quaternion then written with that
    /// length instead of one: the shape of the 14 bones of the game whose
    /// quaternion is not unit.
    f32 scale = 1.0f;
};

inline Bytes boneBytes(const BoneSpec& bone)
{
    ByteWriter w;
    w.fixedString(bone.name, 32);
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            if (row == 3 && col < 3) {
                w.f32v(bone.translation[col]);
            } else if (row == col && row < 3) {
                w.f32v(bone.scale);
            } else {
                w.f32v(row == col ? 1.0f : 0.0f);
            }
        }
    }
    w.f32v(0);
    w.f32v(0);
    w.f32v(0);
    w.f32v(bone.scale); // the identity quaternion, or a non unit one on a scaled bone
    w.f32v(bone.translation[0]);
    w.f32v(bone.translation[1]);
    w.f32v(bone.translation[2]);
    w.i32v(bone.skinId);
    w.i32v(bone.parent);
    w.i32v(bone.sibling);
    w.i32v(bone.child);
    w.i32v(bone.tail);
    return w.take();
}

/// A chain of `count` bones: each one hangs off the previous, skin ids 0..n-1.
inline std::vector<BoneSpec> boneChain(i32 count)
{
    std::vector<BoneSpec> bones;
    for (i32 i = 0; i < count; ++i) {
        BoneSpec bone;
        bone.name = "Bone" + std::to_string(i);
        bone.translation[0] = static_cast<f32>(i);
        bone.translation[1] = static_cast<f32>(i) + 0.5f;
        bone.skinId = i;
        bone.parent = i - 1;
        bone.child = i + 1 < count ? i + 1 : -1;
        bones.push_back(bone);
    }
    return bones;
}

/// One mesh slot of a synthetic model: the reference of field 30 and the bone
/// map of field 35 that belongs to it.
struct MeshSlot
{
    std::string chunk = "[]MESH\\1";
    std::string name = "Slot";
    std::string materialChunk = "[]MAT\\0";
    std::vector<i32> skinIds;
};

struct ModelOptions
{
    std::string chunk = "[TEST]OBJ\\0";
    std::string name = "Synthetic Model";
    std::vector<MeshSlot> slots;
    std::vector<BoneSpec> bones;              // empty leaves field 33 empty: a model without a skeleton
    i32 declaredBones = -1;                   // -1 declares the true count; anything else lies
    i32 bonePadding = 0;                      // extra bytes after the bones, breaking the 144 byte grid
    bool dropLastMap = false;                 // one bone map short, which no model of the game is
    std::vector<std::string> animationChunks; // field 36 references
    /// Field 37: the four floats written, or the 0xED filler of the records
    /// the exporter left uninitialised.
    f32 sphere[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool sphereFiller = false;
};

inline Bytes modelRecord(const ModelOptions& options)
{
    std::vector<Bytes> references;
    std::vector<Bytes> maps;
    for (const MeshSlot& slot : options.slots) {
        ListBuilder reference;
        reference.addList(31, referenceBlock(slot.chunk, slot.name));
        reference.addList(33, referenceBlock(slot.materialChunk, "Material"));
        references.push_back(recordBytes({103, 0, 65, 0}, reference));

        ListBuilder map;
        if (!slot.skinIds.empty()) {
            map.add(22, i32Bytes(static_cast<i32>(slot.skinIds.size())));
            map.add(23, i32ArrayBytes(slot.skinIds));
        }
        maps.push_back(recordBytes({160, 0, 65, 0}, map));
    }
    if (options.dropLastMap && !maps.empty()) {
        maps.pop_back();
    }

    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    record.add(19, i32Bytes(-1));
    record.addList(30, wrappedRecords(references));

    ByteWriter scale;
    scale.f32v(2);
    scale.f32v(3);
    scale.f32v(4);
    record.add(32, scale.buffer());

    if (options.bones.empty()) {
        record.add(33, u8Bytes(0)); // the empty list a model without a skeleton carries
    } else {
        ByteWriter bones;
        for (const BoneSpec& bone : options.bones) {
            bones.bytes(boneBytes(bone));
        }
        for (i32 i = 0; i < options.bonePadding; ++i) {
            bones.u8v(0);
        }
        const i32 declared =
            options.declaredBones >= 0 ? options.declaredBones : static_cast<i32>(options.bones.size());
        ListBuilder skeleton;
        skeleton.add(20, i32Bytes(0));
        skeleton.add(21, i32Bytes(declared));
        skeleton.add(22, bones.buffer());
        record.addList(33, skeleton);
    }

    record.add(34, obbBytes(1.0f, 2.0f, 3.0f));
    record.addList(35, wrappedRecords(maps));
    ByteWriter sphere;
    for (int i = 0; i < 4; ++i) {
        if (options.sphereFiller) {
            for (int k = 0; k < 4; ++k) {
                sphere.u8v(0xED);
            }
        } else {
            sphere.f32v(options.sphere[i]);
        }
    }
    record.add(37, sphere.buffer());

    if (!options.animationChunks.empty()) {
        ListBuilder clips;
        for (const std::string& chunk : options.animationChunks) {
            clips.add(20, chunk);
            clips.add(21, std::string_view{"Clip"});
        }
        record.addList(36, clips);
    }
    return recordBytes({75, 0, 65, 0}, record);
}

/// One texture slot of a synthetic material, written under `field`.
struct MaterialSlotSpec
{
    u32 field = 30;
    std::string chunk = "[]TX\\0";
    std::string name = "Colour.dds";
    bool nameOnly = false; // one slot of the game stores the name without a chunk
};

struct MaterialScalarSpec
{
    u32 field = 47;
    f32 value = 8.0f;
};

struct MaterialOptions
{
    std::string chunk = "[TEST]MAT\\0";
    std::string name = "Synthetic Material";
    u8 shaderClass = 36;
    bool hasFlags = true; // 852 materials of the game carry no field 40
    u8 flags = 0x7f;
    std::vector<MaterialSlotSpec> slots;
    std::vector<MaterialScalarSpec> scalars;
    std::vector<u32> emptySlots; // fields holding the one byte empty list
    u8 emptyByte = 0;            // anything else makes that list malformed
};

inline Bytes textureRecord(std::string_view chunk, std::string_view name,
                           const std::array<u8, 4>& flag = {61, 0, 65, 0})
{
    ListBuilder record;
    record.add(20, chunk);
    record.add(21, name);
    record.add(19, i32Bytes(-1));
    return recordBytes(flag, record);
}

inline Bytes materialRecord(const MaterialOptions& options)
{
    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    if (options.hasFlags) {
        record.add(40, u8Bytes(options.flags));
    }
    for (const MaterialSlotSpec& slot : options.slots) {
        ListBuilder block;
        if (!slot.nameOnly) {
            block.add(20, slot.chunk);
        }
        block.add(21, slot.name);
        record.addList(slot.field, block);
    }
    for (const MaterialScalarSpec& scalar : options.scalars) {
        ByteWriter value;
        value.f32v(scalar.value);
        record.add(scalar.field, value.buffer());
    }
    for (const u32 field : options.emptySlots) {
        record.add(field, u8Bytes(options.emptyByte));
    }
    record.add(19, i32Bytes(-1));
    record.add(1, u8Bytes(0));
    return recordBytes({options.shaderClass, 6, 65, 0}, record);
}

/// One rotation frame of a synthetic track: the packed i16 triple and the
/// sign the restored w component is meant to carry.
struct RotationFrame
{
    i16 x = 0;
    i16 y = 0;
    i16 z = 0;
    bool negativeW = false;
};

struct PositionSpec
{
    u32 timeUs = 0;
    f32 x = 0;
    f32 y = 0;
    f32 z = 0;
};

struct TrackOptions
{
    std::string bone = "Bone0";
    u64 durationUs = 800000;
    f32 framesPerUs = 1.5e-5f;
    bool dropScale = false; // empty scale blocks, the shape of the degenerate single frame tracks
    std::vector<PositionSpec> positions;
    i32 declaredPositions = -1; // -1 declares the true count; anything else lies
    std::vector<RotationFrame> rotations;
    i32 declaredRotations = -1;
    i32 rotationPadding = 0; // extra bytes after the frames, off the six byte grid
    i32 signBytes = -1;      // -1 stores ceil(frames / 8) bytes
};

/// The {20: f32} block that carries the frame scale of a track.
inline ListBuilder scaleBlock(f32 framesPerUs)
{
    ByteWriter value;
    value.f32v(framesPerUs);
    ListBuilder block;
    block.add(20, value.buffer());
    return block;
}

inline Bytes trackRecord(const TrackOptions& options)
{
    ListBuilder record;
    record.add(20, options.bone);
    ByteWriter duration;
    duration.u64v(options.durationUs);
    record.add(21, duration.buffer());
    if (options.dropScale) {
        record.addList(22, ListBuilder());
        record.addList(23, ListBuilder());
    } else {
        record.addList(22, scaleBlock(options.framesPerUs));
        record.addList(23, scaleBlock(options.framesPerUs));
    }

    ListBuilder positions;
    if (!options.dropScale) {
        ByteWriter value;
        value.f32v(options.framesPerUs);
        positions.add(20, value.buffer());
    }
    if (!options.positions.empty() || options.declaredPositions >= 0) {
        const i32 declared =
            options.declaredPositions >= 0 ? options.declaredPositions : static_cast<i32>(options.positions.size());
        positions.add(21, i32Bytes(declared));
        ByteWriter keys;
        for (const PositionSpec& key : options.positions) {
            keys.u32v(key.timeUs);
            keys.f32v(key.x);
            keys.f32v(key.y);
            keys.f32v(key.z);
        }
        positions.add(22, keys.buffer());
    }
    record.addList(24, positions);

    ListBuilder rotations;
    if (!options.dropScale) {
        ByteWriter value;
        value.f32v(options.framesPerUs);
        rotations.add(20, value.buffer());
    }
    if (!options.rotations.empty() || options.declaredRotations >= 0) {
        const i32 declared =
            options.declaredRotations >= 0 ? options.declaredRotations : static_cast<i32>(options.rotations.size());
        ByteWriter data;
        Bytes signs((options.rotations.size() + 7) / 8, 0);
        for (size_t i = 0; i < options.rotations.size(); ++i) {
            const RotationFrame& frame = options.rotations[i];
            data.i16v(frame.x);
            data.i16v(frame.y);
            data.i16v(frame.z);
            if (frame.negativeW) {
                // LSB first, the order the files use
                signs[i >> 3] = static_cast<u8>(signs[i >> 3] | (1u << (i & 7)));
            }
        }
        for (i32 i = 0; i < options.rotationPadding; ++i) {
            data.u8v(0);
        }
        if (options.signBytes >= 0) {
            signs.resize(static_cast<size_t>(options.signBytes), 0);
        }
        ListBuilder frames;
        frames.add(22, i32Bytes(declared));
        frames.add(23, data.buffer());
        frames.add(24, signs);
        rotations.addList(21, frames);
    }
    record.addList(25, rotations);
    return recordBytes({7, 0, 65, 0}, record);
}

struct AnimationOptions
{
    std::string chunk = "[TEST]ANIM\\1";
    std::string name = "Synthetic Clip";
    u64 durationUs = 800000;
    bool hasFps = true; // 96 records of the game store no fps field
    f32 fps = 15.0f;
    std::vector<TrackOptions> tracks;
};

inline Bytes animationRecord(const AnimationOptions& options)
{
    std::vector<Bytes> tracks;
    for (const TrackOptions& track : options.tracks) {
        tracks.push_back(trackRecord(track));
    }

    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    if (options.hasFps) {
        ByteWriter fps;
        fps.f32v(options.fps);
        record.add(30, fps.buffer());
    }
    ByteWriter duration;
    duration.u64v(options.durationUs);
    record.add(31, duration.buffer());
    record.add(19, i32Bytes(-1));

    ListBuilder block;
    block.addList(10, wrappedRecords(tracks));
    record.addList(1, block);
    return recordBytes({5, 0, 65, 0}, record);
}

inline Bytes packOf(const std::vector<Bytes>& records, std::string_view title)
{
    ListBuilder list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), records[i]);
    }

    ListBuilder item26;
    item26.addList(1, list);

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(0);
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

} // namespace th::test
