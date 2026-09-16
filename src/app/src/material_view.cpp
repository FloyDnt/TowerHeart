#include "material_view.hpp"

#include <th/geometry/material_class.hpp>
#include <th/lab/schema.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <iomanip>
#include <sstream>

namespace th::app {
namespace {

/// "specularColorMap" -> "specular color map": the schema names are camel
/// case identifiers, the section speaks in words.
std::string words(std::string_view name)
{
    std::string out;
    for (const char c : name) {
        if (std::isupper(static_cast<unsigned char>(c)) != 0) {
            if (!out.empty()) {
                out.push_back(' ');
            }
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

/// The schema entry of a field of the class, null when the schema does not
/// name it.
const lab::FieldEntry* entryOf(u32 field, u8 shaderClass)
{
    return lab::fieldEntry(std::array<u8, 4>{shaderClass, 6, 65, 0}, std::to_string(field), lab::Scope::Pack);
}

std::string fieldKey(u32 field, const std::string& label)
{
    std::string key = std::to_string(field);
    if (!label.empty()) {
        key += ' ';
        key += label;
    }
    return key;
}

std::string hexByte(u8 value)
{
    std::ostringstream out;
    out << "0x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<u32>(value);
    return out.str();
}

} // namespace

std::string materialSlotLabel(u32 field, u8 shaderClass)
{
    // a slot is named only where the schema of the class holds a reference
    // there: the same id is a number on another class
    const lab::FieldEntry* entry = entryOf(field, shaderClass);
    if (entry == nullptr || (entry->type != lab::FieldType::Ref && entry->type != lab::FieldType::Empty)) {
        return {};
    }
    return words(entry->name);
}

std::string materialNumberLabel(u32 field, u8 shaderClass)
{
    const lab::FieldEntry* entry = entryOf(field, shaderClass);
    if (entry == nullptr || (entry->type != lab::FieldType::Float32 && entry->type != lab::FieldType::Int32)) {
        return {};
    }
    return words(entry->name);
}

std::string materialNumber(f32 value)
{
    std::ostringstream out;
    out << value;
    return out.str();
}

std::vector<MaterialRow> materialRows(const geometry::Material& material)
{
    std::vector<MaterialRow> rows;
    rows.reserve(material.textures.size() + material.scalars.size() + 2);

    std::string shaderClass = std::to_string(material.shaderClass);
    if (const geometry::MaterialClass* type = geometry::materialClass(material.shaderClass); type != nullptr) {
        shaderClass += ' ';
        shaderClass += type->name;
    }
    rows.push_back({MaterialRowKind::Property, "Shader class", std::move(shaderClass), {}, -1});

    std::string blend = "-"; // 852 records of the game carry no field 40 at all
    if (material.flags) {
        blend = hexByte(*material.flags);
        blend += ' ';
        blend += words(geometry::blendModeName(geometry::blendModeOf(material)));
    }
    rows.push_back({MaterialRowKind::Property, "Blend mode", std::move(blend), {}, -1});

    for (const geometry::MaterialScalar& scalar : material.scalars) {
        rows.push_back({MaterialRowKind::Scalar,
                        fieldKey(scalar.field, materialNumberLabel(scalar.field, material.shaderClass)),
                        materialNumber(scalar.value),
                        {},
                        -1});
    }

    for (size_t i = 0; i < material.textures.size(); ++i) {
        const geometry::TextureSlot& slot = material.textures[i];
        MaterialRow row;
        row.kind = MaterialRowKind::Texture;
        row.key = fieldKey(slot.field, materialSlotLabel(slot.field, material.shaderClass));
        // one slot of the game carries a name and no chunk, and a slot named
        // by no reachable pack is data, not an error
        row.value = slot.name.empty() ? slot.chunk : slot.name;
        row.note = slot.resolved ? std::string() : "missing";
        row.slot = static_cast<int>(i);
        rows.push_back(std::move(row));
    }
    return rows;
}

TextureFrame scaleFrame(const TextureFrame& frame, u32 maxSide)
{
    const u32 side = std::max(frame.width, frame.height);
    if (side == 0 || maxSide == 0) {
        return {};
    }
    if (side <= maxSide) {
        return frame;
    }

    TextureFrame out;
    out.width = std::max(1u, frame.width * maxSide / side);
    out.height = std::max(1u, frame.height * maxSide / side);
    out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
    for (u32 y = 0; y < out.height; ++y) {
        const u32 y0 = y * frame.height / out.height;
        const u32 y1 = std::max(y0 + 1, (y + 1) * frame.height / out.height);
        for (u32 x = 0; x < out.width; ++x) {
            const u32 x0 = x * frame.width / out.width;
            const u32 x1 = std::max(x0 + 1, (x + 1) * frame.width / out.width);
            std::array<u32, 4> sum{0, 0, 0, 0};
            for (u32 sy = y0; sy < y1; ++sy) {
                for (u32 sx = x0; sx < x1; ++sx) {
                    const u8* src = frame.pixels.data() + (static_cast<size_t>(sy) * frame.width + sx) * 4;
                    for (size_t c = 0; c < 4; ++c) {
                        sum[c] += src[c];
                    }
                }
            }
            const u32 count = (x1 - x0) * (y1 - y0);
            u8* dst = out.pixels.data() + (static_cast<size_t>(y) * out.width + x) * 4;
            for (size_t c = 0; c < 4; ++c) {
                dst[c] = static_cast<u8>((sum[c] + count / 2) / count);
            }
        }
    }
    return out;
}

} // namespace th::app
