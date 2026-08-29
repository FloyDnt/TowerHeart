#include "material_view.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <sstream>

namespace th::app {
namespace {

/// Shader classes on which field 42 holds a normal map; on the others it is a
/// number and the normal map, if any, sits in field 50.
constexpr std::array<u8, 5> kNormalMapIn42{15, 18, 36, 38, 54};
/// The same for field 50.
constexpr std::array<u8, 3> kNormalMapIn50{10, 18, 42};

template <size_t N>
bool holds(const std::array<u8, N>& classes, u8 shaderClass)
{
    return std::find(classes.begin(), classes.end(), shaderClass) != classes.end();
}

std::string fieldKey(u32 field, std::string_view label)
{
    std::string key = std::to_string(field);
    if (!label.empty()) {
        key += ' ';
        key += label;
    }
    return key;
}

} // namespace

std::string_view materialSlotLabel(u32 field, u8 shaderClass)
{
    switch (field) {
    case geometry::materialSlot::kDiffuse: return "diffuse";
    case geometry::materialSlot::kNormalMap: return holds(kNormalMapIn42, shaderClass) ? "normal map" : "";
    case geometry::materialSlot::kReflectionMap: return "reflection map";
    case geometry::materialSlot::kSpecularMask: return "specular mask";
    case geometry::materialSlot::kSpecularColor: return "specular colour";
    case geometry::materialSlot::kSecondMap: return holds(kNormalMapIn50, shaderClass) ? "normal map" : "";
    default: return "";
    }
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

    rows.push_back({MaterialRowKind::Property, "Shader class", std::to_string(material.shaderClass), {}, -1});

    std::string flags = "-"; // 852 records of the game carry no field 40 at all
    if (material.flags) {
        std::ostringstream out;
        out << "0x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<u32>(*material.flags);
        flags = out.str();
    }
    rows.push_back({MaterialRowKind::Property, "Flags", std::move(flags), {}, -1});

    for (const geometry::MaterialScalar& scalar : material.scalars) {
        rows.push_back({MaterialRowKind::Scalar, std::to_string(scalar.field), materialNumber(scalar.value), {}, -1});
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
