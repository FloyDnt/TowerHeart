#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/lab/address.hpp>
#include <th/lab/texture_edit.hpp>

#include <algorithm>
#include <cstring>

namespace th::lab {

namespace {

std::string fileNameOf(std::string_view path)
{
    const size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

/// Why a record of another class than (61,0,65,0) takes no picture.
std::string classRefusal(const container::AssetRecord& record)
{
    const std::array<u8, 4>& flag = record.record.flag;
    if (flag == image::recordClass::kReflectionMap) {
        return str::format("{} is a cube map (153,0,65,0): its six faces are not replaced by one picture",
                           record.chunk);
    }
    if (flag == image::recordClass::kIcon || flag == image::recordClass::kInterfaceImage ||
        flag == image::recordClass::kInterfaceImageKeyed) {
        return str::format("{} is an interface picture {}: only a texture (61,0,65,0) takes a picture", record.chunk,
                           record.record.flagText());
    }
    return str::format("{} is no texture: its class is {}, a texture is (61,0,65,0)", record.chunk,
                       record.record.flagText());
}

/// The levels of the picture copied as they are: the same format and size as
/// the target and at least as many levels, every one of the size the chain
/// gives.
bool copiesAsStored(const TextureTarget& target, const image::Image& picture)
{
    if (picture.cubeMap || picture.format != target.format || picture.levels.size() < target.levels.size()) {
        return false;
    }
    for (size_t i = 0; i < target.levels.size(); ++i) {
        if (picture.levels[i].width != target.levels[i].width || picture.levels[i].height != target.levels[i].height ||
            picture.levels[i].data.size() !=
                image::levelByteSize(target.format, target.levels[i].width, target.levels[i].height)) {
            return false;
        }
    }
    return true;
}

Status encodeChain(const image::Image& picture, TexturePlan& plan)
{
    Result<image::Rgba8Picture> top = image::topPicture(picture);
    if (!top) {
        return top.error();
    }
    const TextureTarget& target = plan.target;
    plan.scaled = top->width != target.width || top->height != target.height;
    image::Rgba8Picture sized = image::scalePicture(*top, target.width, target.height);
    if (sized.empty()) {
        return Error(str::format("the picture of {}x{} does not scale to {}x{}", top->width, top->height, target.width,
                                 target.height));
    }
    const image::Bc1Alpha alpha = target.punchThrough ? image::Bc1Alpha::PunchThrough : image::Bc1Alpha::Opaque;
    for (const image::Rgba8Picture& level : image::mipChain(std::move(sized), target.levels.size())) {
        Result<Bytes> bytes = image::encodeLevel(level, target.format, alpha);
        if (!bytes) {
            return bytes.error();
        }
        plan.levels.push_back(std::move(*bytes));
    }
    return Status::success();
}

} // namespace

std::string TexturePicture::text() const
{
    return origin == Origin::File ? fileNameOf(path) : str::format("{}|{}", pack, chunk);
}

Result<TexturePicture> readPictureFile(const std::filesystem::path& path, std::string name)
{
    Result<Bytes> bytes = file::readAll(path);
    if (!bytes) {
        return Error(str::format("the picture {} does not read: {}", name, bytes.error().message));
    }
    TexturePicture out;
    out.origin = TexturePicture::Origin::File;
    out.path = std::move(name);
    out.bytes = std::make_shared<const Bytes>(std::move(*bytes));
    return out;
}

Result<TexturePicture> readGameTexture(const std::filesystem::path& gameRoot, std::string_view pack,
                                       std::string_view chunk)
{
    if (!str::isUtf8(pack)) {
        return Error("the path of the pack is not UTF-8 text");
    }
    Result<container::Pack> opened = container::Pack::open(gameRoot / file::fromUtf8(pack));
    if (!opened) {
        return Error(str::format("the pack {} does not open: {}", pack, opened.error().message));
    }
    const container::AssetRecord* record = opened->findRecord(chunk);
    if (record == nullptr) {
        return Error(str::format("no record of {} carries the chunk {}", pack, chunk));
    }
    if (record->record.flag == image::recordClass::kReflectionMap) {
        return Error(str::format("{} of {} is a cube map: which of its six faces would be the picture is not "
                                 "known",
                                 chunk, pack));
    }
    Result<image::Image> picture = image::loadTexture(*record, opened->bytes());
    if (!picture) {
        return picture.error();
    }
    TexturePicture out;
    out.origin = TexturePicture::Origin::Texture;
    out.pack = std::string(pack);
    out.chunk = std::string(chunk);
    out.texture = std::make_shared<const image::Image>(std::move(*picture));
    return out;
}

Status loadGameTexture(TexturePicture& picture, const std::filesystem::path& gameRoot)
{
    if (picture.origin != TexturePicture::Origin::Texture || picture.texture != nullptr) {
        return Status::success();
    }
    Result<TexturePicture> read = readGameTexture(gameRoot, picture.pack, picture.chunk);
    if (!read) {
        return read.error();
    }
    picture.texture = std::move(read->texture);
    return Status::success();
}

Result<image::Image> pictureImage(const TexturePicture& picture)
{
    if (!picture.loaded()) {
        return Error(str::format("the picture {} of the request is not read", picture.text()));
    }
    if (picture.origin == TexturePicture::Origin::Texture) {
        return *picture.texture;
    }
    return image::decodePictureFile(*picture.bytes, fileNameOf(picture.path));
}

Result<TextureTarget> textureTarget(const EditableFile& file, std::string_view chunk)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a texture is addressed by its chunk in a pack; this file is no pack");
    }
    const std::optional<container::AssetRecord> record = recordByChunk(file.bytes(), file.tops.front(), chunk);
    if (!record) {
        return Error(str::format("no record of the pack carries the chunk {}", chunk));
    }
    if (record->record.flag != image::recordClass::kTexture) {
        return Error(classRefusal(*record));
    }
    Result<std::vector<image::StoredLevel>> levels = image::storedLevels(*record, file.bytes());
    Result<image::Image> stored =
        levels ? image::loadTexture(*record, file.bytes()) : Result<image::Image>(levels.error());
    if (!stored) {
        return stored.error();
    }
    TextureTarget out;
    out.chunk = record->chunk;
    out.name = record->name;
    out.record = record->span;
    out.format = stored->format;
    out.width = stored->width;
    out.height = stored->height;
    out.levels = std::move(*levels);
    if (out.format == image::PixelFormat::Bc1) {
        out.punchThrough = std::any_of(stored->levels.begin(), stored->levels.end(),
                                       [](const image::MipLevel& level) { return image::usesPunchThrough(level); });
    }
    return out;
}

