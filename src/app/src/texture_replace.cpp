#include "texture_replace.hpp"

#include <th/core/strings.hpp>

namespace th::app {
namespace {

std::string encodedText(const lab::TextureTarget& target, const lab::TextureFit& fit)
{
    std::string out = fit.scaled ? str::format("scaled to {}x{}", target.width, target.height)
                                 : str::format("kept at {}x{}", target.width, target.height);
    if (target.levels.size() > 1) {
        out += str::format(", its {} levels made by halving", target.levels.size());
    }
    out += str::format(" and encoded as {}", image::pixelFormatName(target.format));
    if (target.punchThrough) {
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

ReplaceOffer replaceOffer(const lab::TextureTarget& target, const lab::TextureFit& fit, std::string_view pictureName,
                          const std::vector<std::string>& normalMapOf)
{
    ReplaceOffer offer;
    offer.refusal = fit.refusal;
    if (!offer.refusal.empty()) {
        return offer;
    }
    const std::string what = str::format("{} ({}x{} {})", pictureName, fit.pictureWidth, fit.pictureHeight,
                                         image::pixelFormatName(fit.pictureFormat));
    const std::string how = fit.copied ? std::string("copied level by level, byte for byte") : encodedText(target, fit);
    offer.text = str::format("The picture of {} ({}x{} {}, {} level{}) is replaced by {}, {}. The record keeps its "
                             "size, format and level count.{}",
                             target.name.empty() ? target.chunk : target.name, target.width, target.height,
                             image::pixelFormatName(target.format), target.levels.size(),
                             target.levels.size() == 1 ? "" : "s", what, how, normalMapText(normalMapOf));
    return offer;
}

} // namespace th::app
