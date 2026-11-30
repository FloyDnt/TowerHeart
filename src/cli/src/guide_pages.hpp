#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

/// A line of a page that holds the text searched for.
struct GuideLine
{
    std::string_view page;
    /// The heading the line stands under, or the line itself when it is one.
    std::string heading;
    /// Counted from 1.
    size_t line = 0;
    std::string text;
};

/// The lines that hold the text, case aside, in the order of the pages and
/// their lines: at most `limit` of them (every one for 0), and how many there
/// are in all.
struct GuideSearch
{
    std::vector<GuideLine> lines;
    size_t found = 0;
};

[[nodiscard]] GuideSearch searchGuide(std::string_view text, size_t limit);
/// The same over the pages given.
[[nodiscard]] GuideSearch searchGuidePages(std::span<const GuidePage> pages, std::string_view text, size_t limit);

} // namespace th::cli
