#pragma once

#include <th/core/asset.hpp>
#include <th/core/types.hpp>

#include <optional>

class QMimeData;

namespace th::app {

/// The mime type of a template dragged out of the Assets panel: the data is
/// the global id of the template in decimal, the text its name. The viewport
/// of the open map takes the drop and makes an entity of it.
inline constexpr const char* kTemplateMimeType = "application/x-towerheart-template";

/// The global id a drag carries, or none when the data is no template.
[[nodiscard]] std::optional<u32> templateIdOf(const QMimeData* mime);

/// The mime type of a texture dragged out of the Assets panel: the data is the
/// key of the asset ("<file>|<chunk>"), the text its name. The texture
/// document takes the drop and makes the picture it shows the dragged one.
inline constexpr const char* kTextureMimeType = "application/x-towerheart-texture";

/// The key of the texture a drag carries, or none when the data is no texture.
[[nodiscard]] std::optional<AssetRef> textureRefOf(const QMimeData* mime);

} // namespace th::app
