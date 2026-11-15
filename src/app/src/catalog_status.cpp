#include "catalog_status.hpp"

#include <algorithm>

namespace th::app {

size_t packsLeftOut(const project::Catalog& catalog)
{
    // a pack that opens gives one summary, one that does not gives a warning
    const auto packs = std::count_if(catalog.files().begin(), catalog.files().end(),
                                     [](const ContentFile& f) { return f.kind == ContentKind::ResourcePack; });
    const size_t read = catalog.packs().size();
    return static_cast<size_t>(packs) > read ? static_cast<size_t>(packs) - read : 0;
}

std::string catalogStatusText(const project::Catalog& catalog)
{
    std::string text =
        std::to_string(catalog.packs().size()) + " packs, " + std::to_string(catalog.assets().size()) + " assets";
    if (const size_t left = packsLeftOut(catalog); left > 0) {
        text += "; " + std::to_string(left) + (left == 1 ? " file" : " files") + " left out, see the Console";
    }
    return text;
}

} // namespace th::app
