#include "guide_pages.hpp"

#include "guide_baked.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <string_view>
#include <vector>

namespace th::cli {

namespace {

/// The lines of a text, a line feed ending each but perhaps the last.
std::vector<std::string_view> linesOf(std::string_view text)
{
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        lines.push_back(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return lines;
}

/// The text of a heading line ("## Maps" is "Maps"); empty for a line that is
/// no heading.
std::string headingText(std::string_view line)
{
    const size_t hashes = line.find_first_not_of('#');
    if (hashes == 0 || hashes == std::string_view::npos || line[hashes] != ' ') {
        return {};
    }
    return str::trim(line.substr(hashes));
}

/// The first sentence of the first paragraph behind the title, its lines
/// joined.
std::string summaryOf(const std::vector<std::string_view>& lines)
{
    std::string paragraph;
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string line = str::trim(lines[i]);
        if (line.empty() && !paragraph.empty()) {
            break;
        }
        if (!line.empty()) {
            paragraph += (paragraph.empty() ? "" : " ") + line;
        }
    }
    const size_t stop = paragraph.find(". ");
    return stop == std::string::npos ? paragraph : paragraph.substr(0, stop + 1);
}

std::vector<GuidePage> bakedPages()
{
    std::vector<GuidePage> pages;
    for (const baked::BakedPage& baked : baked::kPages) {
        GuidePage page;
        page.id = baked.id;
        page.text = std::string_view(reinterpret_cast<const char*>(baked.bytes), baked.size);
        const std::vector<std::string_view> lines = linesOf(page.text);
        page.title = lines.empty() ? std::string() : headingText(lines.front());
        page.summary = summaryOf(lines);
        pages.push_back(std::move(page));
    }
    return pages;
}

bool isFence(std::string_view line)
{
    return str::startsWith(str::trim(line), "```");
}

} // namespace

std::span<const GuidePage> guidePages()
{
    static const std::vector<GuidePage> pages = bakedPages();
    return pages;
}

const GuidePage* findGuidePage(std::string_view id)
{
    const std::span<const GuidePage> pages = guidePages();
    const auto found = std::find_if(pages.begin(), pages.end(), [id](const GuidePage& page) { return page.id == id; });
    return found == pages.end() ? nullptr : &*found;
}

GuideSearch searchGuide(std::string_view text, size_t limit)
{
    return searchGuidePages(guidePages(), text, limit);
}

GuideSearch searchGuidePages(std::span<const GuidePage> pages, std::string_view text, size_t limit)
{
    GuideSearch out;
    const std::string wanted = str::toLower(text);
    for (const GuidePage& page : pages) {
        std::string heading = page.title;
        bool inCode = false;
        const std::vector<std::string_view> lines = linesOf(page.text);
        for (size_t i = 0; i < lines.size(); ++i) {
            // a line of a block of code that starts with # is no heading
            inCode = isFence(lines[i]) ? !inCode : inCode;
            if (std::string named = inCode ? std::string() : headingText(lines[i]); !named.empty()) {
                heading = std::move(named);
            }
            if (str::toLower(lines[i]).find(wanted) == std::string::npos) {
                continue;
            }
            ++out.found;
            if (limit == 0 || out.lines.size() < limit) {
                out.lines.push_back({page.id, heading, i + 1, std::string(lines[i])});
            }
        }
    }
    return out;
}

} // namespace th::cli
