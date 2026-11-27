#include "description.hpp"

#include <algorithm>
#include <array>

namespace th::cli {

namespace {

struct KindText
{
    std::string_view name;
    std::string_view meaning;
};

/// In the order of the enum.
constexpr std::array<KindText, 12> kKinds{{
    {"flag", "an option that takes no value"},
    {"game-root", "the folder of an installation, Resources/ and Maps/ under it; read, never written"},
    {"file", "a file the command reads"},
    {"file-or-root", "a file the command reads, or a game root that stands for a file of it"},
    {"folder", "a folder the command reads files under; read, never written"},
    {"file-chunk", "a file the command reads and a chunk in it behind a bar, <file>|<chunk>; a chunk alone where "
                   "the meaning allows one"},
    {"cache", "a folder the command keeps an index in: read when the index is fresh, written when it is not, also by "
              "a form that writes nothing else"},
    {"out-file", "a file the command writes"},
    {"out-folder", "a folder the command writes files into"},
    {"number", "a whole number: decimal, or hexadecimal behind 0x, a sign in front if any and nothing behind it; a "
               "leading zero does not make it octal (010 is ten)"},
    {"text", "free text: a name, a key, a field path, a value"},
    {"choice", "one of the values the option lists"},
}};

constexpr Option kCommonOptions[] = {
    {.name = "verbose", .meaning = "log the debug lines too"},
    {.name = "quiet", .meaning = "log errors alone"},
    {.name = "log",
     .kind = Kind::OutFile,
     .placeholder = "<file>",
     .meaning = "write the log into a file of this name as well"},
    {.name = "help", .meaning = "print the help of the command instead of running it"},
};

constexpr Kind kKindOrder[] = {Kind::Flag,      Kind::GameRoot,  Kind::File,  Kind::FileOrRoot,
                               Kind::Folder,    Kind::FileChunk, Kind::Cache, Kind::OutFile,
                               Kind::OutFolder, Kind::Number,    Kind::Text,  Kind::Choice};

constexpr ExitCode kExitCodes[] = {
    {0, "the command did what it was asked"},
    {1, "the command ran and failed: a file it could not read or write, a name it could not find, data it "
        "refused, an asset an export could not write; or the tool found a fault in itself (error: internal)"},
    {2, "a wrong call, refused before the command writes anything: an unknown command, subcommand or option, an "
        "option the command does not take, more arguments than it takes, a number that is not one, a line that fits "
        "no form of the command (an argument or an option the form needs and the line does not give, an option of "
        "another form, two options of a group)"},
};

} // namespace

std::span<const ExitCode> exitCodes()
{
    return kExitCodes;
}

std::span<const Kind> kinds()
{
    return kKindOrder;
}

std::string_view kindName(Kind kind)
{
    return kKinds[static_cast<size_t>(kind)].name;
}

std::string_view kindMeaning(Kind kind)
{
    return kKinds[static_cast<size_t>(kind)].meaning;
}

std::span<const Option> commonOptions()
{
    return kCommonOptions;
}

bool isCommonOption(std::string_view name)
{
    return std::any_of(std::begin(kCommonOptions), std::end(kCommonOptions),
                       [name](const Option& option) { return option.name == name; });
}

std::vector<const Form*> formsOf(const Command& command)
{
    std::vector<const Form*> forms;
    for (const Form& form : command.description->forms) {
        forms.push_back(&form);
    }
    for (const Command& subcommand : command.description->subcommands) {
        for (const Form& form : subcommand.description->forms) {
            forms.push_back(&form);
        }
    }
    return forms;
}

const Command* findSubcommand(const Command& command, std::string_view name)
{
    const std::span<const Command> rows = command.description->subcommands;
    const auto found = std::find_if(rows.begin(), rows.end(), [name](const Command& row) { return row.name == name; });
    return found == rows.end() ? nullptr : &*found;
}

const Option* findOption(const Command& command, std::string_view name)
{
    for (const Form* form : formsOf(command)) {
        for (const Option& option : form->options) {
            if (option.name == name) {
                return &option;
            }
        }
    }
    return nullptr;
}

size_t mostArguments(const Command& command)
{
    size_t most = 0;
    for (const Form* form : formsOf(command)) {
        most = std::max(most, form->arguments.size());
    }
    return most;
}

std::string spellingOf(const Argument& argument)
{
    return argument.spelling.empty() ? "<" + std::string(argument.name) + ">" : std::string(argument.spelling);
}

} // namespace th::cli
