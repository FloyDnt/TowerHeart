#pragma once

#include <th/lab/texture_edit.hpp>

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

} // namespace th::app
