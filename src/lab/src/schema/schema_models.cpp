#include "tables.hpp"

// Models, meshes, skeletons and animations: the four classes of the main
// asset list that carry geometry, and the records nested in them.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kModel[] = {
    {"1", "payload", FieldType::Empty, "Always empty: a model keeps no payload of its own.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]OBJ\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the model.", Confidence::Fact, true},
    {"30", "meshRefs", FieldType::Records, "Mesh references, one record per drawn part.", Confidence::Fact, true},
    {"32", "scale", FieldType::Vec3, "Scale of the model; (1,1,1) on all but 54 records.", Confidence::Fact, true},
    {"33", "skeleton", FieldType::List, "Bones of the model; an empty list on a model without one.", Confidence::Fact,
     true},
    {"33/21", "boneCount", FieldType::Int32, "Number of bones in the table that follows.", Confidence::Fact},
    {"33/22", "bones", FieldType::Bytes,
     "Bone table, 144 bytes each: name, local matrix, quaternion, translation and five links.", Confidence::Fact},
    {"34", "boundingBox", FieldType::Box, "Oriented box of the model.", Confidence::Fact, true},
    {"35", "boneMaps", FieldType::Records, "One bone map per mesh reference; an empty record means no map.",
     Confidence::Fact, true},
    {"36", "animationRefs", FieldType::List, "References to animation records: repeating chunk and name pairs.",
     Confidence::Fact, true},
    {"37", "volumeSphere", FieldType::Sphere,
     "The sphere of field 51 of the mesh that carries the volumes of field 50, copied byte for byte on 3 859 of "
     "the 3 916 models with such a mesh. The other 3 825 records hold what the exporter left in the bytes: the "
     "0xED filler on 1 023 of all 7 741, zeros on 450, fragments of strings (Transform, Main, mesh names) on 487 "
     "and stale numbers on the rest, so only a value a mesh of the model stores is a sphere.",
     Confidence::Fact, true},
};

