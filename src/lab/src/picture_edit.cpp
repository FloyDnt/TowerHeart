#include <th/core/strings.hpp>
#include <th/image/encode.hpp>
#include <th/lab/address.hpp>
#include <th/lab/picture_edit.hpp>

#include <algorithm>
#include <cstring>

namespace th::lab {

namespace {

constexpr size_t kFaces = 6;

std::optional<container::AssetRecord> recordOf(const EditableFile& file, std::string_view chunk, std::string& why)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        why = "a picture is addressed by its chunk in a pack; this file is no pack";
        return std::nullopt;
    }
    std::optional<container::AssetRecord> record = recordByChunk(file.bytes(), file.tops.front(), chunk);
    if (!record) {
        why = str::format("no record of the pack carries the chunk {}", chunk);
    }
    return record;
}

/// The cube map copied as it is: the format and the size of the target and
/// at least as many levels a face, each of the size and byte count of the
/// stored one.
bool copiesCube(const CubeTarget& target, const image::Image& cube)
{
    if (!cube.cubeMap || cube.format != target.format || cube.mipCount() < target.levelsPerFace) {
        return false;
    }
    for (u32 face = 0; face < kFaces; ++face) {
        for (u32 mip = 0; mip < target.levelsPerFace; ++mip) {
            const image::MipLevel* level = cube.level(face, mip);
            const image::StoredLevel& stored = target.levels[face * target.levelsPerFace + mip];
            if (level == nullptr || level->width != stored.width || level->height != stored.height ||
                level->data.size() != image::levelByteSize(target.format, stored.width, stored.height)) {
                return false;
            }
        }
    }
    return true;
}

/// The top level of one face as RGBA8: of the cube map, or of the picture.
Result<image::Rgba8Picture> faceTop(const std::vector<image::Image>& faces, u32 face)
{
    if (faces.size() == kFaces) {
        return image::topPicture(faces[face]);
    }
    Result<Bytes> rgba = image::toRgba8(faces.front(), face, 0);
    if (!rgba) {
        return rgba.error();
    }
    const image::MipLevel* level = faces.front().level(face, 0);
    return image::Rgba8Picture{level->width, level->height, std::move(*rgba)};
}

Status encodeFaces(const std::vector<image::Image>& faces, CubePlan& plan)
{
    const CubeTarget& target = plan.target;
    for (u32 face = 0; face < kFaces; ++face) {
        Result<image::Rgba8Picture> top = faceTop(faces, face);
        if (!top) {
            return Error(str::format("face {}: {}", face + 1, top.error().message));
        }
        plan.scaled = plan.scaled || top->width != target.width || top->height != target.height;
        image::Rgba8Picture sized = image::scalePicture(*top, target.width, target.height);
        if (sized.empty()) {
            return Error(str::format("face {} does not scale to {}x{}", face + 1, target.width, target.height));
        }
        for (const image::Rgba8Picture& level : image::mipChain(std::move(sized), target.levelsPerFace)) {
            Result<Bytes> bytes = image::encodeLevel(level, target.format);
            if (!bytes) {
                return bytes.error();
            }
            plan.levels.push_back(std::move(*bytes));
        }
    }
    return Status::success();
}

std::string faceRefusal(const std::vector<image::Image>& faces)
{
    if (faces.size() != 1 && faces.size() != kFaces) {
        return str::format("a cube map takes one cube map or six pictures (+X, -X, +Y, -Y, +Z, -Z); {} given",
                           faces.size());
    }
    if (faces.size() == 1 && !faces.front().cubeMap) {
        return str::format("{} is no cube map: a cube map takes a DDS file with six faces or six pictures",
                           faces.front().name.empty() ? std::string("the picture") : faces.front().name);
    }
    for (const image::Image& face : faces) {
        if (face.empty() || face.levels.front().width == 0 || face.levels.front().height == 0) {
            return "a face holds no pixels";
        }
        if (faces.size() == kFaces && face.cubeMap) {
            return "a face of six is itself a cube map: give one cube map or six pictures";
        }
    }
    return {};
}

/// "0xF800".
std::string keyText(u16 key)
{
    std::string out = "0x";
    for (int shift = 12; shift >= 0; shift -= 4) {
        out += "0123456789ABCDEF"[(key >> shift) & 0xf];
    }
    return out;
}

std::string classOf(const std::array<u8, 4>& flag)
{
    return str::format("({},{},{},{})", static_cast<int>(flag[0]), static_cast<int>(flag[1]), static_cast<int>(flag[2]),
                       static_cast<int>(flag[3]));
}

} // namespace

Result<CubeTarget> cubeTarget(const EditableFile& file, std::string_view chunk)
{
    std::string why;
    const std::optional<container::AssetRecord> record = recordOf(file, chunk, why);
    if (!record) {
        return Error(why);
    }
    if (record->record.flag != image::recordClass::kReflectionMap) {
        return Error(str::format("{} is no cube map: its class is {}, a cube map is (153,0,65,0)", record->chunk,
                                 record->record.flagText()));
    }
    Result<std::vector<image::StoredLevel>> levels = image::storedLevels(*record, file.bytes());
    if (!levels) {
        return levels.error();
    }
    if (levels->empty() || levels->size() % kFaces != 0) {
        return Error(str::format("{} holds {} levels, no six chains", record->chunk, levels->size()));
    }
    CubeTarget out;
    out.chunk = record->chunk;
    out.name = record->name;
    out.record = record->span;
    out.format = levels->front().format;
    out.width = levels->front().width;
    out.height = levels->front().height;
    out.levelsPerFace = levels->size() / kFaces;
    out.levels = std::move(*levels);
    return out;
}

