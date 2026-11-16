#include "texture_replace.hpp"

#include <th/core/strings.hpp>
#include <th/image/encode.hpp>

#include <algorithm>

namespace th::app {
namespace {

constexpr std::string_view kTextureClass = "(61,0,65,0)";
constexpr std::string_view kCubeMapClass = "(153,0,65,0)";

std::string refusalOf(const ReplaceSubject& subject, const image::Image& picture)
{
    if (subject.stored == nullptr) {
        return "no texture is open";
    }
    if (subject.recordClass == kCubeMapClass) {
        return "this is a cube map: its six faces are not replaced by one picture";
    }
    if (subject.recordClass.empty()) {
        return "this is a loose file beside the packs: only a texture record of a pack takes a picture";
    }
    if (subject.recordClass != kTextureClass) {
        return str::format("this is an interface picture {}: only a texture (61,0,65,0) takes a picture",
                           subject.recordClass);
    }
    if (picture.empty() || picture.width == 0 || picture.height == 0) {
        return "the picture holds no pixels";
    }
    if (picture.cubeMap) {
        return "the picture is a cube map: which of its six faces would be the picture is not known";
    }
    return {};
}

bool copiesAsStored(const image::Image& stored, const image::Image& picture)
{
    if (picture.format != stored.format || picture.levels.size() < stored.levels.size()) {
        return false;
    }
    for (size_t i = 0; i < stored.levels.size(); ++i) {
        if (picture.levels[i].width != stored.levels[i].width || picture.levels[i].height != stored.levels[i].height) {
            return false;
        }
    }
    return true;
}

std::string encodedText(const image::Image& stored, const image::Image& picture)
{
    std::string out = picture.width == stored.width && picture.height == stored.height
                          ? str::format("kept at {}x{}", stored.width, stored.height)
                          : str::format("scaled to {}x{}", stored.width, stored.height);
    if (stored.levels.size() > 1) {
        out += str::format(", its {} levels made by halving", stored.levels.size());
    }
    out += str::format(" and encoded as {}", image::pixelFormatName(stored.format));
    const bool punch = stored.format == image::PixelFormat::Bc1 &&
                       std::any_of(stored.levels.begin(), stored.levels.end(),
                                   [](const image::MipLevel& level) { return image::usesPunchThrough(level); });
    if (punch) {
        out += ", a texel with an alpha under 128 left out as the stored picture leaves texels out";
    }
    return out;
}

std::string normalMapText(const std::vector<std::string>& materials)
{
    if (materials.empty()) {
        return {};
    }
    std::string names;
    for (const std::string& name : materials) {
        names += (names.empty() ? "" : ", ") + name;
    }
    return str::format(
        "\n\nThe material{} {} of this pack read{} it as a normal map: the game takes x from the alpha and y from the "
        "green of the picture. The picture is written channel for channel, so a normal map with x, "
        "y and z in red, green and blue does not fit.",
        materials.size() == 1 ? "" : "s", names, materials.size() == 1 ? "s" : "");
}

} // namespace

ReplaceOffer replaceOffer(const ReplaceSubject& subject, const image::Image& picture, std::string_view pictureName)
{
    ReplaceOffer offer;
    offer.refusal = refusalOf(subject, picture);
    if (!offer.refusal.empty()) {
        return offer;
    }
    const image::Image& stored = *subject.stored;
    const std::string what = str::format("{} ({}x{} {})", pictureName, picture.width, picture.height,
                                         image::pixelFormatName(picture.format));
    const std::string how = copiesAsStored(stored, picture) ? std::string("copied level by level, byte for byte")
                                                            : encodedText(stored, picture);
    offer.text = str::format("The picture of {} ({}x{} {}, {} level{}) is replaced by {}, {}. The record keeps its "
                             "size, format and level count.{}",
                             subject.name, stored.width, stored.height, image::pixelFormatName(stored.format),
                             stored.levels.size(), stored.levels.size() == 1 ? "" : "s", what, how,
                             normalMapText(subject.normalMapOf));
    return offer;
}

} // namespace th::app
