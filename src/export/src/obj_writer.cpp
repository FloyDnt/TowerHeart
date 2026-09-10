#include "texture_file.hpp"

#include <th/core/file.hpp>
#include <th/export/obj_writer.hpp>

#include <cmath>
#include <cstdio>
#include <set>

namespace th::exporter {

namespace {

/// Does the declaration of the mesh name that element? A mesh built in memory
/// carries no declaration at all, and its vertices are then taken as they are.
bool hasAttribute(const geometry::Mesh& mesh, geometry::AttributeUsage usage)
{
    if (mesh.layout.attributes.empty()) {
        return true;
    }
    for (const geometry::VertexAttribute& attribute : mesh.layout.attributes) {
        if (attribute.usage == usage && attribute.usageIndex == 0) {
            return true;
        }
    }
    return false;
}

/// A name safe to place after `o`, `newmtl` or `usemtl`: those tokens run to
/// the next whitespace, so any this name carries becomes '_'.
std::string objToken(std::string_view name)
{
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        out.push_back(static_cast<unsigned char>(c) <= ' ' ? '_' : c);
    }
    return out.empty() ? "_" : out;
}

std::string formatFloat(f32 value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(value));
    return buffer;
}

/// One corner of a face line: the shared index into every one of `v`, `vt`
/// and `vn` that carries data, since the three are written one entry per
/// vertex in the same order.
std::string faceCorner(u32 index, bool hasUvs, bool hasNormals)
{
    const std::string number = std::to_string(index);
    if (hasUvs && hasNormals) {
        return number + "/" + number + "/" + number;
    }
    if (hasUvs) {
        return number + "/" + number;
    }
    if (hasNormals) {
        return number + "//" + number;
    }
    return number;
}

} // namespace

