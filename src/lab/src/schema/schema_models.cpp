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
    {"37", "boundingSphere", FieldType::Sphere,
     "Centre and radius; plausible floats on 5 781 records only, so it needs checking before use.",
     Confidence::Hypothesis, true},
};

constexpr FieldEntry kMeshRef[] = {
    {"31", "mesh", FieldType::Ref, "Reference to the mesh record: chunk and name.", Confidence::Fact, true},
    {"33", "material", FieldType::Ref, "Reference to the material record; empty when the mesh names its own.",
     Confidence::Fact, true},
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
    {"51", "boundingSphere", FieldType::Sphere,
     "Centre and radius, or zeros; the centre of the first box of field 50 with the length of its half sizes on the "
     "records checked.",
     Confidence::Hypothesis, true},
    {"1/10", "indices", FieldType::List, "Triangle indices of the mesh.", Confidence::Fact, true},
    {"1/10/20", "primitiveType", FieldType::Byte, "Always 1: a triangle list, the game holds no strips.",
     Confidence::Fact},
    {"1/10/21", "indexCount", FieldType::Int32, "Number of indices, always a multiple of three.", Confidence::Fact},
    {"1/10/22", "indexData", FieldType::Bytes, "The indices themselves, two bytes each.", Confidence::Fact},
    {"1/11", "vertices", FieldType::List, "Vertex declaration and the vertex buffer.", Confidence::Fact, true},
    {"1/11/20", "declaration", FieldType::List, "Layout of one vertex.", Confidence::Fact},
    {"1/11/20/21", "vertexStride", FieldType::Int32, "Size of one vertex in bytes, the sum of the element sizes.",
     Confidence::Fact},
    {"1/11/20/22", "elementCount", FieldType::Int32, "Number of declaration elements.", Confidence::Fact},
    {"1/11/20/23", "elements", FieldType::Bytes,
     "Declaration elements, four bytes each: usage index, stream, usage and type.", Confidence::Fact},
    {"1/11/21", "vertexCount", FieldType::Int32, "Number of vertices.", Confidence::Fact},
    {"1/11/22", "vertexData", FieldType::Bytes,
     "The vertex buffer: one block per vertex, elements in declaration order.", Confidence::Fact},
    {"1/13", "skinData", FieldType::List, "Skin data of the mesh and the local nodes it was built from.",
     Confidence::Fact},
    {"1/13/21", "localNodeCount", FieldType::Int32, "Number of local nodes.", Confidence::Fact},
    {"1/13/22", "localNodes", FieldType::Bytes,
     "Local nodes, 160 bytes each: name, matrix, scale, translation, quaternion and six links.", Confidence::Fact},
    {"1/13/24", "bindMatrices", FieldType::List, "Inverse bind matrices, one per entry of the bone map.",
     Confidence::Fact},
    {"1/13/24/21", "matrixCount", FieldType::Int32, "Number of bind matrices.", Confidence::Fact},
    {"1/13/24/22", "matrices", FieldType::Bytes, "The bind matrices, 64 bytes each.", Confidence::Fact},
    {"1/13/25", "boneBoxes", FieldType::List, "Oriented boxes of the bones of the palette.", Confidence::Fact},
    {"1/13/25/21", "boxCount", FieldType::Int32, "Number of bone boxes.", Confidence::Fact},
    {"1/13/25/22", "boxData", FieldType::Bytes, "The bone boxes, 60 bytes each.", Confidence::Fact},
    {"1/14", "localBoundingBox", FieldType::Box, "Oriented box of the mesh in the space its vertex data lives in.",
     Confidence::Fact, true},
    {"1/15", "bvh", FieldType::List, "Hierarchy of boxes over the triangles of the mesh.", Confidence::Fact},
    {"1/15/20", "bvhNodeCount", FieldType::Int32, "Number of nodes of the hierarchy.", Confidence::Fact},
    {"1/15/21", "bvhNodes", FieldType::Bytes,
     "Nodes, 64 bytes each: a 60 byte box and a pair of u16 that is either two children or, when the high bit of the "
     "second is set, a range of the triangle order.",
     Confidence::Fact},
    {"1/15/22", "triangleOrder", FieldType::List, "The triangle order the leaves address.", Confidence::Fact},
    {"1/15/22/22", "triangleCount", FieldType::Int32, "Number of triangles in the order.", Confidence::Fact},
    {"1/15/22/23", "triangleIndices", FieldType::Bytes, "A permutation of the triangle indices, two bytes each.",
     Confidence::Fact},
    {"1/16", "boundingBox", FieldType::Box, "The same oriented box in game space.", Confidence::Fact, true},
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
