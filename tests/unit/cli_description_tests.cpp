// The descriptions of the commands of thcli checked over the whole table: what
// each form names in its usage line against what it lists, the ids, the kinds
// of the options, what a form writes, and the help printed from them.

#include "cli_builders.hpp"
#include "commands.hpp"

#include <th/core/asset.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using th::test::cli::argsOf;
using th::test::cli::captured;
using namespace th::cli;

namespace {

/// A form with the words that name its command, `lab set` for a subcommand.
struct NamedForm
{
    std::string words;
    const Form* form = nullptr;
};

std::vector<NamedForm> everyForm()
{
    std::vector<NamedForm> forms;
    for (const Command& command : commandTable()) {
        for (const Form& form : command.description->forms) {
            forms.push_back({std::string(command.name), &form});
        }
        for (const Command& subcommand : command.description->subcommands) {
            for (const Form& form : subcommand.description->forms) {
                forms.push_back({std::string(command.name) + " " + std::string(subcommand.name), &form});
            }
        }
    }
    return forms;
}

/// The usage with every option and its value cut out, the repeat `--name ...`
/// of a repeatable one too: what is left names the arguments.
std::string argumentPart(const Form& form)
{
    std::vector<const Option*> options;
    for (const Option& option : form.options) {
        options.push_back(&option);
    }
    // a longer name first, so that --text never cuts into --text-only
    std::sort(options.begin(), options.end(),
              [](const Option* a, const Option* b) { return a->name.size() > b->name.size(); });
    std::string rest(form.usage);
    for (const Option* option : options) {
        const std::string name = "--" + std::string(option->name);
        for (const std::string& spelled : {name + " " + std::string(option->placeholder), name + " ...", name}) {
            for (size_t at = rest.find(spelled); at != std::string::npos; at = rest.find(spelled)) {
                rest.erase(at, spelled.size());
            }
        }
    }
    return rest;
}

/// The arguments the usage names in order, each as spelt, `[...]` around an
/// optional one.
std::vector<std::string> usageArguments(const Form& form)
{
    const std::string rest = argumentPart(form);
    static const std::regex argument(R"((\[)?(<[^<>]*>(?:\|<[^<>]*>)*)(\])?)");
    std::vector<std::string> found;
    for (auto it = std::sregex_iterator(rest.begin(), rest.end(), argument); it != std::sregex_iterator(); ++it) {
        const bool optional = (*it)[1].matched && (*it)[3].matched;
        found.push_back(optional ? "[" + (*it)[2].str() + "]" : (*it)[2].str());
    }
    return found;
}

std::vector<std::string> listedArguments(const Form& form)
{
    std::vector<std::string> listed;
    for (const Argument& argument : form.arguments) {
        listed.push_back(argument.required ? spellingOf(argument) : "[" + spellingOf(argument) + "]");
    }
    return listed;
}

std::set<std::string> usageOptions(const Form& form)
{
    static const std::regex option(R"(--([a-z0-9][a-z0-9-]*))");
    const std::string usage(form.usage);
    std::set<std::string> names;
    for (auto it = std::sregex_iterator(usage.begin(), usage.end(), option); it != std::sregex_iterator(); ++it) {
        names.insert((*it)[1].str());
    }
    return names;
}

std::set<std::string> listedOptions(const Form& form)
{
    std::set<std::string> names;
    for (const Option& option : form.options) {
        names.emplace(option.name);
    }
    return names;
}

/// The lines of a help that start a form: `  thcli ` and the words behind it.
std::vector<std::string> formLines(const std::string& help)
{
    std::vector<std::string> lines;
    std::istringstream in(help);
    for (std::string row; std::getline(in, row);) {
        if (row.rfind("  thcli ", 0) == 0) {
            lines.push_back(row);
        }
    }
    return lines;
}

} // namespace

TEST_CASE("every command and subcommand has a summary and a form", "[cli]")
{
    for (const Command& command : commandTable()) {
        INFO(command.name);
        REQUIRE(command.description != nullptr);
        CHECK(command.run != nullptr);
        CHECK_FALSE(command.description->summary.empty());
        const auto subcommands = command.description->subcommands;
        CHECK(command.description->forms.empty() != subcommands.empty());
        CHECK(command.description->heading.empty() == subcommands.empty());
        for (const Command& subcommand : subcommands) {
            INFO(subcommand.name);
            REQUIRE(subcommand.description != nullptr);
            CHECK(subcommand.run != nullptr);
            CHECK_FALSE(subcommand.description->summary.empty());
            CHECK_FALSE(subcommand.description->forms.empty());
            CHECK(subcommand.description->subcommands.empty());
            CHECK(findSubcommand(command, subcommand.name) == &subcommand);
        }
    }
}

