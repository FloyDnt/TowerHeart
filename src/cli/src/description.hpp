#pragma once

#include <th/core/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::cli {

struct Args;

/// What an argument or the value of an option is: enough for a script or a
/// program that drives the tool to tell a path that is read from one that is
/// written, the game root from another folder, a number from text and a
/// choice from free text.
enum class Kind : u8
{
    Flag,       ///< an option that takes no value
    GameRoot,   ///< the folder of an installation, Resources/ and Maps/ under it; read only
    File,       ///< a file the command reads
    FileOrRoot, ///< a file the command reads, or a game root standing for a file of it
    Folder,     ///< a folder the command reads files under; never written
    FileChunk,  ///< a file the command reads and a chunk in it, <file>|<chunk>; a chunk alone where allowed
    Cache,      ///< a folder the command keeps an index in: read when it is fresh, written when not
    OutFile,    ///< a file the command writes
    OutFolder,  ///< a folder the command writes files into
    Number,     ///< a whole number: decimal, or hexadecimal behind 0x; a leading zero is no octal
    Text,       ///< free text: a name, a key, a field path, a value
    Choice,     ///< one of the values the option lists
};

/// One argument of a form, in the order the usage gives them; an optional one
/// follows the required ones.
struct Argument
{
    std::string_view name;
    Kind kind = Kind::Text;
    bool required = true;
    /// The usage spells the argument `<name>` unless this says otherwise.
    std::string_view spelling = {};
    std::string_view meaning;
};

/// One option of a form: its name without the dashes, a flag or a value.
struct Option
{
    std::string_view name;
    Kind kind = Kind::Flag;
    /// The value as the usage spells it behind the name; empty for a flag.
    std::string_view placeholder = {};
    /// The values a choice takes.
    std::span<const std::string_view> choices = {};
    bool required = false;
    bool repeatable = false;
    /// The options of a form of which exactly one is given share a group.
    std::string_view group = {};
    std::string_view meaning;
};

/// One way to call a command: an id that stays, the usage as one line, the
/// help's description, the arguments in order and the options.
struct Form
{
    std::string_view id;
    std::string_view usage;
    std::string_view description;
    std::span<const Argument> arguments = {};
    std::span<const Option> options = {};
    /// The form writes a file or a folder an argument or an option of an
    /// output kind names.
    bool writes = false;
};

struct Description;

/// A command of the line, or a subcommand of lab and mod: the word that names
/// it, what runs it and what the help and the manifest say of it.
struct Command
{
    std::string_view name;
    int (*run)(const Args& args) = nullptr;
    const Description* description = nullptr;
};

/// What a command is: a one line summary, its forms, and for lab and mod the
/// rows of the subcommands with the heading of their part of the help.
struct Description
{
    std::string_view summary;
    std::span<const Form> forms = {};
    std::span<const Command> subcommands = {};
    std::string_view heading = {};
};

/// The one option that is a flag in one command and takes a value in
/// another: `export --text` adds the text of the installation, `lab find
/// --text <string>` and `lab set --text <key>` carry a value. The parser reads
/// it the way the command of the line declares it.
inline constexpr std::string_view kOptionOfTwoKinds = "text";

/// The `--json` of every form that prints a JSON document.
inline constexpr Option kJsonOption{.name = "json", .meaning = "machine readable output: one JSON document on stdout"};

/// The language names the string tables carry, as `--lang` and `--language` take them.
inline constexpr std::string_view kLanguageNames[] = {"english", "french", "german", "spanish", "italian"};

/// The asset kinds of the catalog, as `--kind` takes them.
inline constexpr std::string_view kAssetKindNames[] = {
    "model", "mesh",   "animation", "texture", "material",   "shader", "sound",
    "voice", "script", "template",  "effect",  "action",     "editor", "map",
    "video", "speech", "font",      "text",    "peripheral", "layout", "unknown"};

/// The number of the contract between the tool and a script or a program
/// that drives it: it goes up whenever the command line or an output changes
/// in a way such a program would notice.
inline constexpr int kContract = 17;

/// An exit code of the tool and what it means.
struct ExitCode
{
    int code = 0;
    std::string_view meaning;
};

/// The exit codes of every command: 0, 1 and 2.
[[nodiscard]] std::span<const ExitCode> exitCodes();
/// Every kind in the order of the enum.
[[nodiscard]] std::span<const Kind> kinds();
/// What the manifest and the help call a kind, and what it means.
[[nodiscard]] std::string_view kindName(Kind kind);
[[nodiscard]] std::string_view kindMeaning(Kind kind);
/// The options every command takes: the log switches and `--help`.
[[nodiscard]] std::span<const Option> commonOptions();
[[nodiscard]] bool isCommonOption(std::string_view name);
/// The forms of a command: its own, or those of its subcommands in their order.
[[nodiscard]] std::vector<const Form*> formsOf(const Command& command);
/// The subcommand row of that name; null when the command has none of it.
[[nodiscard]] const Command* findSubcommand(const Command& command, std::string_view name);
/// The first row of the option in the forms of the command; null when no
/// form takes it.
[[nodiscard]] const Option* findOption(const Command& command, std::string_view name);
/// The most arguments a form of the command takes.
[[nodiscard]] size_t mostArguments(const Command& command);
/// How the usage spells an argument.
[[nodiscard]] std::string spellingOf(const Argument& argument);

} // namespace th::cli