Result<ObjOutput> writeObj(const GltfScene& scene, const std::filesystem::path& outputPath, const ObjOptions& options)
{
    ObjOutput output;
    const std::string stem = options.baseName.empty() ? file::toUtf8(outputPath.stem()) : options.baseName;
    const std::filesystem::path directory = outputPath.parent_path();

    // one newmtl per material, sanitised and made unique: two records may
    // carry the same display name
    std::vector<std::string> materialNames(scene.materials.size());
    {
        std::set<std::string> used;
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const std::string base =
                objToken(scene.materials[i].name.empty() ? "material_" + std::to_string(i) : scene.materials[i].name);
            std::string name = base;
            for (size_t suffix = 1; !used.insert(name).second; ++suffix) {
                name = base + "_" + std::to_string(suffix);
            }
            materialNames[i] = name;
        }
    }

    // pictures beside the document, named exactly as writeGltf() names them,
    // so a folder holding both formats of a model shares one copy
    std::vector<std::string> textureFiles(scene.textures.size());
    if (!scene.textures.empty()) {
        if (!image::pngWriterAvailable()) {
            output.warnings.push_back("this build carries no PNG writer, so the materials keep no maps");
        } else {
            for (size_t i = 0; i < scene.textures.size(); ++i) {
                const Result<std::string> written = writeTextureFile(
                    scene.textures[i], directory, stem, options.overwrite, output.files, output.warnings, output.bytes);
                if (!written) {
                    return written.error();
                }
                textureFiles[i] = *written;
            }
        }
    }

    const auto textureOf = [&textureFiles](int slot) -> const std::string* {
        if (slot < 0 || static_cast<size_t>(slot) >= textureFiles.size() ||
            textureFiles[static_cast<size_t>(slot)].empty()) {
            return nullptr;
        }
        return &textureFiles[static_cast<size_t>(slot)];
    };

    const std::string mtlName = file::safeFileName(stem) + ".mtl";
    if (!scene.materials.empty()) {
        std::string mtl;
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const GltfMaterial& material = scene.materials[i];
            mtl += "newmtl " + materialNames[i] + "\n";
            mtl += "Kd 1 1 1\n";
            if (const std::string* diffuse = textureOf(material.baseColorTexture); diffuse != nullptr) {
                mtl += "map_Kd " + *diffuse + "\n";
            }
            // no field of the records says which of the two spellings a
            // reader expects, so both point at the same picture
            if (const std::string* normal = textureOf(material.normalTexture); normal != nullptr) {
                mtl += "map_bump " + *normal + "\n";
                mtl += "norm " + *normal + "\n";
            }
            mtl += "\n";
        }
        const std::filesystem::path mtlPath = directory / file::fromUtf8(mtlName);
        if (!options.overwrite && std::filesystem::exists(mtlPath)) {
            output.warnings.push_back("kept the file already there: " + file::toUtf8(mtlPath));
        } else {
            if (!directory.empty()) {
                if (const Status status = file::ensureDirectory(directory); !status) {
                    return status.error();
                }
            }
            if (const Status status =
                    file::writeAll(mtlPath, ByteSpan(reinterpret_cast<const u8*>(mtl.data()), mtl.size()));
                !status) {
                return status.error();
            }
            output.files.push_back(mtlPath);
            output.bytes += mtl.size();
        }
    }

    std::string obj;
    if (!scene.materials.empty()) {
        obj += "mtllib " + mtlName + "\n\n";
    }

    u32 vertexBase = 0;
    for (size_t p = 0; p < scene.parts.size(); ++p) {
        const GltfPart& part = scene.parts[p];
        obj += "o " + objToken(part.name.empty() ? "part_" + std::to_string(p) : part.name) + "\n";
        if (part.mesh.vertices.empty() || part.mesh.indices.size() < 3) {
            output.warnings.push_back("no geometry in the slot " + part.name);
            obj += "\n";
            continue;
        }

        const bool hasNormals = hasAttribute(part.mesh, geometry::AttributeUsage::Normal);
        const bool hasUvs = hasAttribute(part.mesh, geometry::AttributeUsage::TexCoord);

        for (const geometry::Vertex& vertex : part.mesh.vertices) {
            obj += "v " + formatFloat(vertex.position.x) + " " + formatFloat(vertex.position.y) + " " +
                   formatFloat(vertex.position.z) + "\n";
        }
        if (hasUvs) {
            // OBJ reads the bottom row of a texture first where the record
            // (and glTF) reads the top row first, so the row flips
            for (const geometry::Vertex& vertex : part.mesh.vertices) {
                obj += "vt " + formatFloat(vertex.uv.x) + " " + formatFloat(1.0f - vertex.uv.y) + "\n";
            }
        }
        size_t flatNormals = 0;
        if (hasNormals) {
            for (const geometry::Vertex& vertex : part.mesh.vertices) {
                f32 nx = vertex.normal.x;
                f32 ny = vertex.normal.y;
                f32 nz = vertex.normal.z;
                const f32 length = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (length > 0) {
                    nx /= length;
                    ny /= length;
                    nz /= length;
                } else {
                    ++flatNormals;
                }
                obj += "vn " + formatFloat(nx) + " " + formatFloat(ny) + " " + formatFloat(nz) + "\n";
            }
        }
        if (flatNormals > 0) {
            output.warnings.push_back(std::to_string(flatNormals) + " normals of the slot " + part.name +
                                      " have no length and stay as they are");
        }
        if (part.material >= 0 && static_cast<size_t>(part.material) < materialNames.size()) {
            obj += "usemtl " + materialNames[static_cast<size_t>(part.material)] + "\n";
        }

        // the records wind clockwise seen from outside and OBJ, like glTF,
        // reads counter clockwise as the front, so the last two corners swap
        for (size_t i = 0; i + 2 < part.mesh.indices.size(); i += 3) {
            const u32 a = vertexBase + part.mesh.indices[i] + 1;
            const u32 b = vertexBase + part.mesh.indices[i + 2] + 1;
            const u32 c = vertexBase + part.mesh.indices[i + 1] + 1;
            obj += "f " + faceCorner(a, hasUvs, hasNormals) + " " + faceCorner(b, hasUvs, hasNormals) + " " +
                   faceCorner(c, hasUvs, hasNormals) + "\n";
        }
        obj += "\n";
        vertexBase += static_cast<u32>(part.mesh.vertices.size());
    }

    if (!options.overwrite && std::filesystem::exists(outputPath)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(outputPath));
        return output;
    }
    if (!outputPath.parent_path().empty()) {
        if (const Status status = file::ensureDirectory(outputPath.parent_path()); !status) {
            return status.error();
        }
    }
    if (const Status status = file::writeAll(outputPath, ByteSpan(reinterpret_cast<const u8*>(obj.data()), obj.size()));
        !status) {
        return status.error();
    }
    output.files.push_back(outputPath);
    output.bytes += obj.size();
    return output;
}

} // namespace th::exporter
