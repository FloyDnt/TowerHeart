#pragma once

#include <th/core/content_root.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/strings.hpp>
#include <th/core/types.hpp>
#include <th/effect/effect.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/script/lua50.hpp>
#include <th/text/localisation.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th::cli {

struct Command;

/// Parsed command line: `thcli <command> [positional...] [--key value] [--flag]`.
struct Args
{
    std::string command;
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;

    /// Set by parseArgs() when the command line itself is invalid (a missing
    /// value, a malformed option); the error and the usage are already on
    /// stderr and main() returns this code without running any command. -1
    /// means "parsed fine".
    int exitCode = -1;

    /// The row of the command the line names, or of the subcommand of lab and
    /// mod, set by parseArgs(). An option a command asks for that the forms
    /// of this row do not list is kept in `undeclared`, which the copies of
    /// the arguments share; the dispatch reports it as a fault of the tool.
    const Command* described = nullptr;
    std::shared_ptr<std::vector<std::string>> undeclared = std::make_shared<std::vector<std::string>>();

    /// The ids of the forms of the command the line fits, set by the check
    /// before the command runs (checkCall): one, or two whose arguments are
    /// told apart by what they are rather than by the line (text.root and
    /// text.file both take one path).
    std::vector<std::string_view> forms;

    /// Whether the line fits the form of that id.
    [[nodiscard]] bool fits(std::string_view form) const;
    [[nodiscard]] bool has(const std::string& key) const;
    [[nodiscard]] std::string get(const std::string& key, const std::string& fallback = {}) const;
    /// Every value of an option given more than once (--set), in order.
    [[nodiscard]] std::vector<std::string> getAll(const std::string& key) const;
    [[nodiscard]] long long getInt(const std::string& key, long long fallback) const;

private:
    void noteAsked(const std::string& key) const;
};

[[nodiscard]] Args parseArgs(int argc, char** argv);
/// The value as a number, the one reader of every value of the kind number:
/// a sign if any, then decimal digits or 0x and hexadecimal digits (a leading
/// zero does not make it octal: 010 is ten), the whole text to its last
/// character and within a long long; nothing otherwise.
[[nodiscard]] std::optional<long long> readNumber(std::string_view text);

// --- what every command prints with (reply.cpp) ---
void print(const std::string& text);

template <typename... A>
void line(std::string_view pattern, const A&... args)
{
    print(str::format(pattern, args...) + "\n");
}

/// `error: <message>` on stderr; the exit code of a command that failed.
int fail(const std::string& message);
/// `warning: <message>` on stderr: the run goes on, with --json or without.
void warn(const std::string& message);
/// The JSON document of a command: printed at once, or handed to the reply
/// of the line when one is open.
void printJson(const json::Value& value);
/// `error: internal: <message>` on stderr, a fault of the tool itself; exit
/// code 1.
int faultOfTool(const std::string& message);
/// A wrong call handed to the reply of the line: the reason, the command whose
/// usage goes with it (null for none) and the id of the form nearest the line
/// (empty for none). Prints nothing; the refusals print their own text.
void noteRefusal(const std::string& message, const Command* command, std::string_view form);
/// `{"error": {"kind": <kind>, "message": <the text behind error:>}}`.
[[nodiscard]] json::Value errorJson(std::string_view kind, const std::string& message);
/// The error document of a wrong call: kind "usage", the message, "form" (the
/// id of the form nearest the line, null when the line names no command or
/// subcommand or the parser refused it) and "usage" (the usage of each form of
/// the command, none without one).
[[nodiscard]] json::Value refusalJson(const std::string& message, const Command* command, std::string_view form);
/// Whether the line holds --json.
[[nodiscard]] bool holdsJson(const Args& args);

/// The answer of a line that holds --json: exactly one JSON document on stdout,
/// printed once the outcome is known - the document of the command, or the
/// error document of a refusal (kind "usage", exit 2), a failure ("failed",
/// exit 1) or a fault of the tool ("internal", exit 1). A run that ends with a
/// code other than 0 always answers with `error`; one that failed with a result
/// of its own keeps the members of its document beside it. While it is open,
/// printJson() hands it the document, fail(), the refusals and the faults of
/// the tool hand it the error, and text printed on stdout is kept and found
/// as a fault of the tool; stderr keeps its text. Without one (a line without
/// --json, a command a test runs directly) everything prints at once.
class JsonReply
{
public:
    /// Opens the reply when `open`; a closed one changes nothing.
    explicit JsonReply(bool open);
    ~JsonReply();
    JsonReply(const JsonReply&) = delete;
    JsonReply& operator=(const JsonReply&) = delete;

    /// Prints the one document of the run that ended with `code` and returns
    /// the exit code: `code`, or 1 for a fault of the tool.
    int finish(int code);

