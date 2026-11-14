#include "obj_reader.hpp"

#include <th/core/file.hpp>

#include <array>
#include <sstream>

namespace thtest {

using namespace th;

namespace {

std::vector<std::string> tokenize(const std::string& line)
{
    std::vector<std::string> tokens;
    std::istringstream stream(line);
    std::string token;
    while (stream >> token) {
        tokens.push_back(token);
    }
    return tokens;
}

/// "1/2/3", "1//3", "1/2" or "1" taken apart into its three (possibly empty)
/// fields.
std::array<std::string, 3> splitFaceToken(std::string_view token)
{
    std::array<std::string, 3> parts;
    size_t start = 0;
    size_t field = 0;
    for (size_t i = 0; i <= token.size() && field < 3; ++i) {
        if (i == token.size() || token[i] == '/') {
            parts[field++] = std::string(token.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

std::string stripCr(std::string line)
{
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

/// A directive whose single argument is a file name reads the rest of the
/// line, not the first whitespace-delimited token: a name may itself carry a
/// space, the way `usemtl`/`o`/`newmtl` tokens never do.
std::string remainderAfterKeyword(const std::string& line, const std::string& keyword)
{
    const size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos) {
        return {};
    }
    size_t rest = start + keyword.size();
    while (rest < line.size() && (line[rest] == ' ' || line[rest] == '\t')) {
        ++rest;
    }
    size_t end = line.size();
    while (end > rest && (line[end - 1] == ' ' || line[end - 1] == '\t')) {
        --end;
    }
    return line.substr(rest, end - rest);
}

} // namespace

size_t ObjDocument::triangleCount() const
{
    size_t count = 0;
    for (const ObjObject& object : objects) {
        count += object.faces.size();
    }
    return count;
}

std::string ObjDocument::report() const
{
    std::string out;
    for (const std::string& problem : problems) {
        out += problem;
        out += '\n';
    }
    return out;
}

const ObjMaterial* ObjDocument::findMaterial(const std::string& name) const
{
    for (const ObjMaterial& material : materials) {
        if (material.name == name) {
            return &material;
        }
    }
    return nullptr;
}

namespace {

/// The materials of the .mtl a document names in its mtllib, read into the
/// document; a file that cannot be read is a problem of the document.
void readMaterials(ObjDocument& doc, const std::filesystem::path& path)
{
    const std::filesystem::path mtlPath = path.parent_path() / file::fromUtf8(doc.mtllib);
    const Result<Bytes> mtlRaw = file::readAll(mtlPath);
    if (!mtlRaw) {
        doc.problems.push_back("mtllib " + doc.mtllib + " cannot be read: " + mtlRaw.error().message);
    } else {
        const std::string mtlText(asText(*mtlRaw));
        std::istringstream mtlStream(mtlText);
        std::string mtlRawLine;
        ObjMaterial* material = nullptr;
        while (std::getline(mtlStream, mtlRawLine)) {
            const std::string mtlLine = stripCr(mtlRawLine);
            const std::vector<std::string> tokens = tokenize(mtlLine);
            if (tokens.empty()) {
                continue;
            }
            if (tokens[0] == "newmtl") {
                doc.materials.push_back(ObjMaterial{});
                material = &doc.materials.back();
                material->name = tokens.size() > 1 ? tokens[1] : std::string();
            } else if (material == nullptr) {
                continue;
            } else if (tokens[0] == "Kd" && tokens.size() >= 4) {
                material->diffuseColor = Vec3{std::stof(tokens[1]), std::stof(tokens[2]), std::stof(tokens[3])};
            } else if (tokens[0] == "map_Kd" && tokens.size() > 1) {
                material->diffuseMap = remainderAfterKeyword(mtlLine, tokens[0]);
            } else if (tokens[0] == "map_bump" && tokens.size() > 1) {
                material->bumpMap = remainderAfterKeyword(mtlLine, tokens[0]);
            } else if (tokens[0] == "norm" && tokens.size() > 1) {
                material->normalMap = remainderAfterKeyword(mtlLine, tokens[0]);
            }
        }
    }
}

} // namespace

ObjDocument readObj(const std::filesystem::path& path)
{
    ObjDocument doc;
    const Result<Bytes> raw = file::readAll(path);
    if (!raw) {
        doc.problems.push_back("cannot read the file: " + raw.error().message);
        return doc;
    }
    const std::string text(asText(*raw));

    ObjObject* current = nullptr;
    std::string activeMaterial;
    size_t lineNumber = 0;
    std::istringstream stream(text);
    std::string rawLine;
    while (std::getline(stream, rawLine)) {
        ++lineNumber;
        const std::string line = stripCr(rawLine);
        const std::vector<std::string> tokens = tokenize(line);
        if (tokens.empty() || tokens[0][0] == '#') {
            continue;
        }
        const std::string& key = tokens[0];
        const auto number = [&](size_t index) { return std::stof(tokens[index]); };

        if (key == "v") {
            if (tokens.size() < 4) {
                doc.problems.push_back("line " + std::to_string(lineNumber) + ": v needs three numbers");
                continue;
            }
            doc.positions.push_back(Vec3{number(1), number(2), number(3)});
        } else if (key == "vt") {
            if (tokens.size() < 3) {
                doc.problems.push_back("line " + std::to_string(lineNumber) + ": vt needs two numbers");
                continue;
            }
            doc.uvs.push_back(Vec2{number(1), number(2)});
        } else if (key == "vn") {
            if (tokens.size() < 4) {
                doc.problems.push_back("line " + std::to_string(lineNumber) + ": vn needs three numbers");
                continue;
            }
            doc.normals.push_back(Vec3{number(1), number(2), number(3)});
        } else if (key == "o") {
            doc.objects.push_back(ObjObject{});
            current = &doc.objects.back();
            current->name = tokens.size() > 1 ? tokens[1] : std::string();
            current->material = activeMaterial;
        } else if (key == "usemtl") {
            activeMaterial = tokens.size() > 1 ? tokens[1] : std::string();
            if (current != nullptr) {
                current->material = activeMaterial;
                current->namesMaterial = true;
            }
        } else if (key == "mtllib") {
            doc.mtllib = remainderAfterKeyword(line, key);
        } else if (key == "f") {
            if (current == nullptr) {
                doc.objects.push_back(ObjObject{});
                current = &doc.objects.back();
            }
            ObjFace face;
            for (size_t i = 1; i < tokens.size(); ++i) {
                const std::array<std::string, 3> parts = splitFaceToken(tokens[i]);
                ObjCorner corner;
                if (parts[0].empty()) {
                    doc.problems.push_back("line " + std::to_string(lineNumber) + ": face corner names no vertex");
                } else {
                    const int index = std::stoi(parts[0]);
                    if (index < 1 || static_cast<size_t>(index) > doc.positions.size()) {
                        doc.problems.push_back("line " + std::to_string(lineNumber) + ": face names vertex " +
                                               parts[0] + ", out of the range of v");
                    } else {
                        corner.position = index - 1;
                    }
                }
                if (!parts[1].empty()) {
                    const int index = std::stoi(parts[1]);
                    if (index < 1 || static_cast<size_t>(index) > doc.uvs.size()) {
                        doc.problems.push_back("line " + std::to_string(lineNumber) + ": face names texture vertex " +
                                               parts[1] + ", out of the range of vt");
                    } else {
                        corner.uv = index - 1;
                    }
                }
                if (!parts[2].empty()) {
                    const int index = std::stoi(parts[2]);
                    if (index < 1 || static_cast<size_t>(index) > doc.normals.size()) {
                        doc.problems.push_back("line " + std::to_string(lineNumber) + ": face names normal " +
                                               parts[2] + ", out of the range of vn");
                    } else {
                        corner.normal = index - 1;
                    }
                }
                face.corners.push_back(corner);
            }
            if (face.corners.size() != 3) {
                doc.problems.push_back("line " + std::to_string(lineNumber) + ": face has " +
                                       std::to_string(face.corners.size()) + " corners, not a triangle");
            }
            current->faces.push_back(std::move(face));
        }
    }

    if (!doc.mtllib.empty()) {
        readMaterials(doc, path);
    }

    for (const ObjObject& object : doc.objects) {
        if (!object.material.empty() && doc.findMaterial(object.material) == nullptr) {
            doc.problems.push_back("the object " + object.name + " names the material " + object.material +
                                   ", which mtllib does not declare");
        }
    }
    return doc;
}

} // namespace thtest