Result<CubePlan> planCube(const CubeTarget& target, const std::vector<image::Image>& faces)
{
    if (const std::string refusal = faceRefusal(faces); !refusal.empty()) {
        return Error(refusal);
    }
    CubePlan plan;
    plan.target = target;
    plan.pictureWidth = faces.front().levels.front().width;
    plan.pictureHeight = faces.front().levels.front().height;
    if (faces.size() == 1 && copiesCube(target, faces.front())) {
        plan.copied = true;
        for (u32 face = 0; face < kFaces; ++face) {
            for (u32 mip = 0; mip < target.levelsPerFace; ++mip) {
                plan.levels.push_back(faces.front().level(face, mip)->data);
            }
        }
        return plan;
    }
    if (Status status = encodeFaces(faces, plan); !status) {
        return status.error();
    }
    return plan;
}

std::string cubePlanText(const CubePlan& plan, std::string_view source)
{
    if (plan.copied) {
        return str::format("{} copied face by face", source);
    }
    const CubeTarget& target = plan.target;
    std::string out = str::format("{} {}x{}", source, plan.pictureWidth, plan.pictureHeight);
    if (plan.scaled) {
        out += str::format(", scaled to {}x{}", target.width, target.height);
    }
    if (target.levelsPerFace > 1) {
        out += str::format(", {} levels a face made by halving", target.levelsPerFace);
    }
    return out + str::format(", encoded as {}", image::pixelFormatName(target.format));
}

void writeCubePlan(Bytes& file, const CubePlan& plan)
{
    for (size_t i = 0; i < plan.target.levels.size() && i < plan.levels.size(); ++i) {
        const image::StoredLevel& level = plan.target.levels[i];
        std::memcpy(file.data() + level.pixels.offset, plan.levels[i].data(),
                    std::min<size_t>(plan.levels[i].size(), level.pixels.size()));
    }
}

Result<InterfaceTarget> interfaceTarget(const EditableFile& file, std::string_view chunk)
{
    std::string why;
    const std::optional<container::AssetRecord> record = recordOf(file, chunk, why);
    if (!record) {
        return Error(why);
    }
    Result<image::StoredPicture> stored = image::storedPicture(*record, file.bytes());
    if (!stored) {
        return stored.error();
    }
    return InterfaceTarget{record->chunk, record->name, record->span, record->record.flag, *stored};
}

std::string interfaceText(const InterfaceTarget& target)
{
    const image::StoredPicture& stored = target.stored;
    std::string out = str::format("{}x{} {} {}", stored.width, stored.height, stored.sixteenBit ? "RGB565" : "BGRA",
                                  classOf(target.flag));
    if (stored.colourKey) {
        out += " with the colour key " + keyText(*stored.colourKey);
    }
    return out;
}

Result<InterfacePlan> planInterfacePicture(const InterfaceTarget& target, const image::Image& picture)
{
    if (picture.cubeMap) {
        return Error("the picture is a cube map: which of its six faces would be the picture is not known");
    }
    Result<image::Rgba8Picture> top = image::topPicture(picture);
    if (!top) {
        return top.error();
    }
    const image::StoredPicture& stored = target.stored;
    InterfacePlan plan;
    plan.target = target;
    plan.pictureWidth = top->width;
    plan.pictureHeight = top->height;
    plan.scaled = top->width != stored.width || top->height != stored.height;
    image::Rgba8Picture sized = image::scalePicture(*top, stored.width, stored.height);
    if (sized.empty()) {
        return Error(str::format("the picture of {}x{} does not scale to {}x{}", top->width, top->height, stored.width,
                                 stored.height));
    }
    if (stored.sixteenBit) {
        plan.pixels = image::encodeRgb565(sized, stored.colourKey);
        return plan;
    }
    Result<Bytes> bgra = image::encodeLevel(sized, image::PixelFormat::Bgra8);
    if (!bgra) {
        return bgra.error();
    }
    plan.pixels = std::move(*bgra);
    return plan;
}

std::string interfacePlanText(const InterfacePlan& plan, std::string_view source)
{
    const image::StoredPicture& stored = plan.target.stored;
    std::string out = str::format("{} {}x{}", source, plan.pictureWidth, plan.pictureHeight);
    if (plan.scaled) {
        out += str::format(", scaled to {}x{}", stored.width, stored.height);
    }
    out += stored.sixteenBit ? ", written as RGB565" : ", written as BGRA";
    if (stored.colourKey) {
        out += ", the clear texels as the colour key " + keyText(*stored.colourKey);
    }
    return out;
}

void writeInterfacePlan(Bytes& file, const InterfacePlan& plan)
{
    const image::StoredPicture& stored = plan.target.stored;
    const u64 row = static_cast<u64>(stored.width) * (stored.sixteenBit ? 2 : 4);
    const u64 pitch = (row + 7) & ~static_cast<u64>(7);
    for (u32 y = 0; y < stored.height && (y + 1) * row <= plan.pixels.size(); ++y) {
        std::memcpy(file.data() + stored.pixels.offset + y * pitch, plan.pixels.data() + y * row, row);
    }
}

} // namespace th::lab
