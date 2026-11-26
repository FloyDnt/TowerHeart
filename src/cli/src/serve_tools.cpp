#include "serve_tools.hpp"

#include "commands.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <string>
#include <utility>

namespace th::cli {

namespace {

/// The commands whose forms are no tool: the help, and the server itself.
bool offered(std::string_view command)
{
    return command != "help" && command != "serve";
}

bool isRead(Kind kind)
{
    return kind == Kind::File || kind == Kind::FileOrRoot;
}

bool isWritten(Kind kind)
{
    return kind == Kind::OutFile || kind == Kind::OutFolder;
}

// the rules of a path and of a number are said once, in the instructions of
// the server; a property names which applies in a few words
constexpr std::string_view kReadPath = " Path read.";
constexpr std::string_view kWrittenPath = " Path written.";
constexpr std::string_view kFileChunk = " <file>|<chunk>, the file a path read.";

/// What a value of the kind is in the schema, and what its description adds to
/// the meaning.
json::Value valueSchema(Kind kind, std::span<const std::string_view> choices, std::string& said)
{
    json::Value schema = json::Value::object();
    if (kind == Kind::Number) {
        json::Value types = json::Value::array();
        types.push("integer");
        types.push("string");
        schema.set("type", std::move(types));
        return schema;
    }
    schema.set("type", "string");
    if (kind == Kind::Choice) {
        json::Value values = json::Value::array();
        for (const std::string_view choice : choices) {
            values.push(choice);
        }
        schema.set("enum", std::move(values));
    }
    said += isRead(kind)              ? kReadPath
            : isWritten(kind)         ? kWrittenPath
            : kind == Kind::FileChunk ? kFileChunk
                                      : std::string_view();
    return schema;
}

json::Value argumentSchema(const Argument& argument)
{
    std::string said = std::string(argument.meaning) + ".";
    json::Value schema = valueSchema(argument.kind, {}, said);
    if (argument.kind == Kind::FileOrRoot) {
        said += " Left out: the game root.";
    }
    schema.set("description", said);
    return schema;
}

/// A flag, or an option the server fills in when the property is true: a game
/// root the form may be given, or a cache folder.
json::Value switchSchema(const Option& option)
{
    std::string said;
    if (option.kind == Kind::GameRoot) {
        said += "True: the game root. ";
    } else if (option.kind == Kind::Cache) {
        said += "True: cache below the work folder. ";
    }
    said += std::string(option.meaning) + ".";
    json::Value schema = json::Value::object();
    schema.set("type", "boolean");
    if (option.required) {
        // a flag a form needs tells the form from another
        json::Value only = json::Value::array();
        only.push(true);
        schema.set("enum", std::move(only));
        said += " Has to be true.";
    }
    schema.set("description", said);
    return schema;
}

json::Value optionSchema(const Option& option)
{
    if (option.kind == Kind::Flag || option.kind == Kind::GameRoot || option.kind == Kind::Cache) {
        return switchSchema(option);
    }
    std::string said = std::string(option.meaning) + ".";
    json::Value value = valueSchema(option.kind, option.choices, said);
    if (!option.repeatable) {
        value.set("description", said);
        return value;
    }
    json::Value schema = json::Value::object();
    schema.set("type", "array");
    schema.set("items", std::move(value));
    schema.set("minItems", 1);
    schema.set("description", said + " Once per item.");
    return schema;
}

/// The groups of options of which exactly one is given, as sentences.
std::string groupsText(const Form& form)
{
    std::vector<std::string_view> groups;
    for (const Option& option : form.options) {
        if (!option.group.empty() && std::find(groups.begin(), groups.end(), option.group) == groups.end()) {
            groups.push_back(option.group);
        }
    }
    std::string text;
    for (const std::string_view group : groups) {
        std::string names;
        for (const Option& option : form.options) {
            if (option.group == group) {
                names += (names.empty() ? "" : " or ") + *propertyOf(form, option);
            }
        }
        text += " Exactly one of " + names + " is given.";
    }
    return text;
}

std::string toolDescription(const Form& form)
{
    std::string text(form.description);
    text += "." + groupsText(form);
    if (form.writes) {
        text += " Writes below the work folder.";
    }
    return text;
}

json::Value inputSchema(const Form& form)
{
    json::Value properties = json::Value::object();
    json::Value required = json::Value::array();
    for (const Argument& argument : form.arguments) {
        if (const std::optional<std::string> name = propertyOf(argument)) {
            properties.set(*name, argumentSchema(argument));
            if (requiredInTool(argument)) {
                required.push(*name);
            }
        }
    }
    for (const Option& option : form.options) {
        if (const std::optional<std::string> name = propertyOf(form, option)) {
            properties.set(*name, optionSchema(option));
            if (option.required) {
                required.push(*name);
            }
        }
    }
    json::Value schema = json::Value::object();
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    if (required.size() > 0) {
        schema.set("required", std::move(required));
    }
    schema.set("additionalProperties", false);
    return schema;
}

} // namespace

std::string protocolName(std::string_view text)
{
    std::string name(text);
    for (char& c : name) {
        const auto byte = static_cast<unsigned char>(c);
        const bool kept = (byte < 0x80 && std::isalnum(byte)) || c == '_' || c == '-';
        c = kept ? c : '_';
    }
    return name;
}

std::vector<Tool> toolsFor(const ServeFolders& folders)
{
    std::vector<Tool> tools;
    const auto add = [&](std::vector<std::string> words, const Form& form) {
        if (!form.writes || folders.work) {
            tools.push_back({protocolName(form.id), std::move(words), &form});
        }
    };
    for (const Command& command : commandTable()) {
        if (!offered(command.name)) {
            continue;
        }
        for (const Form& form : command.description->forms) {
            add({std::string(command.name)}, form);
        }
        for (const Command& subcommand : command.description->subcommands) {
            for (const Form& form : subcommand.description->forms) {
                add({std::string(command.name), std::string(subcommand.name)}, form);
            }
        }
    }
    return tools;
}

bool requiredInTool(const Argument& argument)
{
    return argument.kind != Kind::FileOrRoot && (argument.required || isWritten(argument.kind));
}

std::optional<std::string> propertyOf(const Argument& argument)
{
    if (argument.kind == Kind::GameRoot) {
        return std::nullopt;
    }
    return protocolName(argument.name);
}

std::optional<std::string> propertyOf(const Form& form, const Option& option)
{
    if (option.name == kJsonOption.name || (option.kind == Kind::GameRoot && option.required)) {
        return std::nullopt;
    }
    const std::string name = protocolName(option.name);
    const bool taken = std::any_of(form.arguments.begin(), form.arguments.end(),
                                   [&name](const Argument& argument) { return propertyOf(argument) == name; });
    return taken ? name + "_option" : name;
}

json::Value toolJson(const Tool& tool)
{
    json::Value hints = json::Value::object();
    hints.set("readOnlyHint", !tool.form->writes);
    hints.set("openWorldHint", false);
    json::Value out = json::Value::object();
    out.set("name", tool.name);
    out.set("description", toolDescription(*tool.form));
    out.set("inputSchema", inputSchema(*tool.form));
    out.set("annotations", std::move(hints));
    return out;
}

} // namespace th::cli
