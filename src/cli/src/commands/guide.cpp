#include "commands.hpp"
#include "guide_pages.hpp"

#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <string>

namespace th::cli {

namespace {

constexpr Argument kPageArguments[] = {
    {.name = "page", .kind = Kind::Text, .meaning = "the id of a page, as the list of the pages gives it"},
};
constexpr Option kListOptions[] = {kJsonOption};
constexpr Option kSearchOptions[] = {
    {.name = "search",
     .kind = Kind::Text,
     .placeholder = "<text>",
     .required = true,
     .meaning = "the text the lines hold, case aside"},
    {.name = "limit",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "lines to print, 0 for every one; 100 unless given"},
    kJsonOption,
};

constexpr Form kGuideForms[] = {
    {.id = "guide",
     .usage = "thcli guide [--json]",
     .description = "the pages of the guide baked into the tool: id, title, size and what each holds",
     .options = kListOptions},
    {.id = "guide.page",
     .usage = "thcli guide <page> [--json]",
     .description = "a page of the guide as it is written, in Markdown",
     .arguments = kPageArguments,
     .options = kListOptions},
    {.id = "guide.search",
     .usage = "thcli guide --search <text> [--limit N] [--json]",
     .description = "the lines of the guide that hold a text, case aside, each with its page, the heading above it "
                    "and its line",
     .options = kSearchOptions},
};

int listPages(bool asJson)
{
    json::Value pages = json::Value::array();
    // the column of the ids as wide as the longest of them and two blanks
    size_t width = 0;
    for (const GuidePage& page : guidePages()) {
        width = std::max(width, page.id.size() + 2);
    }
    for (const GuidePage& page : guidePages()) {
        if (!asJson) {
            line("{}{} bytes  {}", padRight(std::string(page.id), width), page.text.size(), page.title);
            line("{}{}", padRight("", width), page.summary);
            continue;
        }
        json::Value row = json::Value::object();
        row.set("id", page.id);
        row.set("title", page.title);
        row.set("bytes", page.text.size());
        row.set("summary", page.summary);
        pages.push(std::move(row));
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("pages", std::move(pages));
        printJson(out);
    }
    return 0;
}

int showPage(const std::string& id, bool asJson)
{
    const GuidePage* page = findGuidePage(id);
    if (page == nullptr) {
        return fail(id + " is no page of the guide: thcli guide lists them");
    }
    if (!asJson) {
        print(std::string(page->text));
        return 0;
    }
    json::Value out = json::Value::object();
    out.set("id", page->id);
    out.set("title", page->title);
    out.set("bytes", page->text.size());
    out.set("text", page->text);
    printJson(out);
    return 0;
}

int searchPages(const std::string& text, long long limit, bool asJson)
{
    if (limit < 0) {
        return fail("--limit takes 0 or a number above it");
    }
    const GuideSearch found = searchGuide(text, static_cast<size_t>(limit));
    const bool cut = found.lines.size() < found.found;
    if (!asJson) {
        for (const GuideLine& each : found.lines) {
            line("{}:{}  [{}]  {}", each.page, each.line, each.heading, str::trim(each.text));
        }
        if (cut) {
            line("{} of {} lines shown: --limit {} cut the rest", found.lines.size(), found.found, limit);
        }
        return 0;
    }
    json::Value lines = json::Value::array();
    for (const GuideLine& each : found.lines) {
        json::Value row = json::Value::object();
        row.set("page", each.page);
        row.set("heading", each.heading);
        row.set("line", each.line);
        row.set("text", each.text);
        lines.push(std::move(row));
    }
    json::Value out = json::Value::object();
    out.set("search", text);
    out.set("found", found.found);
    out.set("cut", cut);
    out.set("lines", std::move(lines));
    printJson(out);
    return 0;
}

} // namespace

const Description kGuideDescription{
    .summary = "the guide of the tool: the formats, the edits and the functions of the scripts of the game",
    .forms = kGuideForms};

int runGuide(const Args& args)
{
    const bool asJson = args.has("json");
    if (args.fits("guide.page")) {
        return showPage(args.positional[0], asJson);
    }
    if (args.fits("guide.search")) {
        return searchPages(args.get("search"), args.getInt("limit", 100), asJson);
    }
    return listPages(asJson);
}

} // namespace th::cli