TEST_CASE("the form ids are unique and start with the words of their command", "[cli]")
{
    std::set<std::string> ids;
    for (const NamedForm& named : everyForm()) {
        const std::string id(named.form->id);
        INFO(id);
        CHECK(ids.insert(id).second);
        std::string prefix = named.words;
        std::replace(prefix.begin(), prefix.end(), ' ', '.');
        CHECK((id == prefix || id.rfind(prefix + ".", 0) == 0));
        CHECK(std::string(named.form->usage).rfind("thcli " + named.words, 0) == 0);
        CHECK_FALSE(named.form->description.empty());
    }
    CHECK(ids.size() == everyForm().size());
}

TEST_CASE("a usage line names the arguments and options its form lists, and no other", "[cli]")
{
    for (const NamedForm& named : everyForm()) {
        const Form& form = *named.form;
        INFO(form.id);
        INFO(form.usage);
        CHECK(usageOptions(form) == listedOptions(form));
        CHECK(usageArguments(form) == listedArguments(form));
        for (const Option& option : form.options) {
            INFO(option.name);
            // a value option is spelt with its value, a flag with none
            CHECK(option.placeholder.empty() == (option.kind == Kind::Flag));
            CHECK(option.choices.empty() != (option.kind == Kind::Choice));
            if (!option.placeholder.empty()) {
                const std::string spelled = "--" + std::string(option.name) + " " + std::string(option.placeholder);
                CHECK(std::string(form.usage).find(spelled) != std::string::npos);
            }
            CHECK_FALSE(option.meaning.empty());
        }
        bool optionalSeen = false;
        for (const Argument& argument : form.arguments) {
            INFO(argument.name);
            CHECK(argument.kind != Kind::Flag);
            CHECK_FALSE(argument.meaning.empty());
            // an optional argument follows the required ones
            CHECK_FALSE((optionalSeen && argument.required));
            optionalSeen = optionalSeen || !argument.required;
        }
    }
}

TEST_CASE("an option is a flag or a value the same way in every description", "[cli]")
{
    std::map<std::string, std::set<bool>> kinds;
    for (const Option& option : commonOptions()) {
        kinds[std::string(option.name)].insert(option.kind == Kind::Flag);
    }
    for (const NamedForm& named : everyForm()) {
        for (const Option& option : named.form->options) {
            kinds[std::string(option.name)].insert(option.kind == Kind::Flag);
        }
    }
    for (const auto& [name, flags] : kinds) {
        INFO(name);
        CHECK(flags.size() == (name == kOptionOfTwoKinds ? 2u : 1u));
    }
    // the declared case: a flag of export, a value of lab find and lab set
    const Command* lab = findCommand("lab");
    REQUIRE(lab != nullptr);
    CHECK(findOption(*findCommand("export"), kOptionOfTwoKinds)->kind == Kind::Flag);
    CHECK(findOption(*findSubcommand(*lab, "find"), kOptionOfTwoKinds)->kind == Kind::Text);
    CHECK(findOption(*findSubcommand(*lab, "set"), kOptionOfTwoKinds)->kind == Kind::Text);
}

TEST_CASE("a form that writes names what it writes", "[cli]")
{
    const auto output = [](Kind kind) { return kind == Kind::OutFile || kind == Kind::OutFolder; };
    size_t writing = 0;
    for (const NamedForm& named : everyForm()) {
        const Form& form = *named.form;
        INFO(form.id);
        const bool named_ = std::any_of(form.arguments.begin(), form.arguments.end(),
                                        [&](const Argument& argument) { return output(argument.kind); }) ||
                            std::any_of(form.options.begin(), form.options.end(),
                                        [&](const Option& option) { return output(option.kind); });
        CHECK(form.writes == named_);
        writing += form.writes ? 1 : 0;
    }
    CHECK(writing > 0);
}

TEST_CASE("the shared choices are the names the code reads", "[cli]")
{
    CHECK(std::size(kLanguageNames) == th::text::kLanguageCount);
    for (const std::string_view name : kLanguageNames) {
        CHECK(th::text::languageFromName(name).has_value());
    }
    REQUIRE(std::size(kAssetKindNames) == static_cast<size_t>(th::AssetKind::Unknown) + 1);
    for (size_t i = 0; i < std::size(kAssetKindNames); ++i) {
        CHECK(kAssetKindNames[i] == th::assetKindName(static_cast<th::AssetKind>(i)));
    }
}

