#pragma once

#include <th/project/catalog.hpp>

#include <cstddef>
#include <string>

namespace th::app {

/// The packs of the installation the catalog could not open and left out;
/// each has a line among Catalog::warnings().
[[nodiscard]] size_t packsLeftOut(const project::Catalog& catalog);

/// The status line once a catalog is adopted: "192 packs, 67404 assets", and
/// how many files it left out when there are any.
[[nodiscard]] std::string catalogStatusText(const project::Catalog& catalog);

} // namespace th::app
