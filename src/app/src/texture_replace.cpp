#include "texture_replace.hpp"

#include <th/core/strings.hpp>
#include <th/image/encode.hpp>

#include <algorithm>
#include <array>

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

namespace {

std::string shapeText(u32 width, u32 height, image::PixelFormat format, size_t levels)
{
    return str::format("{}x{} {}, {} level{}", width, height, image::pixelFormatName(format), levels,
                       levels == 1 ? "" : "s");
}

/// The note of a picture that looks like a normal map of the blue kind.
std::string blueText(const OfferInput& input, bool turned)
{
    if (input.normalMapOf.empty()) {
        return {};
    }
    Result<image::Rgba8Picture> top = image::topPicture(input.picture);
    if (!top || !image::looksLikeBlueNormalMap(*top)) {
        return {};
    }
    return turned ? "\n\nThe picture looks like a normal map of the blue kind (x in red, y in green, z in blue) and is "
                    "turned into the layout of the game: x into the alpha, y kept in the green."
                  : "\n\nThe picture looks like a normal map of the blue kind (x in red, y in green, z in blue). It "
                    "goes channel for channel unless it is turned into the layout of the game (normal=turn).";
}

} // namespace

ReplaceOffer formOffer(const OfferInput& input, const lab::TextureForm& form)
{
    const lab::TextureTarget& target = input.target;
    if (form.plain()) {
        ReplaceOffer offer =
            replaceOffer(target, lab::fitPicture(target, input.picture), input.pictureName, input.normalMapOf);
        offer.text += offer.refusal.empty() ? blueText(input, false) : std::string();
        return offer;
    }
    const lab::TextureFit fit = lab::fitPicture(target, input.picture);
    if (!fit.refusal.empty()) {
        return ReplaceOffer{fit.refusal, {}};
    }
    const lab::TextureShape shape = lab::shapeOf(target, input.picture, form, input.uses);
    if (!shape.refusal.empty()) {
        return ReplaceOffer{shape.refusal, {}};
    }
    const bool scaled = fit.pictureWidth != shape.width || fit.pictureHeight != shape.height;
    std::string how = scaled ? str::format("scaled to {}x{}", shape.width, shape.height)
                             : str::format("kept at {}x{}", shape.width, shape.height);
    if (shape.levels > 1) {
        how += str::format(", its {} levels made by halving", shape.levels);
    }
    how += str::format(" and encoded as {}", image::pixelFormatName(shape.format));
    const bool reshaped = shape.width != target.width || shape.height != target.height ||
                          shape.format != target.format || shape.levels != target.levels.size();
    ReplaceOffer offer;
    offer.text = str::format(
        "The picture of {} ({}) is replaced by {} ({}x{} {}), {}.", target.name.empty() ? target.chunk : target.name,
        shapeText(target.width, target.height, target.format, target.levels.size()), input.pictureName,
        fit.pictureWidth, fit.pictureHeight, image::pixelFormatName(fit.pictureFormat), how);
    offer.text += reshaped ? str::format(" The record goes to {}: its list of levels is written anew.",
                                         shapeText(shape.width, shape.height, shape.format, shape.levels))
                           : std::string(" The record keeps its size, format and level count.");
    offer.text += blueText(input, form.turnNormal);
    return offer;
}

FormChoices formChoices(const OfferInput& input)
{
    FormChoices out;
    const lab::TextureTarget& target = input.target;
    const u32 width = input.picture.empty() ? 0 : input.picture.levels.front().width;
    const u32 height = input.picture.empty() ? 0 : input.picture.levels.front().height;
    out.pictureSizeNote = lab::sizeRefusal(width, height);
    out.pictureSize = out.pictureSizeNote.empty() && (width != target.width || height != target.height);
    std::set<image::PixelFormat> held{image::PixelFormat::Bc1, image::PixelFormat::Bc2, image::PixelFormat::Bc3,
                                      image::PixelFormat::Bgr8, image::PixelFormat::Bgra8};
    for (const lab::TextureUse use : input.uses) {
        const std::vector<image::PixelFormat> formats = lab::heldFormats(use);
        std::erase_if(held, [&](image::PixelFormat format) {
            return std::find(formats.begin(), formats.end(), format) == formats.end();
        });
    }
    out.formats.assign(held.begin(), held.end());
    out.topAlone =
        target.levels.size() != 1 && std::all_of(input.uses.begin(), input.uses.end(),
                                                 [](lab::TextureUse use) { return lab::holdsTopLevelAlone(use); });
    out.wholeChain = target.levels.size() != lab::wholeChain(target.width, target.height);
    Result<image::Rgba8Picture> top = image::topPicture(input.picture);
    out.blueNormal = !input.normalMapOf.empty() && top && image::looksLikeBlueNormalMap(*top);
    return out;
}

bool offersTurn(const FormChoices& choices, image::PixelFormat format)
{
    return choices.blueNormal && lab::holdsAlpha(format);
}

std::string cubeFacesText(const std::vector<std::string>& names)
{
    static constexpr std::array<std::string_view, 6> kFaces{"+X", "-X", "+Y", "-Y", "+Z", "-Z"};
    std::string out;
    for (size_t i = 0; i < names.size() && i < kFaces.size(); ++i) {
        out += (out.empty() ? "" : ", ") + std::string(kFaces[i]) + " " + names[i];
    }
    return out;
}

Result<std::vector<size_t>> cubeFaceOrder(const std::vector<std::string>& names)
{
    static constexpr std::array<std::string_view, 6> kSuffixes{"_posx", "_negx", "_posy", "_negy", "_posz", "_negz"};
    if (names.size() != kSuffixes.size()) {
        return Error(str::format("a cube map takes six pictures, one a face; {} given", names.size()));
    }
    std::vector<size_t> order;
    for (const std::string_view suffix : kSuffixes) {
        size_t found = names.size();
        for (size_t i = 0; i < names.size(); ++i) {
            const std::string name = str::toLower(names[i]);
            const size_t dot = name.rfind('.');
            const std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
            if (str::endsWith(stem, suffix)) {
                found = found == names.size() ? i : names.size() + 1;
            }
        }
        if (found >= names.size()) {
            return Error(str::format("the six pictures name each face once by the end of their names, _posx, _negx, "
                                     "_posy, _negy, _posz and _negz, as the export writes them; {} is {}",
                                     suffix, found == names.size() ? "missing" : "named twice"));
        }
        order.push_back(found);
    }
    return order;
}

} // namespace th::app
