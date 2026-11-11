// A line of thcli fits a form of its command: the forms it fits named before
// the command runs, the forms of one command told apart by the line alone but
// for the pairs whose arguments differ only in what they are, and a line that
// fits none refused with the reason of the form nearest it.

#include "cli_builders.hpp"
#include "commands.hpp"

#include <th/core/json.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace th;
using th::test::cli::argsOf;
using th::test::cli::captured;
using th::test::cli::dispatched;
using th::test::cli::everyForm;
using th::test::cli::NamedForm;

namespace {

/// A value of the option as the line would spell it.
std::string valueOf(const cli::Option& option)
{
    if (option.kind == cli::Kind::Number) {
        return "1";
    }
    return option.kind == cli::Kind::Choice ? std::string(option.choices.front()) : std::string("x");
}

void addOption(std::vector<std::string>& line, const cli::Option& option)
{
    line.push_back("--" + std::string(option.name));
    if (option.kind != cli::Kind::Flag) {
        line.push_back(valueOf(option));
    }
}

/// The shortest line of the form: its required arguments, its required
/// options and the first option of each group.
std::vector<std::string> shortestLine(const NamedForm& named)
{
    std::vector<std::string> line = named.words;
    for (const cli::Argument& argument : named.form->arguments) {
        if (argument.required) {
            line.push_back("a" + std::to_string(line.size()));
        }
    }
    std::set<std::string_view> groups;
    for (const cli::Option& option : named.form->options) {
        if (option.required || (!option.group.empty() && groups.insert(option.group).second)) {
            addOption(line, option);
        }
    }
    return line;
}

bool lists(const cli::Form& form, std::string_view name)
{
    return std::any_of(form.options.begin(), form.options.end(),
                       [name](const cli::Option& option) { return option.name == name; });
}

/// The options of one group of a form.
std::vector<std::string_view> groupOf(const cli::Form& form, std::string_view group)
{
    std::vector<std::string_view> names;
    for (const cli::Option& option : form.options) {
        if (option.group == group) {
            names.push_back(option.name);
        }
    }
    return names;
}

/// The options a line has to give to fit both forms: the required ones of
/// either, and of each group one that both list; nothing when a group has
/// none such.
std::optional<std::set<std::string_view>> optionsOfBoth(const cli::Form& a, const cli::Form& b)
{
    std::set<std::string_view> given;
    for (const cli::Form* form : {&a, &b}) {
        for (const cli::Option& option : form->options) {
            if (option.required) {
                given.insert(option.name);
            }
        }
    }
    for (const cli::Form* form : {&a, &b}) {
        for (const cli::Option& option : form->options) {
            const std::vector<std::string_view> group = groupOf(*form, option.group);
            const auto isGiven = [&](std::string_view name) { return given.count(name) != 0; };
            if (option.group.empty() || std::any_of(group.begin(), group.end(), isGiven)) {
                continue;
            }
            const auto both = std::find_if(group.begin(), group.end(),
                                           [&](std::string_view name) { return lists(a, name) && lists(b, name); });
            if (both == group.end()) {
                return std::nullopt;
            }
            given.insert(*both);
        }
    }
    return given;
}

/// Whether one line can fit both forms: the counts of their arguments meet,
/// and the options the line has to give are listed by both.
bool shareALine(const cli::Form& a, const cli::Form& b)
{
    const auto required = [](const cli::Form& form) {
        return static_cast<size_t>(std::count_if(form.arguments.begin(), form.arguments.end(),
                                                 [](const cli::Argument& argument) { return argument.required; }));
    };
    if (std::max(required(a), required(b)) > std::min(a.arguments.size(), b.arguments.size())) {
        return false;
    }
    const std::optional<std::set<std::string_view>> given = optionsOfBoth(a, b);
    return given && std::all_of(given->begin(), given->end(),
                                [&](std::string_view name) { return lists(a, name) && lists(b, name); });
}

/// The pairs of forms of one command or subcommand a line can fit both of.
std::set<std::pair<std::string, std::string>> sharedPairs()
{
    std::set<std::pair<std::string, std::string>> pairs;
    const std::vector<NamedForm> forms = everyForm();
    for (size_t i = 0; i < forms.size(); ++i) {
        for (size_t j = i + 1; j < forms.size(); ++j) {
            if (forms[i].words == forms[j].words && shareALine(*forms[i].form, *forms[j].form)) {
                pairs.emplace(forms[i].form->id, forms[j].form->id);
            }
        }
    }
    return pairs;
}

} // namespace

TEST_CASE("the forms a line can fit two of at once are text.root and text.file alone", "[cli]")
{
    const std::set<std::pair<std::string, std::string>> expected{{"text.root", "text.file"}};
    CHECK(sharedPairs() == expected);
}

