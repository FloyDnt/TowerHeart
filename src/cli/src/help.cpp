#include "commands.hpp"

#include <th/core/strings.hpp>
#include <th/core/version.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace th::cli {

namespace {

constexpr Argument kHelpArguments[] = {
    {.name = "command", .meaning = "a command of the tool"},
    {.name = "subcommand", .required = false, .meaning = "a subcommand of lab or mod"},
};
constexpr Form kHelpForms[] = {
    {.id = "help.all",
     .usage = "thcli help",
     .description = "every command with its forms: the usage on the left, what it does on the right"},
    {.id = "help.command",
     .usage = "thcli help <command> [<subcommand>]",
     .description = "one command or subcommand alone: its forms, then the arguments and options of each form one "
                    "per line with their meaning; thcli <command> ... --help prints the same",
     .arguments = kHelpArguments},
};

} // namespace

const Description kHelpDescription{.summary = "the help of the tool, or of one command", .forms = kHelpForms};

namespace {

/// The usage stands two spaces in and ends before this column.
constexpr size_t kUsageColumn = 46;
/// Where the description of a form starts.
constexpr size_t kTextColumn = 48;
/// The width of a line of the help.
constexpr size_t kWidth = 118;
/// The lines a long usage wraps onto start this far in.
constexpr size_t kUsageIndent = 12;

bool takesValue(const Form& form, std::string_view name)
{
    for (const Option& option : form.options) {
        if (option.name == name) {
            return option.kind != Kind::Flag;
        }
    }
    return false;
}

/// The usage split at the spaces outside brackets and quotes.
std::vector<std::string> usageTokens(std::string_view usage)
{
    std::vector<std::string> tokens;
    std::string current;
    int depth = 0;
    bool quoted = false;
    for (const char c : usage) {
        if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '[') {
            ++depth;
        } else if (!quoted && c == ']') {
            --depth;
        }
        if (c == ' ' && depth == 0 && !quoted) {
            if (!current.empty()) {
                tokens.push_back(current);
            }
            current.clear();
            continue;
        }
        current += c;
    }
    if (!current.empty()) {
        tokens.push_back(current);
    }
    return tokens;
}

/// The pieces of a usage a line never breaks: a bracket or a quote with what
/// it holds, an option with its value, a `|` with the piece before it.
std::vector<std::string> usageUnits(const Form& form)
{
    const std::vector<std::string> tokens = usageTokens(form.usage);
    std::vector<std::string> units;
    for (size_t i = 0; i < tokens.size(); ++i) {
        std::string unit = tokens[i];
        if (unit == "|" && !units.empty()) {
            units.back() += " |";
            continue;
        }
        if (unit.starts_with("--") && i + 1 < tokens.size() && takesValue(form, std::string_view(unit).substr(2))) {
            unit += " " + tokens[++i];
        }
        units.push_back(unit);
    }
    return units;
}

/// The usage laid into the left column, wrapped between its pieces.
std::vector<std::string> usageLines(const Form& form)
{
    std::vector<std::string> lines;
    size_t indent = 2;
    std::string current(indent, ' ');
    for (const std::string& unit : usageUnits(form)) {
        if (current.size() > indent && current.size() + 1 + unit.size() > kUsageColumn) {
            lines.push_back(current);
            indent = kUsageIndent;
            current.assign(indent, ' ');
        }
        current += (current.size() > indent ? " " : "") + unit;
    }
    lines.push_back(current);
    return lines;
}

