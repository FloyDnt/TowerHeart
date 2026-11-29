#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace th::cli {

/// A page of the guide, baked into the tool when it is built: its id is the
/// file name without .md, its title the text of its first heading, its summary
/// the first sentence of the paragraph under that heading.
struct GuidePage
{
    std::string_view id;
    std::string title;
    std::string summary;
    std::string_view text;
};

/// No page is larger: a page fits the result of one call of the server.
inline constexpr size_t kLargestGuidePage = 60 * 1024;

/// The uri of a page as the server offers it is this and the id.
inline constexpr std::string_view kGuideUriPrefix = "towerheart://guide/";

/// Every page in the order of its id.
[[nodiscard]] std::span<const GuidePage> guidePages();
/// The page of that id; null for an id no page has.
[[nodiscard]] const GuidePage* findGuidePage(std::string_view id);

} // namespace th::cli
