#include "commands.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace th::cli {

namespace {

/// How a line meets one form: what the form needs that the line does not
/// give, what the line gives that the form does not take, and the count of
/// each for the ranking of the nearest form.
struct FormMatch
{
    const Form* form = nullptr;
    std::vector<std::string> needs;
    std::vector<std::string> excess;
    size_t missing = 0;
    size_t extra = 0;

    [[nodiscard]] bool fitsLine() const { return missing == 0 && extra == 0; }
};

/// "a", "a and b", "a, b and c".
std::string joinedAnd(const std::vector<std::string>& parts)
{
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        joined += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    }
    return joined;
}

bool lists(const Form& form, std::string_view name)
{
    return std::any_of(form.options.begin(), form.options.end(),
                       [name](const Option& option) { return option.name == name; });
}

/// The arguments: fewer than the form needs is one fault, naming each one
/// missing; more than it takes is one fault.
void matchArguments(const Form& form, size_t given, FormMatch& match)
{
    const size_t required = static_cast<size_t>(std::count_if(
        form.arguments.begin(), form.arguments.end(), [](const Argument& argument) { return argument.required; }));
    if (given < required) {
        for (size_t i = given; i < required; ++i) {
            match.needs.push_back(spellingOf(form.arguments[i]));
        }
        ++match.missing;
    } else if (given > form.arguments.size()) {
        match.excess.push_back(argumentCountText(form.arguments.size(), given));
        ++match.extra;
    }
}

/// The options of the line the form does not list, each one fault.
void matchUnlisted(const Form& form, const Args& args, FormMatch& match)
{
    std::vector<std::string> seen;
    for (const auto& [name, value] : args.options) {
        if (isCommonOption(name) || lists(form, name) || std::find(seen.begin(), seen.end(), name) != seen.end()) {
            continue;
        }
        seen.push_back(name);
        match.excess.push_back("takes no option --" + name);
        ++match.extra;
    }
}

/// The groups of the form in the order of its options.
std::vector<std::string_view> groupsOf(const Form& form)
{
    std::vector<std::string_view> groups;
    for (const Option& option : form.options) {
        if (!option.group.empty() && std::find(groups.begin(), groups.end(), option.group) == groups.end()) {
            groups.push_back(option.group);
        }
    }
    return groups;
}

/// A required option the line does not give is a fault, and so is a group
/// none of whose options it gives or more than one.
void matchRequired(const Form& form, const Args& args, FormMatch& match)
{
    for (const Option& option : form.options) {
        if (option.required && !isGiven(args, option)) {
            match.needs.push_back("--" + std::string(option.name));
            ++match.missing;
        }
    }
    for (const std::string_view group : groupsOf(form)) {
        std::vector<std::string> names;
        size_t given = 0;
        for (const Option& option : form.options) {
            if (option.group == group) {
                names.push_back("--" + std::string(option.name));
                given += isGiven(args, option) ? 1 : 0;
            }
        }
        if (given == 0) {
            std::string either;
            for (const std::string& name : names) {
                either += (either.empty() ? "" : " or ") + name;
            }
            match.needs.push_back(std::move(either));
            ++match.missing;
        } else if (given > 1) {
            match.excess.push_back(str::format("takes one of {}, {} given", joinedAnd(names), given));
            ++match.extra;
        }
    }
}

FormMatch matchForm(const Form& form, const Args& args, size_t given)
{
    FormMatch match;
    match.form = &form;
    matchArguments(form, given, match);
    matchUnlisted(form, args, match);
    matchRequired(form, args, match);
    return match;
}

/// The matches nearest the line: the fewest things the line gives that the
/// form does not take, then the fewest the form needs that the line does not
/// give; every one that ties, in the order of the forms.
std::vector<const FormMatch*> nearestOf(const std::vector<FormMatch>& matches)
{
    std::vector<const FormMatch*> nearest;
    for (const FormMatch& match : matches) {
        if (!nearest.empty()) {
            const FormMatch& best = *nearest.front();
            if (std::pair(match.extra, match.missing) > std::pair(best.extra, best.missing)) {
                continue;
            }
            if (std::pair(match.extra, match.missing) < std::pair(best.extra, best.missing)) {
                nearest.clear();
            }
        }
        nearest.push_back(&match);
    }
    return nearest;
}

/// "lab copy needs --entity, takes no option --chunk".
std::string clausesOf(const FormMatch& match)
{
    std::vector<std::string> clauses;
    if (!match.needs.empty()) {
        clauses.push_back("needs " + joinedAnd(match.needs));
    }
    clauses.insert(clauses.end(), match.excess.begin(), match.excess.end());
    std::string text;
    for (const std::string& clause : clauses) {
        text += (text.empty() ? "" : ", ") + clause;
    }
    return text;
}

/// The reason of each nearest form, the form named when the command has more
/// than one; a tie reads as alternatives.
std::string reasonOf(const std::vector<const FormMatch*>& nearest, std::string_view words, bool several)
{
    std::string reason;
    for (const FormMatch* match : nearest) {
        reason += (reason.empty() ? "" : "; or ") + std::string(words) + " " + clausesOf(*match);
        if (several) {
            reason += " (form " + std::string(match->form->id) + ")";
        }
    }
    return reason;
}

} // namespace

bool isGiven(const Args& args, const Option& option)
{
    // an empty text is a value (lab set --value ""); an empty path or number is none
    return std::any_of(args.options.begin(), args.options.end(), [&option](const auto& given) {
        return given.first == option.name &&
               (option.kind == Kind::Flag || option.kind == Kind::Text || !given.second.empty());
    });
}

std::string argumentCountText(size_t most, size_t given)
{
    const std::string takes = most == 0 ? std::string("no argument") : str::format("at most {} argument", most);
    return str::format("takes {}{}, {} given", takes, most > 1 ? "s" : "", given);
}

FormFit fitForms(const Command& running, std::string_view words, const Args& args, size_t given)
{
    std::vector<FormMatch> matches;
    for (const Form* form : formsOf(running)) {
        matches.push_back(matchForm(*form, args, given));
    }
    FormFit fit;
    for (const FormMatch& match : matches) {
        if (match.fitsLine()) {
            fit.fitting.push_back(match.form->id);
        }
    }
    if (!fit.fitting.empty()) {
        return fit;
    }
    const std::vector<const FormMatch*> nearest = nearestOf(matches);
    for (const FormMatch* match : nearest) {
        fit.nearest.push_back(match->form->id);
    }
    fit.reason = reasonOf(nearest, words, matches.size() > 1);
    return fit;
}

} // namespace th::cli
