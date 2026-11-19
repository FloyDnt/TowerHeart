#pragma once

// Text files built by hand: a SpreadsheetML workbook, the cipher of the
// Language files and a quest file.

#include <th/core/byte_writer.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::test::texts {

/// A workbook around the rows of one table, written the way the game does:
/// CR LF, one worksheet, the table inside it.
inline std::string workbook(std::string_view rows, std::string_view extraSheets = {})
{
    std::string xml = "<?xml version=\"1.0\"?>\r\n<?mso-application progid=\"Excel.Sheet\"?>\r\n";
    xml += "<Workbook xmlns=\"urn:schemas-microsoft-com:office:spreadsheet\"\r\n";
    xml += " xmlns:ss=\"urn:schemas-microsoft-com:office:spreadsheet\">\r\n";
    xml += " <Worksheet ss:Name=\"Script\">\r\n  <Table ss:ExpandedColumnCount=\"16\">\r\n";
    xml += rows;
    xml += "  </Table>\r\n </Worksheet>\r\n";
    xml += extraSheets;
    xml += "</Workbook>\r\n";
    return xml;
}

inline std::string cell(std::string_view text, std::string_view type = "String")
{
    return "<Cell><Data ss:Type=\"" + std::string(type) + "\">" + std::string(text) + "</Data></Cell>";
}

/// A row of plain string cells.
inline std::string row(const std::vector<std::string>& cells)
{
    std::string out = "   <Row>";
    for (const std::string& text : cells) {
        out += cell(text);
    }
    return out + "</Row>\r\n";
}

/// The cipher of the Language files, written out: the tests decrypt what this
/// wrote, which is the only direction the module offers.
inline Bytes encrypt8ld(std::string_view text, u8 seed)
{
    Bytes out;
    out.reserve(text.size() + 5);
    for (const char c : std::string_view("M8LD")) {
        out.push_back(static_cast<u8>(c));
    }
    out.push_back(seed);
    for (size_t i = 0; i < text.size(); ++i) {
        out.push_back(static_cast<u8>(text[i] ^ text::kEncryptedTextKey[(seed + i) % text::kEncryptedTextKey.size()]));
    }
    return out;
}

/// The header row and one data row of a dictionary table.
inline std::string dictionaryRows()
{
    std::string out = row({"D1_MAIN"});
    out += row({"ORDER", "SCENE ID", "TEXT ID", "ACTOR", "TEXT / SPEECH", "FRENCH", "GERMAN", "SPANISH", "ITALIAN"});
    out += row({"1", "100", "10", "GNARL", "Ah, you made it", "Ah", "Ah!", "Ah,", "Ah."});
    out += row({"2", "100", "", "GNARL", "no text id, no key"});
    out += row({"3", "200", "20", "", "Second line"});
    return out;
}

inline Bytes i32Bytes(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.buffer();
}

inline Bytes questFile()
{
    ListBuilder first;
    first.add(1, i32Bytes(9));
    first.add(2, std::string_view("D1_WORLDSTONE"));
    first.add(43, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION")).build());
    first.add(44, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DONE")).build());
    first.add(45, ListBuilder().add(20, i32Bytes(1)).build());
    first.add(46, Bytes{0});
    first.add(50, i32Bytes(4));
    first.add(52, Bytes{0});

    ListBuilder second;
    second.add(1, i32Bytes(98));
    second.add(2, std::string_view("BAR_FIGHT"));
    second.add(43, Bytes{0});
    second.add(52, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@BAR_FIGHT@DONE_EVIL")).build());
    second.add(54, Bytes{1});

    const auto record = [](const ListBuilder& fields) {
        ByteWriter w;
        for (const u8 byte : th::quest::kQuestRecordFlag) {
            w.u8v(byte);
        }
        w.bytes(fields.build());
        return w.buffer();
    };

    ListBuilder array;
    array.add(0, record(first));
    array.add(1, record(second));
    return ListBuilder().add(10, i32Bytes(99)).addList(1, array).build();
}

/// One quest of a built quest file: what its record carries. A key left
/// empty, a domain of 0 and a sub map of -1 leave their block at a zero byte,
/// as the file does; a number of 0 and a flag not given leave the field out.
struct QuestSpec
{
    i32 id = 0;
    std::string name;
    std::string descriptionKey;
    std::string doneKey;
    std::string doneEvilKey;
    i32 domain = 0;
    i32 subdomain = -1;
    Bytes chunk; // the byte code of the OnCompleted script; empty for none
    i32 counterMax = 0;
    i32 value51 = 0;
    bool showCorruption = false;
    bool redemption = false;
};

/// A block {20 value}, or the zero byte of a property that is not set.
inline Bytes blockOrZero(bool set, ByteSpan value)
{
    return set ? ListBuilder().add(20, value).build() : Bytes{0};
}

inline Bytes keyBlock(const std::string& key)
{
    ByteWriter text;
    text.lengthString(key);
    return blockOrZero(!key.empty(), text.buffer());
}

/// The fields of one quest record in the order the file keeps them: 1, 2,
/// 43 to 49, then 50, 51, 52, 54 and 55 where the record carries them.
inline Bytes questRecord(const QuestSpec& quest)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(quest.id));
    fields.add(2, std::string_view(quest.name));
    fields.add(43, keyBlock(quest.descriptionKey));
    fields.add(44, keyBlock(quest.doneKey));
    fields.add(45, blockOrZero(quest.domain != 0, i32Bytes(quest.domain)));
    fields.add(46, blockOrZero(quest.subdomain >= 0, i32Bytes(quest.subdomain)));
    fields.add(47, Bytes{0});
    // the script block: one source line, the size of the byte code, the byte code
    ByteWriter lines;
    lines.i32v(1);
    lines.lengthString("-- built");
    fields.add(48, quest.chunk.empty() ? Bytes{0}
                                       : ListBuilder()
                                             .add(21, lines.buffer())
                                             .add(22, i32Bytes(static_cast<i32>(quest.chunk.size())))
                                             .add(23, quest.chunk)
                                             .build());
    fields.add(49, Bytes{0});
    if (quest.counterMax != 0) {
        fields.add(50, i32Bytes(quest.counterMax));
    }
    if (quest.value51 != 0) {
        fields.add(51, i32Bytes(quest.value51));
    }
    fields.add(52, keyBlock(quest.doneEvilKey));
    if (quest.showCorruption) {
        fields.add(54, Bytes{1});
    }
    if (quest.redemption) {
        fields.add(55, Bytes{1});
    }
    ByteWriter record;
    for (const u8 byte : th::quest::kQuestRecordFlag) {
        record.u8v(byte);
    }
    record.bytes(fields.build());
    return record.buffer();
}

/// A quest file of these quests, {10 i32 99, 1 -> the records}.
inline Bytes questFileOf(const std::vector<QuestSpec>& quests)
{
    ListBuilder array;
    for (size_t i = 0; i < quests.size(); ++i) {
        array.add(static_cast<u32>(i), questRecord(quests[i]));
    }
    return ListBuilder().add(10, i32Bytes(99)).addList(1, array).build();
}

} // namespace th::test::texts
