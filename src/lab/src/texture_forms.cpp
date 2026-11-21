#include <th/container/list.hpp>
#include <th/container/writer.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/texture_forms.hpp>

#include <algorithm>
#include <bit>
#include <functional>

namespace th::lab {

namespace {

constexpr u32 kSmallestSide = 8;
constexpr u32 kLargestSide = 2048;
constexpr u32 kWidestRatio = 8;
constexpr u32 kTerrainItem = 24;
constexpr std::array<u8, 4> kTerrainSet{126, 0, 0, 4};
constexpr std::array<u8, 4> kLevelFlag{36, 0, 65, 0};
constexpr u32 kFirstPictureField = 40; // the fields of a terrain set from 40 on name its pictures

Bytes i32Bytes(i32 value)
{
    const u32 bits = static_cast<u32>(value);
    return Bytes{static_cast<u8>(bits & 0xffu), static_cast<u8>((bits >> 8) & 0xffu),
                 static_cast<u8>((bits >> 16) & 0xffu), static_cast<u8>(bits >> 24)};
}

TextureUse slotUse(const geometry::Material& material, const geometry::TextureSlot& slot)
{
    if (&slot == geometry::normalMapOf(material)) {
        return TextureUse::Normal;
    }
    if (&slot == geometry::specularColorMapOf(material)) {
        return TextureUse::Specular;
    }
    if (&slot == geometry::reflectionMapOf(material)) {
        return TextureUse::Reflection;
    }
    return slot.field == geometry::materialSlot::kDiffuse ? TextureUse::Colour : TextureUse::Mask;
}

void materialUses(const container::Pack& pack, std::string_view chunk, std::set<TextureUse>& out)
{
    const geometry::GeometryLoader loader(pack, nullptr, geometry::DanglingReference::LeaveEmpty);
    for (const container::AssetRecord* record : loader.materials()) {
        Result<geometry::Material> material = loader.loadMaterial(record->chunk);
        if (!material) {
            continue;
        }
        // the role is told by the address of the slot, so the slots are read in place
        for (const geometry::TextureSlot& slot : material->textures) {
            if (slot.chunk == chunk) {
                out.insert(slotUse(*material, slot));
            }
        }
    }
}

void terrainUses(const container::Pack& pack, std::string_view chunk, std::set<TextureUse>& out)
{
    const container::AssetRecord* texture = pack.findRecord(chunk);
    const std::string name = texture ? str::toLower(texture->name) : std::string();
    for (const container::AssetRecord& set : pack.recordsOf(kTerrainItem)) {
        for (const container::Entry& field :
             set.record.flag == kTerrainSet ? set.record.list.entries : std::vector<container::Entry>{}) {
            const std::optional<container::List> block = field.id >= kFirstPictureField && field.size() > 4
                                                             ? container::parseList(pack.bytes(), field)
                                                             : std::nullopt;
            const container::Entry* named = block ? block->find(20) : nullptr;
            const container::Entry* byName = block ? block->find(21) : nullptr;
            const bool hit = named != nullptr
                                 ? container::readLengthString(pack.bytes(), *named) == chunk
                                 : byName != nullptr && !name.empty() &&
                                       str::toLower(container::readLengthString(pack.bytes(), *byName)) == name;
            if (hit) {
                out.insert(TextureUse::Terrain);
            }
        }
    }
}

bool namesPicture(const std::vector<ui::Control>& controls, std::string_view chunk)
{
    for (const ui::Control& control : controls) {
        for (const ui::Field& field : control.fields) {
            if (field.kind == ui::Field::Kind::Reference && field.reference.hasChunk &&
                field.reference.chunk == chunk) {
                return true;
            }
        }
        if (namesPicture(control.children, chunk)) {
            return true;
        }
    }
    return false;
}

void windowUses(const container::Pack& pack, std::string_view chunk, std::set<TextureUse>& out)
{
    const ui::LayoutLoader loader(pack);
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> layout = loader.load(record);
        if (layout && namesPicture(layout->roots, chunk)) {
            out.insert(TextureUse::Interface);
            return;
        }
    }
}

std::string formatList(const std::vector<image::PixelFormat>& formats)
{
    std::string out;
    for (const image::PixelFormat format : formats) {
        out += (out.empty() ? "" : ", ") + std::string(image::pixelFormatName(format));
    }
    return out.empty() ? std::string("none") : out;
}

std::string formatRefusal(image::PixelFormat format, const std::set<TextureUse>& uses)
{
    for (const TextureUse use : uses) {
        const std::vector<image::PixelFormat> held = heldFormats(use);
        if (std::find(held.begin(), held.end(), format) == held.end()) {
            return str::format("no {} of the game is {}: the game holds its {}s in {}", textureUseName(use),
                               image::pixelFormatName(format), textureUseName(use), formatList(held));
        }
    }
    return {};
}

/// The count of levels the form asks for a record of that size.
size_t levelCount(const TextureTarget& target, TextureForm::Levels levels, u32 width, u32 height)
{
    const size_t whole = wholeChain(width, height);
    switch (levels) {
    case TextureForm::Levels::Whole: return whole;
    case TextureForm::Levels::TopAlone: return 1;
    case TextureForm::Levels::Kept: break;
    }
    const size_t stored = target.levels.size();
    if (stored == wholeChain(target.width, target.height)) {
        return whole;
    }
    return stored == 1 ? 1 : std::min(stored, whole);
}

std::string topAloneRefusal(const std::set<TextureUse>& uses)
{
    for (const TextureUse use : uses) {
        if (!holdsTopLevelAlone(use)) {
            return str::format("no {} of the game holds its top level alone", textureUseName(use));
        }
    }
    return {};
}

/// The picture holds the levels of the shape in its format, each of the size
/// and the byte count the chain gives.
bool copiesInShape(const image::Image& picture, const TexturePlan& plan, size_t count)
{
    if (picture.cubeMap || picture.format != plan.format || picture.levels.size() < count) {
        return false;
    }
    u32 width = plan.width;
    u32 height = plan.height;
    for (size_t i = 0; i < count; ++i) {
        if (picture.levels[i].width != width || picture.levels[i].height != height ||
            picture.levels[i].data.size() != image::levelByteSize(plan.format, width, height)) {
            return false;
        }
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return true;
}

Status encodeShape(const image::Image& picture, const TextureForm& form, size_t count, TexturePlan& plan)
{
    Result<image::Rgba8Picture> top = image::topPicture(picture);
    if (!top) {
        return top.error();
    }
    image::Rgba8Picture source = form.turnNormal ? image::turnBlueNormalMap(std::move(*top)) : std::move(*top);
    plan.turned = form.turnNormal;
    plan.scaled = source.width != plan.width || source.height != plan.height;
    image::Rgba8Picture sized = image::scalePicture(source, plan.width, plan.height);
    if (sized.empty()) {
        return Error(str::format("the picture of {}x{} does not scale to {}x{}", source.width, source.height,
                                 plan.width, plan.height));
    }
    const bool punch = plan.target.punchThrough && plan.format == image::PixelFormat::Bc1 &&
                       plan.target.format == image::PixelFormat::Bc1;
    for (const image::Rgba8Picture& level : image::mipChain(std::move(sized), count)) {
        Result<Bytes> bytes =
            image::encodeLevel(level, plan.format, punch ? image::Bc1Alpha::PunchThrough : image::Bc1Alpha::Opaque);
        if (!bytes) {
            return bytes.error();
        }
        plan.levels.push_back(std::move(*bytes));
    }
    return Status::success();
}

/// The field ids of the first stored level record, in the order it keeps them.
Result<std::vector<u32>> levelFieldOrder(ByteSpan file, const TextureTarget& target)
{
    const std::optional<container::Record> record = container::parseRecord(file, target.record);
    const container::Entry* payload = record ? record->list.find(1) : nullptr;
    const std::optional<container::List> fields = payload ? container::parseList(file, *payload) : std::nullopt;
    const container::Entry* wrapper = fields ? fields->find(20) : nullptr;
    const std::optional<container::List> wrapped = wrapper ? container::parseList(file, *wrapper) : std::nullopt;
    const container::Entry* list = wrapped ? wrapped->find(1) : nullptr;
    const std::optional<container::List> levels = list ? container::parseList(file, *list) : std::nullopt;
    const std::optional<container::Record> first =
        levels && !levels->empty() ? container::parseRecord(file, levels->entries.front()) : std::nullopt;
    if (!first) {
        return Error(str::format("the level list of {} does not read", target.chunk));
    }
    std::vector<u32> out;
    for (const container::Entry& entry : first->list.entries) {
        out.push_back(entry.id);
    }
    return out;
}

/// The bytes of a level as the record keeps them: a block format dense, a
/// plain row padded to eight bytes with what the stored level of that place
/// keeps there when it has the width and the format, else zeros.
Bytes storedPixels(ByteSpan file, const TexturePlan& plan, size_t index)
{
    u32 width = plan.width;
    u32 height = plan.height;
    for (size_t i = 0; i < index; ++i) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    const Bytes& data = plan.levels[index];
    if (image::isCompressed(plan.format)) {
        return data;
    }
    const u64 pitch = image::storedRowPitch(plan.format, width);
    const size_t row = data.size() / std::max(1u, height);
    Bytes out(static_cast<size_t>(pitch) * height, 0);
    const bool keep = index < plan.target.levels.size() && plan.target.format == plan.format &&
                      plan.target.levels[index].width == width;
    for (u32 y = 0; y < height; ++y) {
        u8* to = out.data() + y * pitch;
        std::copy_n(data.data() + y * row, row, to);
        if (keep && y < plan.target.levels[index].height) {
            const u8* stored = file.data() + plan.target.levels[index].pixels.offset + y * pitch;
            std::copy(stored + row, stored + pitch, to + row);
        }
    }
    return out;
}

/// The numbers of a level record: its size and its format code.
struct LevelNumbers
{
    u32 width = 0;
    u32 height = 0;
    i32 code = 0;
};

Result<Bytes> levelRecordBytes(const std::vector<u32>& order, const LevelNumbers& numbers, const Bytes& pixels)
{
    const Bytes w = i32Bytes(static_cast<i32>(numbers.width));
    const Bytes h = i32Bytes(static_cast<i32>(numbers.height));
    const Bytes c = i32Bytes(numbers.code);
    std::vector<container::NewListEntry> entries;
    for (const u32 id : order) {
        const Bytes& value = id == 20 ? w : id == 21 ? h : id == 23 ? c : pixels;
        entries.push_back(container::NewListEntry{id, value});
    }
    Result<Bytes> list = container::buildList(entries);
    if (!list) {
        return list.error();
    }
    Bytes out(kLevelFlag.begin(), kLevelFlag.end());
    out.insert(out.end(), list->begin(), list->end());
    return out;
}

} // namespace

const char* textureUseName(TextureUse use)
{
    switch (use) {
    case TextureUse::Colour: return "colour map";
    case TextureUse::Normal: return "normal map";
    case TextureUse::Mask: return "mask";
    case TextureUse::Specular: return "specular colour";
    case TextureUse::Reflection: return "reflection";
    case TextureUse::Terrain: return "terrain picture";
    case TextureUse::Interface: return "interface picture";
    }
    return "use";
}

std::set<TextureUse> textureUses(const container::Pack& pack, std::string_view chunk)
{
    std::set<TextureUse> out;
    materialUses(pack, chunk, out);
    terrainUses(pack, chunk, out);
    windowUses(pack, chunk, out);
    return out;
}

std::vector<image::PixelFormat> heldFormats(TextureUse use)
{
    using image::PixelFormat;
    switch (use) {
    case TextureUse::Colour:
    case TextureUse::Normal:
        return {PixelFormat::Bc1, PixelFormat::Bc2, PixelFormat::Bc3, PixelFormat::Bgr8, PixelFormat::Bgra8};
    case TextureUse::Mask: return {PixelFormat::Bc1, PixelFormat::Bc2, PixelFormat::Bc3, PixelFormat::Bgr8};
    case TextureUse::Specular: return {PixelFormat::Bc1, PixelFormat::Bc2, PixelFormat::Bgr8};
    case TextureUse::Reflection: return {PixelFormat::Bc1};
    case TextureUse::Terrain: return {PixelFormat::Bc1, PixelFormat::Bc2, PixelFormat::Bc3, PixelFormat::Bgra8};
    case TextureUse::Interface: return {};
    }
    return {};
}

bool holdsTopLevelAlone(TextureUse use)
{
    return use == TextureUse::Colour || use == TextureUse::Normal || use == TextureUse::Mask ||
           use == TextureUse::Specular;
}

bool holdsAlpha(image::PixelFormat format)
{
    return format == image::PixelFormat::Bc2 || format == image::PixelFormat::Bc3 ||
           format == image::PixelFormat::Bgra8;
}

size_t wholeChain(u32 width, u32 height)
{
    size_t count = 1;
    for (; width > 1 || height > 1; ++count) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return count;
}

std::string sizeRefusal(u32 width, u32 height)
{
    if (!std::has_single_bit(width) || !std::has_single_bit(height)) {
        return str::format("{}x{} is no size of a texture of the game: both sides are powers of two", width, height);
    }
    if (std::min(width, height) < kSmallestSide || std::max(width, height) > kLargestSide) {
        return str::format("{}x{} is no size of a texture of the game: its sides run from {} to {}", width, height,
                           kSmallestSide, kLargestSide);
    }
    if (std::max(width, height) / std::min(width, height) > kWidestRatio) {
        return str::format("{}x{} is no size of a texture of the game: one side is at most {} times the other", width,
                           height, kWidestRatio);
    }
    return {};
}

bool TextureForm::reshapes() const
{
    return size != Size::Kept || format.has_value() || levels != Levels::Kept;
}

std::vector<std::string> TextureForm::words() const
{
    std::vector<std::string> out;
    if (size == Size::Picture) {
        out.emplace_back("size=picture");
    }
    if (format) {
        out.push_back("format=" + formatWord(*format));
    }
    if (levels != Levels::Kept) {
        out.emplace_back(levels == Levels::Whole ? "levels=whole" : "levels=top");
    }
    if (turnNormal) {
        out.emplace_back("normal=turn");
    }
    return out;
}

std::string formatWord(image::PixelFormat format)
{
    switch (format) {
    case image::PixelFormat::Bc1: return "dxt1";
    case image::PixelFormat::Bc2: return "dxt3";
    case image::PixelFormat::Bc3: return "dxt5";
    case image::PixelFormat::Bgr8: return "bgr";
    case image::PixelFormat::Bgra8: return "bgra";
    default: return image::pixelFormatName(format);
    }
}

Result<image::PixelFormat> formatOfWord(std::string_view word)
{
    for (const image::PixelFormat format : {image::PixelFormat::Bc1, image::PixelFormat::Bc2, image::PixelFormat::Bc3,
                                            image::PixelFormat::Bgr8, image::PixelFormat::Bgra8}) {
        if (str::toLower(word) == formatWord(format)) {
            return format;
        }
    }
    return Error(str::format("{} is no format of a texture: dxt1, dxt3, dxt5, bgr or bgra", word));
}

Status addFormWord(TextureForm& form, std::string_view word)
{
    if (word == "size=picture") {
        form.size = TextureForm::Size::Picture;
    } else if (word == "levels=whole" || word == "levels=top") {
        form.levels = word == "levels=whole" ? TextureForm::Levels::Whole : TextureForm::Levels::TopAlone;
    } else if (word == "normal=turn") {
        form.turnNormal = true;
    } else if (str::startsWith(word, "format=")) {
        Result<image::PixelFormat> format = formatOfWord(word.substr(7));
        if (!format) {
            return format.error();
        }
        form.format = *format;
    } else {
        return Error(str::format("{} asks nothing of a texture: size=picture, format=<dxt1|dxt3|dxt5|bgr|bgra>, "
                                 "levels=whole, levels=top or normal=turn",
                                 word));
    }
    return Status::success();
}

TextureShape shapeOf(const TextureTarget& target, const image::Image& picture, const TextureForm& form,
                     const std::set<TextureUse>& uses)
{
    TextureShape out;
    const bool fromPicture = form.size == TextureForm::Size::Picture && !picture.empty();
    out.width = fromPicture ? picture.levels.front().width : target.width;
    out.height = fromPicture ? picture.levels.front().height : target.height;
    out.format = form.format.value_or(target.format);
    out.levels = levelCount(target, form.levels, out.width, out.height);
    if (fromPicture) {
        out.refusal = sizeRefusal(out.width, out.height);
    }
    if (out.refusal.empty() && form.format) {
        out.refusal = formatRefusal(out.format, uses);
    }
    if (out.refusal.empty() && out.levels == 1 && target.levels.size() != 1) {
        out.refusal = topAloneRefusal(uses);
    }
    if (out.refusal.empty() && form.turnNormal && !holdsAlpha(out.format)) {
        out.refusal = str::format("a normal map turned keeps x in the alpha, which {} does not hold: ask a format with "
                                  "an alpha (dxt3, dxt5, bgra) or leave the picture as it is",
                                  image::pixelFormatName(out.format));
    }
    return out;
}

Result<TexturePlan> planTextureForm(const TextureTarget& target, const image::Image& picture, const TextureForm& form,
                                    const std::set<TextureUse>& uses)
{
    if (form.plain()) {
        return planTexture(target, picture);
    }
    const TextureFit fit = fitPicture(target, picture);
    if (!fit.refusal.empty()) {
        return Error(fit.refusal);
    }
    const TextureShape shape = shapeOf(target, picture, form, uses);
    if (!shape.refusal.empty()) {
        return Error(shape.refusal);
    }
    TexturePlan plan;
    plan.target = target;
    plan.width = shape.width;
    plan.height = shape.height;
    plan.format = shape.format;
    plan.relaid = shape.width != target.width || shape.height != target.height || shape.format != target.format ||
                  shape.levels != target.levels.size();
    plan.pictureWidth = fit.pictureWidth;
    plan.pictureHeight = fit.pictureHeight;
    plan.pictureFormat = fit.pictureFormat;
    if (!form.turnNormal && copiesInShape(picture, plan, shape.levels)) {
        plan.copied = true;
        for (size_t i = 0; i < shape.levels; ++i) {
            plan.levels.push_back(picture.levels[i].data);
        }
        return plan;
    }
    if (Status status = encodeShape(picture, form, shape.levels, plan); !status) {
        return status.error();
    }
    return plan;
}

Result<Bytes> textureLevelList(const EditableFile& file, const TexturePlan& plan)
{
    Result<std::vector<u32>> order = levelFieldOrder(file.bytes(), plan.target);
    const std::optional<i32> code = image::formatCode(plan.format);
    if (!order || !code) {
        return Error(order ? str::format("{} is no format of a texture record", image::pixelFormatName(plan.format))
                           : order.error().message);
    }
    std::vector<Bytes> records;
    u32 width = plan.width;
    u32 height = plan.height;
    for (size_t i = 0; i < plan.levels.size(); ++i) {
        Result<Bytes> level =
            levelRecordBytes(*order, LevelNumbers{width, height, *code}, storedPixels(file.bytes(), plan, i));
        if (!level) {
            return level.error();
        }
        records.push_back(std::move(*level));
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    std::vector<container::NewListEntry> entries;
    for (size_t i = 0; i < records.size(); ++i) {
        entries.push_back(container::NewListEntry{static_cast<u32>(i), records[i]});
    }
    Result<Bytes> levels = container::buildList(entries);
    if (!levels) {
        return levels.error();
    }
    const container::NewListEntry wrap{1, *levels};
    return container::buildList(std::span(&wrap, 1));
}

Result<container::EntryReplacement> writeTextureLevels(const EditableFile& file, const TexturePlan& plan)
{
    Result<RecordPlace> record = findRecord(file, plan.target.record, Scope::Pack);
    Result<FieldPlace> place = record ? placeInRecord(file, *record, "1/20") : Result<FieldPlace>(record.error());
    Result<Bytes> list = place ? textureLevelList(file, plan) : Result<Bytes>(place.error());
    if (!list) {
        return list.error();
    }
    return replaceAt(file, *place, *list);
}

} // namespace th::lab
