#pragma once

#include <th/core/content_root.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/strings.hpp>
#include <th/core/types.hpp>
#include <th/effect/effect.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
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

// --- what every command prints with ---
void print(const std::string& text);

template <typename... A>
void line(std::string_view pattern, const A&... args)
{
    print(str::format(pattern, args...) + "\n");
}

/// `error: <message>` on stderr; the exit code of a command that failed.
int fail(const std::string& message);
void printJson(const json::Value& value);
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
lab::TemplateLookup templateLookupOf(const std::filesystem::path& gameRoot);

// --- the fields of particle effects and sound actions ---
std::filesystem::path effectPackPath(const std::filesystem::path& given);
std::string rgbText(const effect::Rgb& colour);
std::string numberText(const effect::Field& field);
std::string fieldValueText(const std::array<u8, 4>& flag, const effect::Field& field);
std::string effectFieldName(const std::array<u8, 4>& flag, u32 id);

// --- the edits of lab and mod ---
void printFieldEdit(const lab::FieldEdit& edit);
void printTextEdit(const lab::SessionEdit& edit);
void printRecordEdit(const lab::SessionEdit& edit);

} // namespace th::cli