TEST_CASE("the shortest line of every form fits it, and of the forms of its command it alone or its pair", "[cli]")
{
    const std::set<std::pair<std::string, std::string>> pairs = sharedPairs();
    size_t checked = 0;
    for (const NamedForm& named : everyForm()) {
        const std::string id(named.form->id);
        std::vector<std::string_view> expected{named.form->id};
        for (const auto& [a, b] : pairs) {
            if (a == id || b == id) {
                expected = {a, b};
            }
        }
        cli::Args line = argsOf(shortestLine(named));
        INFO(id);
        int code = 0;
        INFO(captured(stderr, "form_fit.txt", [&] { code = cli::checkCall(line); }));
        REQUIRE(code == -1);
        std::sort(expected.begin(), expected.end());
        std::vector<std::string_view> found = line.forms;
        std::sort(found.begin(), found.end());
        CHECK(found == expected);
        ++checked;
    }
    CHECK(checked == everyForm().size());
}

TEST_CASE("lab schema tells the classes, one class and its markdown table apart by the line", "[cli]")
{
    const std::vector<std::pair<std::vector<std::string>, std::string_view>> lines{
        {{"lab", "schema"}, "lab.schema"},
        {{"lab", "schema", "--class", "mesh"}, "lab.schema"},
        {{"lab", "schema", "--class", "mesh", "--markdown"}, "lab.schema.markdown"},
        {{"lab", "schema", "--class", "mesh", "--markdown", "--json"}, "lab.schema.markdown"},
    };
    for (const auto& [words, form] : lines) {
        INFO(form);
        cli::Args line = argsOf(words);
        REQUIRE(cli::checkCall(line) == -1);
        CHECK(line.forms == std::vector<std::string_view>{form});
    }
    // with --json the table is one member of the document, the text byte for byte
    const th::test::cli::Ran text = dispatched({"lab", "schema", "--class", "mesh", "--markdown"});
    const th::test::cli::Ran json = dispatched({"lab", "schema", "--class", "mesh", "--markdown", "--json"});
    REQUIRE(text.code == 0);
    REQUIRE(json.code == 0);
    Result<th::json::Value> document = th::json::parse(json.out);
    REQUIRE(document);
    CHECK(document->get("class").asString() == "mesh");
    CHECK(document->get("markdown").asString() == text.out);
    CHECK_FALSE(text.out.empty());
}

TEST_CASE("a line that fits no form is refused with what the nearest form needs or does not take", "[cli]")
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> lines{
        {{"video", "a.bik", "out.tga"}, "video needs --frame (form video.frame)"},
        {{"lab", "hex", "root", "--depth", "2"}, "lab hex needs <file>|<chunk> (form lab.hex.record)"},
        {{"lab", "copy", "root", "m.omp", "--position", "1,2,3", "--out", "c"},
         "lab copy needs --entity (form lab.copy.entity)"},
        {{"lab", "set", "root", "m.omp", "--entity", "1", "--field", "position", "--out", "c"},
         "lab set needs --value or --value-file (form lab.set.entity)"},
        {{"lab", "set", "root", "m.omp", "--entity", "1", "--field", "f", "--value", "1", "--value-file", "v", "--out",
          "c"},
         "lab set takes one of --value and --value-file, 2 given (form lab.set.entity)"},
        {{"lab", "unknown", "root"},
         "lab unknown needs --class (form lab.unknown.catalog); or lab unknown needs --walk (form lab.unknown.file)"},
        {{"extract", "p", "c", "o", "--all", "d"},
         "extract takes no option --all (form extract.one); or extract takes at most 1 argument, 3 given (form "
         "extract.all)"},
        {{"lab", "find", "f", "--f32", "1", "--i32", "2"},
         "lab find takes one of --f32, --i32, --bytes and --text, 2 given (form lab.find.file)"},
        {{"map"}, "map needs <file.omp> (form map)"},
        {{"map", "m.omp", "--csv", "out.csv"}, "map needs --root (form map.csv)"},
        {{"lab", "schema", "--markdown"}, "lab schema needs --class (form lab.schema.markdown)"},
        {{"texture", "p", "c", "--mip", "2"}, "texture needs <out.tga> (form texture.tga)"},
    };
    for (const auto& [words, reason] : lines) {
        INFO(reason);
        const th::test::cli::Ran run = dispatched(words);
        CHECK(run.code == 2);
        CHECK(run.out.empty());
        CHECK(run.error.rfind("error: " + reason + "\nusage: thcli " + words.front(), 0) == 0);
    }
}
