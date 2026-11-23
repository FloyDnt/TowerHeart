#pragma once

#include <th/core/result.hpp>
#include <th/lab/texture_edit.hpp>
#include <th/lab/texture_forms.hpp>

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// What the document asks before a picture replaces the texture: the sentence
/// that says what will be written, or why the picture does not go.
struct ReplaceOffer
{
    std::string refusal;
    std::string text;
};

/// The offer for a picture named `pictureName` (a file name, or the pack and
/// the chunk of a texture of the game) made from what the session will write:
/// `target` the texture as the session finds it (lab::textureTarget()), `fit`
/// what the picture makes of it (lab::fitPicture(), the rule lab::planTexture()
/// writes by). The record keeps its size, format and level count; a copy level
/// by level is said where the fit copies, else the size the picture is scaled
/// to, the levels and the format. `normalMapOf` names the materials of the
/// pack that read the texture as a normal map, with the layout the game reads
/// such a picture in. The refusal is the one of the fit.
[[nodiscard]] ReplaceOffer replaceOffer(const lab::TextureTarget& target, const lab::TextureFit& fit,
                                        std::string_view pictureName, const std::vector<std::string>& normalMapOf);

/// What a replace is asked about: the texture as the session finds it, the
/// picture, the uses of the texture in its pack and the materials that read it
/// as a normal map.
struct OfferInput
{
    lab::TextureTarget target;
    image::Image picture;
    std::string pictureName;
    std::set<lab::TextureUse> uses;
    std::vector<std::string> normalMapOf;
};

/// The offer of a replace in the form asked, by the rule the session writes by
/// (lab::shapeOf(), lab::planTextureForm()): the plain way as replaceOffer()
/// says it, a form with the size, the format and the levels the record goes
/// to. A picture that looks like a normal map of the blue kind going into a
/// texture read as a normal map is said, turned or not.
[[nodiscard]] ReplaceOffer formOffer(const OfferInput& input, const lab::TextureForm& form);

/// What the question offers beside the plain way, from what the game holds for
/// the uses of the texture: the size of the picture (when it differs from the
/// record and the game holds it), the formats, the top level alone, and the
/// turn of a normal map of the blue kind (when the picture looks like one and
/// the texture is read as a normal map).
struct FormChoices
{
    bool pictureSize = false;
    std::string pictureSizeNote; // why the size of the picture is not offered
    std::vector<image::PixelFormat> formats;
    bool topAlone = false;
    bool wholeChain = false;
    bool blueNormal = false;
};

[[nodiscard]] FormChoices formChoices(const OfferInput& input);

/// The turn of a normal map of the blue kind is offered for a record of that
/// format: the picture looks like one and the format holds the alpha x goes to.
[[nodiscard]] bool offersTurn(const FormChoices& choices, image::PixelFormat format);

/// Which picture goes to which face, the names given in the order of the
/// faces (+X, -X, +Y, -Y, +Z, -Z, the order of a DDS cube map): "+X sky_posx.png,
/// -X sky_negx.png, ...".
[[nodiscard]] std::string cubeFacesText(const std::vector<std::string>& names);

/// The six faces of a cube map in the order of a DDS cube map, +X, -X, +Y, -Y,
/// +Z, -Z, told by the end of each file name as the export writes them
/// (`_posx`, `_negx`, `_posy`, `_negy`, `_posz`, `_negz`, before the
/// extension): the index into `names` of each face in that order. Refused for
/// another count and for names that do not tell every face once.
[[nodiscard]] Result<std::vector<size_t>> cubeFaceOrder(const std::vector<std::string>& names);

} // namespace th::app
