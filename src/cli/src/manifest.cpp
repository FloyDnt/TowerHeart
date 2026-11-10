#include "commands.hpp"

#include <th/core/json.hpp>
#include <th/core/version.hpp>

#include <string>
#include <utility>

namespace th::cli {

namespace {

bool isOutput(Kind kind)
{
    return kind == Kind::OutFile || kind == Kind::OutFolder;
}

json::Value argumentJson(const Argument& argument)
{
    json::Value out = json::Value::object();
    out.set("name", argument.name);
    out.set("spelling", spellingOf(argument));
    out.set("kind", kindName(argument.kind));
    out.set("required", argument.required);
    out.set("meaning", argument.meaning);
    return out;
}

json::Value optionJson(const Option& option)
{
    json::Value choices = json::Value::array();
    for (const std::string_view choice : option.choices) {
        choices.push(choice);
    }
    json::Value out = json::Value::object();
    out.set("name", option.name);
    out.set("kind", kindName(option.kind));
    out.set("placeholder", option.placeholder);
    out.set("choices", std::move(choices));
    out.set("required", option.required);
    out.set("repeatable", option.repeatable);
    out.set("group", option.group);
    out.set("meaning", option.meaning);
    return out;
}

/// The arguments and options of a form, and the ones of them that name what
/// it writes as the usage spells them.
struct FormTerms
{
    json::Value arguments = json::Value::array();
    json::Value options = json::Value::array();
    json::Value written = json::Value::array();
    bool takesJson = false;
};

FormTerms formTerms(const Form& form)
{
    FormTerms terms;
    for (const Argument& argument : form.arguments) {
        terms.arguments.push(argumentJson(argument));
        if (isOutput(argument.kind)) {
            terms.written.push(spellingOf(argument));
        }
    }
    for (const Option& option : form.options) {
        terms.options.push(optionJson(option));
        if (isOutput(option.kind)) {
            terms.written.push("--" + std::string(option.name));
        }
        terms.takesJson = terms.takesJson || option.name == kJsonOption.name;
    }
    return terms;
}

json::Value formJson(const Form& form)
{
    FormTerms terms = formTerms(form);
    json::Value out = json::Value::object();
    out.set("id", form.id);
    out.set("usage", form.usage);
    out.set("description", form.description);
    out.set("arguments", std::move(terms.arguments));
    out.set("options", std::move(terms.options));
    out.set("json", terms.takesJson);
    out.set("writes", form.writes);
    out.set("written", std::move(terms.written));
    return out;
}

json::Value commonOptionsJson()
{
    json::Value options = json::Value::array();
    for (const Option& option : commonOptions()) {
        options.push(optionJson(option));
    }
    return options;
}

json::Value exitCodesJson()
{
    json::Value codes = json::Value::array();
    for (const ExitCode& exit : exitCodes()) {
        json::Value code = json::Value::object();
        code.set("code", exit.code);
        code.set("meaning", exit.meaning);
        codes.push(std::move(code));
    }
    return codes;
}

json::Value kindsJson()
{
    json::Value all = json::Value::array();
    for (const Kind kind : kinds()) {
        json::Value entry = json::Value::object();
        entry.set("name", kindName(kind));
        entry.set("meaning", kindMeaning(kind));
        all.push(std::move(entry));
    }
    return all;
}

} // namespace

json::Value commandJson(const Command& command)
{
    json::Value forms = json::Value::array();
    for (const Form& form : command.description->forms) {
        forms.push(formJson(form));
    }
    json::Value subcommands = json::Value::array();
    for (const Command& subcommand : command.description->subcommands) {
        subcommands.push(commandJson(subcommand));
    }
    json::Value out = json::Value::object();
    out.set("name", command.name);
    out.set("summary", command.description->summary);
    out.set("forms", std::move(forms));
    out.set("subcommands", std::move(subcommands));
    return out;
}

json::Value manifestJson()
{
    json::Value commands = json::Value::array();
    for (const Command& command : commandTable()) {
        commands.push(commandJson(command));
    }
    json::Value out = json::Value::object();
    out.set("tool", "thcli");
    out.set("version", kVersionString);
    out.set("contract", kContract);
    out.set("exitCodes", exitCodesJson());
    out.set("kinds", kindsJson());
    out.set("commonOptions", commonOptionsJson());
    out.set("commands", std::move(commands));
    return out;
}

} // namespace th::cli
