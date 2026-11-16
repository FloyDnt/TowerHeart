#pragma once

#include <th/image/image.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// The texture a picture is offered to: the picture the document shows and
/// what it knows of the record around it.
struct ReplaceSubject
{
    const image::Image* stored = nullptr;
    std::string recordClass; // "(61,0,65,0)"; empty for a loose .dds
    std::string name;        // the name of the record
    /// The materials of the pack that read the texture as a normal map.
    std::vector<std::string> normalMapOf;
};

/// What the document asks before a picture replaces the texture: the sentence
/// that says what will be written, or why the texture takes no picture.
struct ReplaceOffer
{
    std::string refusal;
    std::string text;
};

/// The offer for `picture`, named `pictureName` (a file name, or the pack and
/// the chunk of a texture of the game). The record keeps its size, format and
/// level count: a picture of that format and size with as many levels is
/// copied level by level, any other is scaled to the size, its levels made by
/// halving and encoded into the format, the way lab::planTexture() writes
/// them. A material that reads the texture as a normal map is named, with the
/// layout the game reads such a picture in. Refused for a picture that is no
/// texture record (a cube map, an interface picture, a loose file) and for a
/// picture without pixels or one of six faces.
[[nodiscard]] ReplaceOffer replaceOffer(const ReplaceSubject& subject, const image::Image& picture,
                                        std::string_view pictureName);

} // namespace th::app
