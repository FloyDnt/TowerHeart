#pragma once

// A small Wavefront OBJ + MTL reader for the tests: it parses a document the
// writer produced, checks every face index against the vertex arrays it
// points into and hands the geometry back as plain vectors. Nothing of the
// writer is reused, so a file that comes back is a file another reader could
// open.

#include <th/core/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace thtest {

/// One corner of a face: 0-based indices into ObjDocument::positions/uvs/
/// normals, -1 where the face carries none.
struct ObjCorner
{
    int position = -1;
    int uv = -1;
    int normal = -1;
};

struct ObjFace
{
    std::vector<ObjCorner> corners; // three for every face this writer makes
};

/// One `o` block: its faces and the material `usemtl` named for them, empty
/// for a block with none.
struct ObjObject
{
    std::string name;
    std::string material;
    /// A `usemtl` stands inside the block; without one the block keeps the
    /// material of the block before it.
    bool namesMaterial = false;
    std::vector<ObjFace> faces;
};

struct ObjMaterial
{
    std::string name;
    th::Vec3 diffuseColor{1, 1, 1};
    std::string diffuseMap; // map_Kd
    std::string bumpMap;    // map_bump
    std::string normalMap;  // norm
};

struct ObjDocument
{
    std::vector<th::Vec3> positions;
    std::vector<th::Vec2> uvs; // as stored in the file, before any flip
    std::vector<th::Vec3> normals;
    std::vector<ObjObject> objects;
    std::string mtllib; // the file name named by mtllib, empty when there is none
    std::vector<ObjMaterial> materials;
    /// Every rule the document does not hold: an index out of range, a face
    /// naming an unknown material, and the like. Empty is the only good
    /// answer; a test prints them all rather than the first.
    std::vector<std::string> problems;

    [[nodiscard]] bool valid() const { return problems.empty(); }
    [[nodiscard]] size_t triangleCount() const;
    [[nodiscard]] std::string report() const;
    [[nodiscard]] const ObjMaterial* findMaterial(const std::string& name) const;
};

/// Reads `path` (a .obj) and, when it names one, the .mtl beside it. A file
/// that cannot be parsed at all comes back with one problem and nothing else.
[[nodiscard]] ObjDocument readObj(const std::filesystem::path& path);

} // namespace thtest