/// The text cut into lines of at most `width` characters between its words.
std::vector<std::string> wrapped(std::string_view text, size_t width)
{
    std::vector<std::string> lines;
    std::string current;
    for (const std::string& word : str::split(std::string(text), ' ')) {
        if (word.empty()) {
            continue;
        }
        if (!current.empty() && current.size() + 1 + word.size() > width) {
            lines.push_back(current);
            current.clear();
        }
        current += (current.empty() ? "" : " ") + word;
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

/// One form as the help lays it out: the usage on the left, the description
/// on the right; a usage line too long for its column leaves its row to it.
void printForm(const Form& form)
{
    const std::vector<std::string> usage = usageLines(form);
    const std::vector<std::string> text = wrapped(form.description, kWidth - kTextColumn);
    size_t next = 0;
    for (size_t row = 0; row < usage.size() || next < text.size(); ++row) {
        std::string left = row < usage.size() ? usage[row] : std::string();
        if (left.size() <= kUsageColumn && next < text.size()) {
            left = pad(left, kTextColumn) + text[next++];
        }
        line("{}", left);
    }
}

/// The forms of a command, or of every subcommand under the heading of the
/// part.
void printForms(const Command& command)
{
    const Description& description = *command.description;
    if (!description.heading.empty()) {
        line("");
        line("  {}", description.heading);
    }
    for (const Form* form : formsOf(command)) {
        printForm(*form);
    }
}

/// How an option is spelt with its value.
std::string optionText(const Option& option)
{
    std::string text = "--" + std::string(option.name);
    if (!option.placeholder.empty()) {
        text += " " + std::string(option.placeholder);
    }
    return text;
}

/// The kind of an argument and whether it is required.
std::string argumentTerms(const Argument& argument)
{
    return std::string(kindName(argument.kind)) + (argument.required ? ", required" : ", optional");
}

/// The kind of an option and whether it is required or repeated; an option
/// of a group names the others of it, of which one is given instead.
std::string optionTerms(const Form& form, const Option& option)
{
    std::string terms(kindName(option.kind));
    if (option.required) {
        terms += ", required";
    }
    if (option.repeatable) {
        terms += ", repeatable";
    }
    if (!option.group.empty()) {
        terms += ", or";
        for (const Option& other : form.options) {
            if (other.group == option.group && other.name != option.name) {
                terms += " --" + std::string(other.name);
            }
        }
    }
    return terms;
}

/// The widths of the name and the terms of the arguments and options of the
/// forms, two spaces behind the longest of each.
struct TermColumns
{
    size_t name = 0;
    size_t terms = 0;
};

TermColumns termColumns(const std::vector<const Form*>& forms)
{
    TermColumns columns;
    for (const Form* form : forms) {
        for (const Argument& argument : form->arguments) {
            columns.name = std::max(columns.name, spellingOf(argument).size() + 2);
            columns.terms = std::max(columns.terms, argumentTerms(argument).size() + 2);
        }
        for (const Option& option : form->options) {
            columns.name = std::max(columns.name, optionText(option).size() + 2);
            columns.terms = std::max(columns.terms, optionTerms(*form, option).size() + 2);
        }
    }
    return columns;
}

/// The meaning of an option, with the values of a choice.
std::string optionMeaning(const Option& option)
{
    std::string meaning(option.meaning);
    if (!option.choices.empty()) {
        std::string values;
        for (const std::string_view choice : option.choices) {
            values += (values.empty() ? "" : ", ") + std::string(choice);
        }
        meaning += " (" + values + ")";
    }
    return meaning;
}

/// What the form writes, as the usage names it.
std::string writtenText(const Form& form)
{
    std::string text;
    for (const Argument& argument : form.arguments) {
        if (argument.kind == Kind::OutFile || argument.kind == Kind::OutFolder) {
            text += (text.empty() ? "" : ", ") + spellingOf(argument);
        }
    }
    for (const Option& option : form.options) {
        if (option.kind == Kind::OutFile || option.kind == Kind::OutFolder) {
            text += (text.empty() ? "" : ", ") + ("--" + std::string(option.name));
        }
    }
    return text;
}

/// The arguments and options of one form, one per line.
void printFormTerms(const Form& form, const TermColumns& columns)
{
    line("");
    line("  {}{}", form.id, form.writes ? "  writes " + writtenText(form) : std::string());
    for (const Argument& argument : form.arguments) {
        line("    {}{}{}", pad(spellingOf(argument), columns.name), pad(argumentTerms(argument), columns.terms),
             argument.meaning);
    }
    for (const Option& option : form.options) {
        line("    {}{}{}", pad(optionText(option), columns.name), pad(optionTerms(form, option), columns.terms),
             optionMeaning(option));
    }
}

} // namespace

void printHelp()
{
    std::string common;
    for (const Option& option : commonOptions()) {
        common += (common.empty() ? "" : "  ") + optionText(option);
    }
    line("{} {} - command line tool", kProductName, kVersionString);
    line("");
    line("  common options: {}", common);
    line("");
    for (const Command& command : commandTable()) {
        printForms(command);
    }
}

std::string usageText(const Command& command)
{
    std::string text;
    for (const Form* form : formsOf(command)) {
        text += (text.empty() ? "usage: " : "       ") + std::string(form->usage) + "\n";
    }
    return text;
}

void printCommandHelp(const Command& command, std::string_view words)
{
    line("thcli {} - {}", words, command.description->summary);
    line("");
    printForms(command);
    const std::vector<const Form*> forms = formsOf(command);
    const TermColumns columns = termColumns(forms);
    for (const Form* form : forms) {
        printFormTerms(*form, columns);
    }
}

int runHelp(const Args& args)
{
    if (args.positional.empty()) {
        printHelp();
        return 0;
    }
    const std::string& name = args.positional[0];
    const Command* command = findCommand(name);
    if (command == nullptr) {
        return refuseUnknownCommand(name);
    }
    if (args.positional.size() < 2) {
        printCommandHelp(*command, name);
        return 0;
    }
    const std::string words = name + " " + args.positional[1];
    const Command* subcommand = findSubcommand(*command, args.positional[1]);
    if (subcommand == nullptr || args.positional.size() > 2) {
        return refuseUnknownCommand(args.positional.size() > 2 ? words + " " + args.positional[2] : words);
    }
    printCommandHelp(*subcommand, words);
    return 0;
}

} // namespace th::cli