    /// What the run handed over (reply.cpp).
    struct State;

private:
    std::unique_ptr<State> m_state; // null when the line holds no --json
};
json::Value vec3(const Vec3& v);
json::Value vec4(f32 x, f32 y, f32 z, f32 w);
std::string pad(std::string text, size_t width);
std::string padRight(std::string text, size_t width);
std::string padLeft(std::string text, size_t width);
std::string valueLine(const std::string& value);

// --- the installation, its catalog and the files of the commands ---
Result<project::Catalog> buildCatalog(const ContentRoot& root, const std::string& cacheFolder);
bool matchesFilter(const project::AssetEntry& asset, const std::string& kindName, const std::string& search,
                   bool expansionOnly);
bool matches(const std::string& candidate, const std::string& wanted);
std::filesystem::path installationOf(const std::filesystem::path& mapFile);
std::optional<text::Language> languageOption(const Args& args, bool& bad);
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba);
u64 instructionCount(const script::LuaFunction& function);
std::shared_ptr<map::TemplateIndex> templateIndexOf(const std::filesystem::path& gameRoot, std::string& failure);
/// The meta ints a command line gives a stage: the table of the save slot
/// `slotOption` names, then the pairs `intsOption` lists over them
/// (map::parseMetaInts); none when it names neither.
[[nodiscard]] Result<map::MetaInts> metaIntsOf(const Args& args, std::string_view slotOption,
                                               std::string_view intsOption);
lab::TemplateLookup templateLookupOf(const std::filesystem::path& gameRoot);

// --- the fields of particle effects and sound actions ---
std::filesystem::path effectPackPath(const std::filesystem::path& given);
std::string rgbText(const effect::Rgb& colour);
std::string numberText(const effect::Field& field);
std::string fieldValueText(const std::array<u8, 4>& flag, const effect::Field& field);
std::string effectFieldName(const std::array<u8, 4>& flag, u32 id);

// --- the edits of lab and mod ---
/// --out refused when it lies inside the game folder `gameRoot` (none when it
/// is empty) or names the file being edited.
[[nodiscard]] Status checkCopyPath(const std::filesystem::path& out, const std::filesystem::path& gameRoot,
                                   const std::filesystem::path& path);
/// A session over the file at `path`: named by its path below `gameRoot` when
/// it lies there, by its file name when it is a copy elsewhere, which still
/// tells System.psp and a .8ld file.
[[nodiscard]] Result<lab::EditSession> copySession(const std::filesystem::path& path,
                                                   const std::filesystem::path& gameRoot);
void printFieldEdit(const lab::FieldEdit& edit);
void printTextEdit(const lab::SessionEdit& edit);
void printRecordEdit(const lab::SessionEdit& edit);
/// A script written from its source: the script and its place, then the
/// sizes, the lists and the derived fields as printFieldEdit() prints them.
void printScriptEdit(const lab::SessionEdit& edit);
/// The picture of a texture replaced: the texture, then the record as it was
/// and what the picture became, as printFieldEdit() prints them.
void printTextureEdit(const lab::SessionEdit& edit);

// --- what a form that writes answers with --json ---

/// One file a command wrote, as the member `written` of its document lists
/// it: "file", its path, and "bytes", the size it has on disk.
[[nodiscard]] json::Value writtenFile(const std::filesystem::path& path);
/// The texts as a JSON array.
[[nodiscard]] json::Value textsJson(const std::vector<std::string>& texts);
/// What printFieldEdit() prints, as members of `out`: "inserted" and
/// "writtenAs" when they apply, "oldValue", "newValue", "size" (old and new),
/// "lists", "recomputed", "warnings".
void addFieldEdit(json::Value& out, const lab::FieldEdit& edit);
/// What printTextEdit() prints, as members of `out`: "key", "language",
/// "cells", "edit" (the request as a recipe keeps it) and those of the field.
void addTextEdit(json::Value& out, const lab::SessionEdit& edit);
/// What printScriptEdit() prints, as members of `out`: "script", "place",
/// "edit" (the request as a recipe keeps it) and those of the field.
void addScriptEdit(json::Value& out, const lab::SessionEdit& edit);
/// What printTextureEdit() prints, as members of `out`: "texture" (the chunk),
/// "name", "edit" (the request as a recipe keeps it) and those of the field.
void addTextureEdit(json::Value& out, const lab::SessionEdit& edit);
/// What printRecordEdit() prints, as members of `out`: "edit", then for a new
/// entity its template, id, group, class and fields, for a copy the original
/// and the id (an entity) or the chunk and the global id (a record), for a
/// removal what still refers to the record; the sizes, lists, derived fields
/// and warnings.
void addRecordEdit(json::Value& out, const lab::SessionEdit& edit);

} // namespace th::cli