TEST_CASE("help of one command prints its forms and those of no other", "[cli]")
{
    for (const Command& command : commandTable()) {
        INFO(command.name);
        const std::string help = captured(stdout, "help_command.txt",
                                          [&] { CHECK(runHelp(argsOf({"help", std::string(command.name)})) == 0); });
        const std::vector<std::string> lines = formLines(help);
        CHECK(lines.size() >= formsOf(command).size());
        for (const std::string& row : lines) {
            INFO(row);
            CHECK(row.rfind("  thcli " + std::string(command.name) + " ", 0) == 0);
        }
        for (const Form* form : formsOf(command)) {
            CHECK(help.find("\n  " + std::string(form->id)) != std::string::npos);
        }
        // the same as --help behind the command
        const std::string flag = captured(stdout, "help_flag.txt",
                                          [&] { CHECK(dispatch(argsOf({std::string(command.name), "--help"})) == 0); });
        CHECK(flag == help);
    }
}

TEST_CASE("help of one subcommand prints its forms alone", "[cli]")
{
    const std::string help =
        captured(stdout, "help_lab_set.txt", [] { CHECK(runHelp(argsOf({"help", "lab", "set"})) == 0); });
    const std::vector<std::string> lines = formLines(help);
    REQUIRE(lines.size() == 4);
    for (const std::string& row : lines) {
        CHECK(row.rfind("  thcli lab set ", 0) == 0);
    }
    for (const std::string id : {"lab.set.record", "lab.set.entity", "lab.set.walk", "lab.set.text"}) {
        CHECK(help.find("\n  " + id + "  writes --out\n") != std::string::npos);
    }
    CHECK(help.find("    --value-file <f>") != std::string::npos);
    CHECK(help.rfind("thcli lab set - ", 0) == 0);
    const std::string flag =
        captured(stdout, "help_lab_set_flag.txt", [] { CHECK(dispatch(argsOf({"lab", "set", "--help"})) == 0); });
    CHECK(flag == help);
}

TEST_CASE("no line of the help is longer than its width but a word that is longer by itself", "[cli]")
{
    std::vector<std::vector<std::string>> calls{{"help"}};
    for (const Command& command : commandTable()) {
        calls.push_back({"help", std::string(command.name)});
        for (const Command& subcommand : command.description->subcommands) {
            calls.push_back({"help", std::string(command.name), std::string(subcommand.name)});
        }
    }
    size_t lines = 0;
    std::set<std::string> longWords;
    for (const std::vector<std::string>& call : calls) {
        const std::string help = captured(stdout, "help_width.txt", [&] { CHECK(runHelp(argsOf(call)) == 0); });
        std::istringstream in(help);
        for (std::string row; std::getline(in, row); ++lines) {
            if (row.size() <= kHelpWidth) {
                continue;
            }
            const size_t first = row.find_first_not_of(' ');
            const std::string word = row.substr(first);
            INFO(call.back() << ": " << row);
            CHECK(word.find(' ') == std::string::npos);
            longWords.insert(word);
        }
    }
    CHECK(lines > 1000);
    CHECK(longWords.empty());
}

TEST_CASE("help of a name no command or subcommand has is refused as an unknown command is", "[cli]")
{
    for (const std::vector<std::string>& words : std::vector<std::vector<std::string>>{
             {"help", "bogus"}, {"help", "lab", "bogus"}, {"help", "scan", "extra"}, {"help", "lab", "set", "x"}}) {
        std::string name = words[1];
        for (size_t i = 2; i < words.size(); ++i) {
            name += " " + words[i];
        }
        INFO(name);
        int code = 0;
        std::string out;
        const std::string error = captured(stderr, "help_unknown_error.txt", [&] {
            out = captured(stdout, "help_unknown_out.txt", [&] { code = runHelp(argsOf(words)); });
        });
        Args unknown;
        unknown.command = name;
        int unknownCode = 0;
        std::string unknownOut;
        const std::string unknownError = captured(stderr, "unknown_error.txt", [&] {
            unknownOut = captured(stdout, "unknown_out.txt", [&] { unknownCode = dispatch(unknown); });
        });
        CHECK(code == 2);
        CHECK(code == unknownCode);
        CHECK(error == unknownCommandMessage(name));
        CHECK(error == unknownError);
        CHECK(out == unknownOut);
        CHECK(out.empty());
    }
}
