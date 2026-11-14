#pragma once

#include <th/core/result.hpp>
#include <th/export/gltf_writer.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::exporter {

struct ObjOptions
{
    bool overwrite = true;
    /// Stem the .obj and its .mtl are named after; the stem of the output
    /// path when left empty. A picture file is named after its own record
    /// instead, exactly as writeGltf() names it, so a folder holding both
    /// formats of a model shares one copy.
    std::string baseName;
};

struct ObjOutput
{
    std::vector<std::filesystem::path> files;
    std::vector<std::string> warnings;
    u64 bytes = 0;
};

/// Writes `scene` as Wavefront OBJ + MTL: `<stem>.obj` beside `<stem>.mtl`.
///
/// OBJ carries no skin, so a scene meant for it comes from
/// buildGltfScene(..., SkinPose::Rest): every slot is then plain geometry in
/// game space already, which is what this writer expects of GltfScene::parts
/// (a part still carrying a palette or a bone is written as if it held
/// neither, its vertices taken as they lie). Positions and normals need no
/// change for the reason writeGltf() needs none - see its comment - and the
/// winding turns the same way, back to front. `TEXCOORD_0` differs from a
/// .gltf: OBJ reads the bottom row of a texture first where the record (and
/// glTF) reads the top row first, so v is written as 1 - v.
///
/// Vertices are numbered once across the whole file (`v`/`vn`/`vt`, OBJ's
/// 1-based indexing), one `o` per mesh slot, each slot with the `usemtl` of
/// its material. A reader keeps the material of the slot before for a slot
/// that names none, so where some slot carries no material and others do, it
/// names a neutral one the .mtl holds once: mid grey, no map. The
/// pictures a material names go out as PNG beside the document, named after
/// their record exactly as writeGltf() names them, so a file already written
/// for the other format is found and left alone rather than written twice.
[[nodiscard]] Result<ObjOutput> writeObj(const GltfScene& scene, const std::filesystem::path& outputPath,
                                         const ObjOptions& options = {});

} // namespace th::exporter
