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

} // namespace th::test::texts
