#include <th/image/loader.hpp>

#include <algorithm>
#include <optional>

namespace th::image {

using container::Entry;
using container::List;

namespace {

/// Field 1 of a picture record: { 20 -> [1] -> level records, 21 -> i32 }.
namespace payloadItem {
inline constexpr u32 kLevels = 20;
inline constexpr u32 kWrapper = 1;
} // namespace payloadItem

/// Fields of one level record (36,0,65,0).
namespace levelField {
inline constexpr u32 kWidth = 20;
inline constexpr u32 kHeight = 21;
inline constexpr u32 kPixels = 22;
inline constexpr u32 kFormat = 23;
} // namespace levelField

/// Fields of an interface picture record; its pixels sit in one block.
namespace pictureField {
inline constexpr u32 kWidth = 32;
inline constexpr u32 kHeight = 33;
inline constexpr u32 kColourKey = 40;
inline constexpr u32 kPixels = 30;
} // namespace pictureField

constexpr u32 kRecordField = 1;
constexpr std::array<u8, 4> kLevelFlag{36, 0, 65, 0};
constexpr u32 kCubeFaces = 6;

/// Format codes stored in field 23 of a level record.
constexpr i32 kCodeRgb24 = 3;
constexpr i32 kCodeBgra32 = 5;
constexpr i32 kCodeDxt1 = 7;
constexpr i32 kCodeDxt3 = 9;
constexpr i32 kCodeDxt5 = 11;

/// Rows of an uncompressed surface start on an eight byte boundary.
u64 rowPitch(u32 width, u32 bytesPerPixel)
{
    const u64 bytes = static_cast<u64>(width) * bytesPerPixel;
    return (bytes + 7) & ~static_cast<u64>(7);
}

bool formatOf(i32 code, PixelFormat& pixel, SourceFormat& source)
{
    switch (code) {
    case kCodeRgb24:
        pixel = PixelFormat::Bgr8;
        source = SourceFormat::Rgb24;
        return true;
    case kCodeBgra32:
        pixel = PixelFormat::Bgra8;
        source = SourceFormat::Bgra32;
        return true;
    case kCodeDxt1:
        pixel = PixelFormat::Bc1;
        source = SourceFormat::Dxt1;
        return true;
    case kCodeDxt3:
        pixel = PixelFormat::Bc2;
        source = SourceFormat::Dxt3;
        return true;
    case kCodeDxt5:
        pixel = PixelFormat::Bc3;
        source = SourceFormat::Dxt5;
        return true;
    default: return false;
    }
}

/// Copies one level, dropping the row padding so that MipLevel::data is packed
/// the way the GPU and the exporters expect.
Status copyLevel(ByteSpan file, const Entry& pixels, PixelFormat format, u32 width, u32 height, MipLevel& out)
{
    out.width = width;
    out.height = height;
    if (pixels.data.end > file.size()) {
        return Error("pixel block reaches past the end of the file");
    }
    const u64 packed = levelByteSize(format, width, height);
    if (isCompressed(format)) {
        if (pixels.size() < packed) {
            return Error("level holds fewer bytes than its block count needs");
        }
        const u8* src = file.data() + pixels.offset();
        out.data.assign(src, src + packed);
        return Status::success();
    }

    const u32 bytesPerPixel = format == PixelFormat::Bgr8 ? 3u : 4u;
    const u64 pitch = rowPitch(width, bytesPerPixel);
    if (pixels.size() < pitch * height) {
        return Error("level holds fewer bytes than its row pitch needs");
    }
    out.data.resize(static_cast<size_t>(packed));
    const u64 row = static_cast<u64>(width) * bytesPerPixel;
    for (u32 y = 0; y < height; ++y) {
        const u8* src = file.data() + pixels.offset() + y * pitch;
        std::copy_n(src, row, out.data.begin() + static_cast<std::ptrdiff_t>(y * row));
    }
    return Status::success();
}

Status parseLevels(ByteSpan file, const Entry& payload, Image& image)
{
    std::optional<List> outer = container::parseList(file, payload);
    if (!outer) {
        return Error("field 1 is not a list");
    }
    const Entry* wrapped = outer->find(payloadItem::kLevels);
    if (!wrapped) {
        return Error("field 1 carries no level list");
    }
    std::optional<List> holder = container::parseList(file, *wrapped);
    if (!holder || holder->size() != 1 || holder->entries.front().id != payloadItem::kWrapper) {
        return Error("the level list is not wrapped in item 1");
    }
    std::optional<List> list = container::parseList(file, holder->entries.front());
    if (!list || list->empty()) {
        return Error("the record holds no levels");
    }

    image.levels.reserve(list->size());
    bool first = true;
    for (const Entry& entry : list->entries) {
        std::optional<container::Record> level = container::parseRecord(file, entry);
        if (!level || level->flag != kLevelFlag) {
            return Error("level is not a (36,0,65,0) record");
        }
        const Entry* width = level->list.find(levelField::kWidth);
        const Entry* height = level->list.find(levelField::kHeight);
        const Entry* code = level->list.find(levelField::kFormat);
        const Entry* pixels = level->list.find(levelField::kPixels);
        if (!width || !height || !code || !pixels) {
            return Error("level is missing one of the fields 20, 21, 22, 23");
        }
        const i32 w = container::readI32(file, *width);
        const i32 h = container::readI32(file, *height);
        if (w <= 0 || h <= 0) {
            return Error("level with a non positive size");
        }
        PixelFormat pixelFormat = PixelFormat::Unknown;
        SourceFormat source = SourceFormat::Unknown;
        if (!formatOf(container::readI32(file, *code), pixelFormat, source)) {
            return Error("unknown pixel format code " + std::to_string(container::readI32(file, *code)));
        }
        if (first) {
            image.format = pixelFormat;
            image.source = source;
            first = false;
        } else if (image.format != pixelFormat) {
            return Error("levels of one record disagree on the pixel format");
        }
        MipLevel mip;
        if (Status s = copyLevel(file, *pixels, pixelFormat, static_cast<u32>(w), static_cast<u32>(h), mip); !s) {
            return s;
        }
        image.levels.push_back(std::move(mip));
    }
    return Status::success();
}

/// A cube map stores six full chains in a row; a plain texture one. Each chain
/// halves down from the top level, which is how a truncated chain stays valid.
Status splitFaces(Image& image, bool cubeMap)
{
    const size_t count = image.levels.size();
    const u32 faces = cubeMap ? kCubeFaces : 1u;
    if (cubeMap && (count % kCubeFaces) != 0) {
        return Error("cube map without six equal faces");
    }
    image.cubeMap = cubeMap;
    const size_t perFace = count / faces;
    for (u32 face = 0; face < faces; ++face) {
        for (size_t i = 0; i < perFace; ++i) {
            const MipLevel& level = image.levels[face * perFace + i];
            const MipLevel& top = image.levels[i];
            if (level.width != top.width || level.height != top.height) {
                return Error("cube faces do not share their mip sizes");
            }
            if (i > 0) {
                const MipLevel& previous = image.levels[face * perFace + i - 1];
                if (level.width != std::max(1u, previous.width / 2) ||
                    level.height != std::max(1u, previous.height / 2)) {
                    return Error("mip chain does not halve");
                }
            }
        }
    }
    image.width = image.levels.front().width;
    image.height = image.levels.front().height;
    return Status::success();
}

/// Interface pictures: one block of pixels under field 30 of field 1, size in
/// fields 32 and 33. The 16 bit classes are RGB565 and widen to BGRA8 here,
/// because no format of the renderer holds 16 bit colour.
Status parsePicture(ByteSpan file, const container::AssetRecord& record, bool sixteenBit, Image& image)
{
    const Entry* width = record.record.list.find(pictureField::kWidth);
    const Entry* height = record.record.list.find(pictureField::kHeight);
    const Entry* payload = record.record.list.find(kRecordField);
    if (!width || !height || !payload) {
        return Error("picture record is missing its size or its pixels");
    }
    const i32 w = container::readI32(file, *width);
    const i32 h = container::readI32(file, *height);
    if (w <= 0 || h <= 0) {
        return Error("picture with a non positive size");
    }
    std::optional<List> list = container::parseList(file, *payload);
    if (!list) {
        return Error("field 1 is not a list");
    }
    const Entry* pixels = list->find(pictureField::kPixels);
    if (!pixels) {
        return Error("field 1 carries no pixel block");
    }

    image.width = static_cast<u32>(w);
    image.height = static_cast<u32>(h);
    image.format = PixelFormat::Bgra8;
    image.source = sixteenBit ? SourceFormat::Rgb565 : SourceFormat::Bgra32;

    MipLevel mip;
    if (!sixteenBit) {
        if (Status s = copyLevel(file, *pixels, PixelFormat::Bgra8, image.width, image.height, mip); !s) {
            return s;
        }
        image.levels.push_back(std::move(mip));
        return Status::success();
    }

    const u64 pitch = rowPitch(image.width, 2);
    if (pixels->data.end > file.size() || pixels->size() < pitch * image.height) {
        return Error("picture holds fewer bytes than its row pitch needs");
    }
    // Field 40 names the colour that stands for "nothing here"; every other
    // texel is opaque.
    const Entry* key = record.record.list.find(pictureField::kColourKey);
    const i32 colourKey = key ? container::readI32(file, *key) : -1;
    if (key != nullptr) {
        image.colourKey = static_cast<u32>(colourKey) & 0xffffu;
    }

    mip.width = image.width;
    mip.height = image.height;
    mip.data.resize(static_cast<size_t>(image.width) * image.height * 4);
    for (u32 y = 0; y < image.height; ++y) {
        const u8* src = file.data() + pixels->offset() + y * pitch;
        u8* dst = mip.data.data() + static_cast<size_t>(y) * image.width * 4;
        for (u32 x = 0; x < image.width; ++x) {
            const u32 value = static_cast<u32>(src[x * 2]) | (static_cast<u32>(src[x * 2 + 1]) << 8);
            const u32 r5 = (value >> 11) & 0x1fu;
            const u32 g6 = (value >> 5) & 0x3fu;
            const u32 b5 = value & 0x1fu;
            dst[x * 4] = static_cast<u8>((b5 << 3) | (b5 >> 2));
            dst[x * 4 + 1] = static_cast<u8>((g6 << 2) | (g6 >> 4));
            dst[x * 4 + 2] = static_cast<u8>((r5 << 3) | (r5 >> 2));
            dst[x * 4 + 3] = static_cast<i32>(value) == colourKey ? u8{0} : u8{255};
        }
    }
    image.levels.push_back(std::move(mip));
    return Status::success();
}

} // namespace

Result<Image> loadTexture(const container::AssetRecord& record, ByteSpan file)
{
    const std::array<u8, 4>& flag = record.record.flag;
    if (!recordClass::isPicture(flag)) {
        return Error("not a picture record: " + record.chunk + " " + record.record.flagText());
    }

    Image image;
    image.name = record.name;
    try {
        if (flag == recordClass::kIcon || flag == recordClass::kInterfaceImage ||
            flag == recordClass::kInterfaceImageKeyed) {
            const bool sixteenBit = flag != recordClass::kIcon;
            if (Status s = parsePicture(file, record, sixteenBit, image); !s) {
                return Error("malformed picture " + record.chunk + ": " + s.error().message);
            }
            image.cutoutAlpha = isCutoutAlpha(alphaShapeOf(image));
            return image;
        }

        const Entry* payload = record.record.list.find(kRecordField);
        if (!payload || payload->size() <= 1) {
            return Error("texture record without pixels: " + record.chunk);
        }
        if (Status s = parseLevels(file, *payload, image); !s) {
            return Error("malformed texture " + record.chunk + ": " + s.error().message);
        }
        if (Status s = splitFaces(image, flag == recordClass::kReflectionMap); !s) {
            return Error("malformed texture " + record.chunk + ": " + s.error().message);
        }
        // measured once, here: the material record carries no cutout flag, so
        // this is the only place the answer can come from
        image.cutoutAlpha = isCutoutAlpha(alphaShapeOf(image));
    } catch (const ReadError& e) {
        return Error("malformed texture " + record.chunk + ": " + e.what());
    }
    return image;
}

TextureLoader::TextureLoader(const container::Pack& pack) : m_pack(pack), m_records(pack.assetRecords()) {}

std::vector<const container::AssetRecord*> TextureLoader::textures() const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (recordClass::isPicture(record.record.flag)) {
            out.push_back(&record);
        }
    }
    return out;
}

Result<Image> TextureLoader::load(const std::string& chunk) const
{
    const container::AssetRecord* record = m_pack.findRecord(chunk);
    if (!record) {
        return Error("texture chunk not found: " + chunk);
    }
    return load(*record);
}

Result<Image> TextureLoader::load(const container::AssetRecord& record) const
{
    return loadTexture(record, m_pack.bytes());
}

} // namespace th::image