std::string targetText(const TextureTarget& target)
{
    return str::format("{}x{} {}, {} level{}", target.width, target.height, image::pixelFormatName(target.format),
                       target.levels.size(), target.levels.size() == 1 ? "" : "s");
}

TextureFit fitPicture(const TextureTarget& target, const image::Image& picture)
{
    TextureFit fit;
    if (picture.empty() || picture.width == 0 || picture.height == 0 || picture.levels.front().width == 0 ||
        picture.levels.front().height == 0) {
        fit.refusal = "the picture holds no pixels";
        return fit;
    }
    if (picture.cubeMap) {
        fit.refusal = "the picture is a cube map: which of its six faces would be the picture is not known";
        return fit;
    }
    fit.pictureWidth = picture.width;
    fit.pictureHeight = picture.height;
    fit.pictureFormat = picture.format;
    fit.copied = copiesAsStored(target, picture);
    fit.scaled =
        !fit.copied && (picture.levels.front().width != target.width || picture.levels.front().height != target.height);
    return fit;
}

Result<TexturePlan> planTexture(const TextureTarget& target, const image::Image& picture)
{
    const TextureFit fit = fitPicture(target, picture);
    if (!fit.refusal.empty()) {
        return Error(fit.refusal);
    }
    TexturePlan plan;
    plan.target = target;
    plan.width = target.width;
    plan.height = target.height;
    plan.format = target.format;
    plan.pictureWidth = fit.pictureWidth;
    plan.pictureHeight = fit.pictureHeight;
    plan.pictureFormat = fit.pictureFormat;
    if (fit.copied) {
        plan.copied = true;
        for (size_t i = 0; i < target.levels.size(); ++i) {
            plan.levels.push_back(picture.levels[i].data);
        }
        return plan;
    }
    if (Status status = encodeChain(picture, plan); !status) {
        return status.error();
    }
    return plan;
}

std::string planText(const TexturePlan& plan, const TexturePicture& picture)
{
    const TextureTarget& target = plan.target;
    const size_t levels = plan.levels.size();
    std::string out = plan.copied ? str::format("{} copied level by level", picture.text())
                                  : str::format("{} {}x{} {}", picture.text(), plan.pictureWidth, plan.pictureHeight,
                                                image::pixelFormatName(plan.pictureFormat));
    if (!plan.copied && plan.turned) {
        out += ", a normal map of the blue kind turned (x into the alpha)";
    }
    if (plan.scaled) {
        out += str::format(", scaled to {}x{}", plan.width, plan.height);
    }
    if (!plan.copied && levels > 1) {
        out += str::format(", {} levels made by halving", levels);
    }
    if (!plan.copied) {
        out += str::format(", encoded as {}", image::pixelFormatName(plan.format));
    }
    if (!plan.copied && target.punchThrough && plan.format == image::PixelFormat::Bc1) {
        out += " with the texel that is not there";
    }
    if (plan.relaid) {
        out += str::format("; the record goes from {} to {}x{} {}, {} level{}", targetText(target), plan.width,
                           plan.height, image::pixelFormatName(plan.format), levels, levels == 1 ? "" : "s");
    }
    return out;
}

void writeTexturePlan(Bytes& file, const TexturePlan& plan)
{
    const TextureTarget& target = plan.target;
    for (size_t i = 0; i < target.levels.size() && i < plan.levels.size(); ++i) {
        const image::StoredLevel& level = target.levels[i];
        const Bytes& data = plan.levels[i];
        u8* to = file.data() + level.pixels.offset;
        if (image::isCompressed(target.format)) {
            std::memcpy(to, data.data(), std::min<size_t>(data.size(), level.pixels.size()));
            continue;
        }
        const u64 pitch = image::storedRowPitch(target.format, level.width);
        const size_t row = data.size() / level.height;
        for (u32 y = 0; y < level.height; ++y) {
            std::memcpy(to + y * pitch, data.data() + y * row, row);
        }
    }
}

std::vector<std::string> normalMapReaders(const container::Pack& pack, std::string_view chunk)
{
    std::vector<std::string> out;
    const geometry::GeometryLoader loader(pack);
    for (const container::AssetRecord* record : loader.materials()) {
        Result<geometry::Material> material = loader.loadMaterial(record->chunk);
        const geometry::TextureSlot* normal = material ? geometry::normalMapOf(*material) : nullptr;
        if (normal != nullptr && normal->chunk == chunk) {
            out.push_back(material->name.empty() ? material->chunk : material->name);
        }
    }
    return out;
}

} // namespace th::lab