constexpr FieldEntry kMeshRef[] = {
    {"31", "mesh", FieldType::Ref, "Reference to the mesh record: chunk and name.", Confidence::Fact, true},
    {"33", "material", FieldType::Ref, "Reference to the material record; empty when the mesh names its own.",
     Confidence::Fact, true},
    {"34", "extraRef", FieldType::List,
     "A third reference block, the empty list on 22 477 of the 26 603 references. Where it is filled, its chunk "
     "(20) and name (21) are always empty lists, so what it would name is not established; 113 references add "
     "a number 22 instead, 0.3 on the heads of the female and peasant characters, 0.4 on peasant heads, 0.6, 2 "
     "and 5 once each.",
     Confidence::Hypothesis, true},
    {"34/20", "extraChunk", FieldType::List, "Always the empty list.", Confidence::Fact},
    {"34/21", "extraName", FieldType::List, "Always the empty list.", Confidence::Fact},
    {"34/22", "extraValue", FieldType::Float32,
     "A number on 113 references: 0.3 on 85, 0.4 on 25, 0.6, 2 and 5 once; all but three sit on character "
     "heads. Its meaning is not established.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kBoneMap[] = {
    {"22", "count", FieldType::Int32, "Number of entries; always the size of field 23 divided by four.",
     Confidence::Fact},
    {"23", "skinIds", FieldType::Ints, "Skin ids of the bones the mesh blends, in palette order.", Confidence::Fact},
};

constexpr FieldEntry kMesh[] = {
    {"1", "geometry", FieldType::List, "All geometry of the mesh.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MESH\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the mesh, the node it was authored as.", Confidence::Fact, true},
    {"50", "volumes", FieldType::List,
     "Oriented boxes on 3 832 meshes, one mesh of a model as a rule, 1 to 132 of them. They bound neither the mesh "
     "nor the posed model (every vertex inside the union on 479 of 3 916 models), so they are volumes placed "
     "beside the geometry; the executable names a TREMeshHitVolume and a TREOBBoxDataList, and the editor speaks "
     "of hit volumes, which is the hypothesis for what they are.",
     Confidence::Hypothesis},
    {"50/21", "volumeCount", FieldType::Int32, "Number of boxes.", Confidence::Fact},
    {"50/22", "volumeData", FieldType::Bytes, "The boxes, 60 bytes each: axes, half sizes, centre.", Confidence::Fact},
    {"51", "boundingSphere", FieldType::Sphere,
     "Centre and radius on the 3 832 meshes that carry field 50 (the sphere of the first box on 1 874 of them); "
     "zeros on 17 735 records and the 0xED filler on 5 099. The model carrying the mesh copies it into its "
     "field 37.",
     Confidence::Fact, true},
    {"1/10", "indices", FieldType::List, "Triangle indices of the mesh.", Confidence::Fact, true},
    {"1/10/20", "primitiveType", FieldType::Byte, "Always 1: a triangle list, the game holds no strips.",
     Confidence::Fact},
    {"1/10/21", "indexCount", FieldType::Int32, "Number of indices, always a multiple of three.", Confidence::Fact},
    {"1/10/22", "indexData", FieldType::Bytes, "The indices themselves, two bytes each.", Confidence::Fact},
    {"1/11", "vertices", FieldType::List, "Vertex declaration and the vertex buffer.", Confidence::Fact, true},
    {"1/11/20", "declaration", FieldType::List, "Layout of one vertex.", Confidence::Fact},
    {"1/11/20/20", "declarationFlag", FieldType::Byte,
     "1 on 26 547 meshes, 2 on 119: the 119 are the rigid props declaring position, normal and uv alone (chest "
     "lids, doors, levers, the fire basket, grass), 113 of them hanging on a local node, while 28 meshes of the "
     "same plain declaration carry a 1. Nothing else in the record separates the two; what the byte means is "
     "not established.",
     Confidence::Hypothesis},
    {"1/11/20/21", "vertexStride", FieldType::Int32, "Size of one vertex in bytes, the sum of the element sizes.",
     Confidence::Fact},
    {"1/11/20/22", "elementCount", FieldType::Int32, "Number of declaration elements.", Confidence::Fact},
    {"1/11/20/23", "elements", FieldType::Bytes,
     "Declaration elements, four bytes each: usage index, stream, usage and type. Usage 1 position, 4 normal, 5 "
     "uv, 6 colour (four bytes blue, green, red, alpha that the vertex programs multiply into the lit colour; "
     "22 887 meshes carry it, 11 902 of them all white), 9 tangent, 10 and 11 bone weights and indices, 13 the "
     "anchor of a sprite sheet.",
     Confidence::Fact},
    {"1/11/21", "vertexCount", FieldType::Int32, "Number of vertices.", Confidence::Fact},
    {"1/11/22", "vertexData", FieldType::Bytes,
     "The vertex buffer: one block per vertex, elements in declaration order.", Confidence::Fact},
    {"1/13", "skinData", FieldType::List, "Skin data of the mesh and the local nodes it was built from.",
     Confidence::Fact},
    {"1/13/20", "rootNode", FieldType::Int32,
     "Index of a root of the local node hierarchy (a node without a parent) on all 2 124 meshes that carry nodes; "
     "0 to 18.",
     Confidence::Fact},
    {"1/13/21", "localNodeCount", FieldType::Int32, "Number of local nodes.", Confidence::Fact},
    {"1/13/22", "localNodes", FieldType::Bytes,
     "Local nodes, 160 bytes each: char[32] name, f32[16] matrix, f32[3] scale, f32[3] translation, f32[4] "
     "quaternion, i32[6]: the index of the bind matrix of the node in 13.24 (exactly 0 .. M-1 over a mesh), the "
     "index of its box in 13.25 (0 .. K-1), parent, next sibling, first child, and a flag of 0 or 1.",
     Confidence::Fact},
    {"1/13/23", "meshNode", FieldType::Int32,
     "Index of the node the mesh hangs on, on 2 118 meshes: the vertices are stored in the space of that node, "
     "and the product of the node matrices up to the root drops them into the game space box of 1/16 on every "
     "mesh with nodes (the quarter turn of skin space on 1 568 of 2 124, a transform of its own on the rest). "
     "The node bears the name of the bone a one-entry bone map hangs the mesh on (662 pairs).",
     Confidence::Fact},
    {"1/13/24", "bindMatrices", FieldType::List, "Inverse bind matrices, one per entry of the bone map.",
     Confidence::Fact},
    {"1/13/24/21", "matrixCount", FieldType::Int32, "Number of bind matrices.", Confidence::Fact},
    {"1/13/24/22", "matrices", FieldType::Bytes, "The bind matrices, 64 bytes each.", Confidence::Fact},
    {"1/13/25", "boneBoxes", FieldType::List,
     "Oriented boxes of the bones of the palette, fewer than the matrices on 382 meshes: a node without a box "
     "carries -1 in the second link.",
     Confidence::Fact},
    {"1/13/25/21", "boxCount", FieldType::Int32, "Number of bone boxes.", Confidence::Fact},
    {"1/13/25/22", "boxData", FieldType::Bytes, "The bone boxes, 60 bytes each.", Confidence::Fact},
    {"1/14", "localBoundingBox", FieldType::Box, "Oriented box of the mesh in the space its vertex data lives in.",
     Confidence::Fact, true},
    {"1/15", "bvh", FieldType::List,
     "Bounding volume hierarchy over the triangles: a full binary tree of oriented boxes rooted at node 0, its "
     "root the box of element 14, its leaves ranges of a permutation of the triangles; on every mesh but one. "
     "Built for every mesh, leaf cards included, so what the game asks of it is not written in the files.",
     Confidence::Fact},
    {"1/15/20", "bvhNodeCount", FieldType::Int32, "Number of nodes, 2 * leaves - 1.", Confidence::Fact},
    {"1/15/21", "bvhNodes", FieldType::Bytes,
     "Nodes, 64 bytes each: a 60 byte box and a pair of u16 that is either two children, both after the node, or, "
     "when the high bit of the second is set, the start and length of a range of the triangle order.",
     Confidence::Fact},
    {"1/15/22", "triangleOrder", FieldType::List, "The triangle order the leaves address.", Confidence::Fact},
    {"1/15/22/22", "triangleCount", FieldType::Int32, "Number of triangles in the order.", Confidence::Fact},
    {"1/15/22/23", "triangleIndices", FieldType::Bytes,
     "A permutation of the triangle indices, two bytes each; the identity on 4 245 meshes.", Confidence::Fact},
    {"1/16", "boundingBox", FieldType::Box,
     "The same oriented box in game space: it holds the vertices once the world matrix of the local node of "
     "13.23 has placed them, on every mesh that carries nodes.",
     Confidence::Fact, true},
    {"1/17", "elementFlag", FieldType::Byte,
     "Always 1 where present, on 20 299 meshes; absent on 6 367, among them 110 of the 119 meshes with a "
     "declaration byte of 2. What it switches is not established.",
     Confidence::Hypothesis},
    {"1/18", "material", FieldType::Ref, "Material of the mesh itself: chunk and name.", Confidence::Fact},
    {"1/19", "texture", FieldType::Ref, "Direct reference to a texture record; five meshes carry it.",
     Confidence::Fact},
};

constexpr FieldEntry kAnimation[] = {
    {"1", "payload", FieldType::List, "Payload of the clip: the bone tracks, wrapped in item 10.", Confidence::Fact,
     true},
    {"1/10", "tracks", FieldType::Records, "The bone track records.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]ANIM\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the clip.", Confidence::Fact, true},
    {"30", "framesPerSecond", FieldType::Float32,
     "Frame rate of the clip, stored with rounding error (15.00015 for 15); 96 records leave it out.",
     Confidence::Fact},
    {"31", "duration", FieldType::UInt64, "Length of the clip in microseconds.", Confidence::Fact, true},
};

constexpr FieldEntry kTrack[] = {
    {"20", "boneName", FieldType::String, "Name of the bone the track drives.", Confidence::Fact, true},
    {"21", "duration", FieldType::UInt64, "Length of the track in microseconds; zero on a static track.",
     Confidence::Fact, true},
    {"22", "frameScale", FieldType::List,
     "Frames per microsecond, the frame rate over a million; an empty list on a static track.", Confidence::Fact, true},
    {"23", "frameScaleCopy", FieldType::List, "Second copy of the frame scale, the one the rotation block goes with.",
     Confidence::Fact, true},
    {"24", "positions", FieldType::List, "Position keys of the track.", Confidence::Fact, true},
    {"24/20", "positionScale", FieldType::Float32, "Frames per microsecond of the position keys.", Confidence::Fact},
    {"24/21", "positionCount", FieldType::Int32, "Number of position keys.", Confidence::Fact},
    {"24/22", "positionKeys", FieldType::Bytes,
     "Keys of 16 bytes: the time in microseconds and the three coordinates; the keys are sparse and read linearly.",
     Confidence::Fact},
    {"25", "rotations", FieldType::List, "Rotation frames of the track, one per frame.", Confidence::Fact, true},
    {"25/20", "rotationScale", FieldType::Float32, "Frames per microsecond of the rotation frames.", Confidence::Fact},
    {"25/21", "rotationBlock", FieldType::List, "The frames themselves.", Confidence::Fact},
    {"25/21/22", "frameCount", FieldType::Int32, "Number of rotation frames.", Confidence::Fact},
    {"25/21/23", "rotationFrames", FieldType::Bytes,
     "Three i16 per frame, x y z over 32767; the fourth component is rebuilt from them.", Confidence::Fact},
    {"25/21/24", "rotationSigns", FieldType::Bytes, "One bit per frame, the sign of the rebuilt component.",
     Confidence::Fact},
};

constexpr ClassSchema kClasses[] = {
    {"model", ClassFlag(75, 0, 65, 0), true, Scope::Pack, "The object a map places: mesh references and a skeleton.",
     kModel},
    {"meshRef", ClassFlag(103, 0, 65, 0), true, Scope::Pack, "One drawn part of a model: a mesh and its material.",
     kMeshRef, "model", "30/1/*"},
    {"boneMap", ClassFlag(160, 0, 65, 0), true, Scope::Pack,
     "Bone palette of one mesh reference: the skin ids its vertices index.", kBoneMap, "model", "35/1/*"},
    {"mesh", ClassFlag(53, 0, 65, 0), true, Scope::Pack, "Geometry of one drawn part.", kMesh},
    {"animation", ClassFlag(5, 0, 65, 0), true, Scope::Pack, "One animation clip: a bone track per animated bone.",
     kAnimation},
    {"track", ClassFlag(7, 0, 65, 0), true, Scope::Pack, "Positions and rotations of one bone over a clip.", kTrack,
     "animation", "1/10/1/*"},
};

} // namespace

std::span<const ClassSchema> models()
{
    return kClasses;
}

} // namespace th::lab::tables
