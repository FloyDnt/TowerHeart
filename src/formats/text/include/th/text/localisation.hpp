#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/text/spreadsheet.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The string tables of the game and the keys that address them. A table is a
// SpreadsheetML sheet whose first cell is the dictionary tag; a row that
// carries both a SCENE ID and a TEXT ID is addressed as TAG@SCENE ID@TEXT ID.
// The tables are stored twice over: in the clear inside the packs (item 28 of
// a pack, items 82-85 and 90 of the system pack) and enciphered in the
// Language/*.8ld files.
namespace th::text {

/// The five languages of a table: five columns of the same sheet, no file per
/// language. Language.dat names the one the installation runs in.
enum class Language : u8
{
    English,
    French,
    German,
    Spanish,
    Italian,
};

inline constexpr size_t kLanguageCount = 5;

/// "ENGLISH" .. "ITALIAN", as Language.dat spells them.
[[nodiscard]] std::string_view languageName(Language language);

/// Header of the column that holds that language; English sits under
/// "TEXT / SPEECH", the other four under their own name.
[[nodiscard]] std::string_view languageColumn(Language language);

/// The language of that name, ignoring case; nullopt for anything else.
[[nodiscard]] std::optional<Language> languageFromName(std::string_view name);

/// Reads a Language.dat: the name of a language followed by CR LF, and
/// nothing else.
[[nodiscard]] Result<Language> languageOf(const std::filesystem::path& file);

/// Key of the cipher over the Language/*.8ld files.
inline constexpr std::array<u8, 7> kEncryptedTextKey{0x4f, 0x4e, 0xe2, 0x99, 0xa5, 0x4d, 0x38};

/// Decodes a Language/*.8ld file: the magic "M8LD", a seed byte, then
/// text[i] ^ key[(seed + i) % 7]. The plain text is the XML without the
/// trailing NUL the pack copies carry. The same cipher wraps the amBX
/// lighting scripts, which are not string tables.
[[nodiscard]] Result<Bytes> decrypt8ld(ByteSpan data);

/// The lookup form of a key: lower case throughout, and the spaces of the tag
/// dropped, because one scene spells its tag with a space where its own table
/// writes none.
[[nodiscard]] std::string normalisedKey(std::string_view key);

/// A row that carries both ids, in every language the table holds.
struct StringRow
{
    std::string scene; // SCENE ID: a scene, a window or a quest
    std::string id;    // TEXT ID: a name, or the number of a line
    std::string actor; // ACTOR, empty when the table has no such column
    std::array<std::string, kLanguageCount> text;

    [[nodiscard]] const std::string& in(Language language) const { return text[static_cast<size_t>(language)]; }
};

/// One string table: the sheet as written plus what makes it a dictionary.
/// The credits are a table without a dictionary - 348 rows without a TEXT ID -
/// and keep their sheet with no lines under it.
struct StringTable
{
    std::string tag;                 // cell A1: the tag part of every key of this table
    std::string source;              // where it came from, relative to the installation
    std::filesystem::path path;      // the pack or the .8ld file
    u32 item = 0;                    // pack item the sheet sat in, 0 for a .8ld file
    std::string storedPath;          // the file the block names itself after, empty for a .8ld file
    Sheet sheet;                     // every row of the sheet, as written
    std::vector<std::string> header; // the header row, by column
    size_t headerRow = 0;            // its position in the sheet
    std::vector<StringRow> lines;    // the rows that carry both ids

    [[nodiscard]] const StringRow* find(std::string_view scene, std::string_view id) const;
};

/// Reads a workbook and lays the dictionary over it: the tag from cell A1, the
/// header row (the first that holds a SCENE ID cell) and the rows below it
/// that carry both ids.
[[nodiscard]] Result<StringTable> parseStringTable(std::string_view xml);

/// Items of the system pack that hold a table beside its own item 28: the
/// quests, the tower messages, the two tutorial tables and the credits.
inline constexpr std::array<u32, 5> kSystemTextItems{82, 83, 84, 85, 90};

/// A {10 source path, 11 size, 12 text} block of a pack item as it lies. The
/// path is the file the developers kept the sheet in
/// (`D:\...\System_Quests.xml`) and is the only thing telling the five extra
/// blocks of the system pack apart, since two of them share a tag; the text
/// ends on the NUL the pack counts in its size.
struct StoredText
{
    std::string path;
    ByteSpan text;
};

/// The block of that item, or nothing when the item holds none: 74 packs
/// carry item 28 as an empty list.
[[nodiscard]] std::optional<StoredText> storedTextBlock(const container::Pack& pack, u32 item);

/// Every string table of an installation, addressable by key.
///
/// Tags are not unique: the interface table and the system table share
/// SYSTEM_RPK, the mouse and the gamepad tutorial tables share
/// TUTORIALMESSAGES_RPK, so a dictionary is the merge of the tables that carry
/// its tag. A key that two tables answer is taken from the first of them.
class LocalizationIndex
{
public:
    /// Fraction done and what is being read, for a caller that shows progress.
    using Progress = std::function<void(float fraction, const std::string& what)>;

    /// Reads item 28 of every pack, the extra items of the system pack and
    /// every Language/*.8ld file. Without `language` the column follows
    /// Language.dat, and a missing Language.dat is an error rather than a
    /// silent English.
    [[nodiscard]] static Result<LocalizationIndex> build(const std::filesystem::path& gameRoot,
                                                         std::optional<Language> language = std::nullopt,
                                                         const Progress& progress = {});

    [[nodiscard]] const std::vector<StringTable>& tables() const { return m_tables; }
    [[nodiscard]] size_t lineCount() const;

    /// Column the texts are read from; it may be changed at any time.
    [[nodiscard]] Language language() const { return m_language; }
    void setLanguage(Language language) { m_language = language; }

    /// Row of TAG@SCENE ID@TEXT ID, or null when no table carries that key.
    [[nodiscard]] const StringRow* find(std::string_view key) const;

    /// Its text in the chosen language; empty when the key is unknown or the
    /// column of that row is empty.
    [[nodiscard]] const std::string& text(std::string_view key) const;

    /// The tables that carry that tag, ignoring case and the spaces of a tag.
    [[nodiscard]] std::vector<const StringTable*> tablesOf(std::string_view tag) const;

private:
    std::vector<StringTable> m_tables;
    /// Normalised key -> the table and the line it names.
    std::unordered_map<std::string, std::pair<size_t, size_t>> m_keys;
    Language m_language = Language::English;
};

} // namespace th::text
