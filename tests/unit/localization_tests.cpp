// Where the text of the game lives. The strings sit in Excel 2003 SpreadsheetML
// tables: in the clear inside the packs (top item 28, plus items 82-85 and 90
// of the system pack) and XOR'ed with a seven byte key in the Language/*.8ld
// files. Quests, scripts, templates, interface layouts and the dialogue audio
// names address a row as TAG@SCENE ID@TEXT ID. The parsing here is inline on
// purpose: these tests pin the structure before a parser exists.

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace th;

namespace {

constexpr size_t npos = std::string_view::npos;

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::string_view asText(ByteSpan bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string_view asText(const Bytes& bytes)
{
    return asText(ByteSpan(bytes.data(), bytes.size()));
}

Bytes readFile(const std::filesystem::path& path)
{
    Result<Bytes> data = file::readAll(path);
    INFO(file::toUtf8(path));
    REQUIRE(data);
    return std::move(*data);
}

/// Every byte sequence is UTF-8: no overlongs, no surrogates, nothing above U+10FFFF.
bool validUtf8(std::string_view text)
{
    size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<u8>(text[i]);
        size_t extra = 0;
        if (c < 0x80) {
            extra = 0;
        } else if (c >= 0xC2 && c <= 0xDF) {
            extra = 1;
        } else if (c >= 0xE0 && c <= 0xEF) {
            extra = 2;
        } else if (c >= 0xF0 && c <= 0xF4) {
            extra = 3;
        } else {
            return false;
        }
        if (i + extra >= text.size() + (extra == 0 ? 1 : 0)) {
            return false;
        }
        for (size_t k = 1; k <= extra; ++k) {
            if ((static_cast<u8>(text[i + k]) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += extra + 1;
    }
    return true;
}

size_t countOf(std::string_view text, std::string_view needle)
{
    size_t n = 0;
    for (size_t pos = text.find(needle); pos != npos; pos = text.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

// --- 8ld: "M8LD", a seed byte, then text[i] ^ key[(seed + i) % 7] ---

constexpr std::array<u8, 7> kLdKey{0x4f, 0x4e, 0xe2, 0x99, 0xa5, 0x4d, 0x38};

Bytes decrypt8ld(const Bytes& data)
{
    REQUIRE(data.size() >= 5);
    REQUIRE(asText(data).substr(0, 4) == "M8LD");
    Bytes out(data.size() - 5);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(data[5 + i] ^ kLdKey[(data[4] + i) % 7]);
    }
    return out;
}

// --- SpreadsheetML: Workbook > Worksheet > Table > Row > Cell > Data ---

/// The text of one Data element: tags stripped, the five XML entities decoded.
std::string cellText(std::string_view raw)
{
    std::string out;
    bool inTag = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '<') {
            inTag = true;
        } else if (c == '>') {
            inTag = false;
        } else if (inTag) {
            continue;
        } else if (c == '&') {
            const size_t end = raw.find(';', i);
            const std::string_view entity = end == npos ? std::string_view() : raw.substr(i + 1, end - i - 1);
            if (entity == "amp") {
                out += '&';
            } else if (entity == "lt") {
                out += '<';
            } else if (entity == "gt") {
                out += '>';
            } else if (entity == "quot") {
                out += '"';
            } else if (entity == "apos") {
                out += '\'';
            } else if (entity.size() > 1 && entity[0] == '#') {
                // numeric character reference, decimal or hex, written back as UTF-8
                const bool hex = entity[1] == 'x' || entity[1] == 'X';
                const u32 code =
                    static_cast<u32>(std::stoul(std::string(entity.substr(hex ? 2 : 1)), nullptr, hex ? 16 : 10));
                if (code < 0x80) {
                    out += static_cast<char>(code);
                } else if (code < 0x800) {
                    out += static_cast<char>(0xC0 | (code >> 6));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                } else if (code < 0x10000) {
                    out += static_cast<char>(0xE0 | (code >> 12));
                    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                } else {
                    out += static_cast<char>(0xF0 | (code >> 18));
                    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
                    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                }
            } else {
                out += c;
                continue;
            }
            i = end;
        } else {
            out += c;
        }
    }
    return out;
}

/// Position of the next tag `<name` followed by a space, '>' or '/', or npos.
size_t findTag(std::string_view xml, std::string_view name, size_t from)
{
    for (size_t pos = xml.find(name, from); pos != npos; pos = xml.find(name, pos + 1)) {
        const size_t after = pos + name.size();
        if (after < xml.size() && (xml[after] == ' ' || xml[after] == '>' || xml[after] == '/')) {
            return pos;
        }
    }
    return npos;
}

using Row = std::vector<std::string>;

/// The rows of the table, cells placed by their ss:Index; an empty cell is "".
std::vector<Row> tableRows(std::string_view xml)
{
    std::vector<Row> rows;
    size_t pos = 0;
    while (true) {
        const size_t start = findTag(xml, "<Row", pos);
        if (start == npos) {
            break;
        }
        const size_t open = xml.find('>', start);
        REQUIRE(open != npos);
        if (xml[open - 1] == '/') {
            rows.emplace_back();
            pos = open + 1;
            continue;
        }
        const size_t end = xml.find("</Row>", open);
        REQUIRE(end != npos);
        const std::string_view body = xml.substr(open + 1, end - open - 1);
        Row row;
        size_t index = 0;
        size_t c = findTag(body, "<Cell", 0);
        while (c != npos) {
            size_t next = findTag(body, "<Cell", c + 5);
            if (next == npos) {
                next = body.size();
            }
            const std::string_view cell = body.substr(c, next - c);
            const std::string_view tag = cell.substr(0, cell.find('>'));
            const size_t ix = tag.find("ss:Index=\"");
            if (ix != npos) {
                const size_t quote = tag.find('"', ix + 10);
                index = static_cast<size_t>(std::stoul(std::string(tag.substr(ix + 10, quote - ix - 10)))) - 1;
            }
            std::string text;
            size_t data = findTag(cell, "<Data", 0);
            const size_t richData = findTag(cell, "<ss:Data", 0);
            if (richData < data) {
                data = richData;
            }
            // a Comment holds its own ss:Data; only the cell's own value counts
            if (data != npos && data < findTag(cell, "<Comment", 0)) {
                const size_t dataOpen = cell.find('>', data);
                size_t close = cell.find("</Data>", dataOpen);
                const size_t richClose = cell.find("</ss:Data>", dataOpen);
                if (richClose < close) {
                    close = richClose;
                }
                if (dataOpen != npos && close != npos) {
                    text = cellText(cell.substr(dataOpen + 1, close - dataOpen - 1));
                }
            }
            while (row.size() < index) {
                row.emplace_back();
            }
            row.push_back(text);
            ++index;
            c = next < body.size() ? next : npos;
        }
        rows.push_back(std::move(row));
        pos = end + 6;
    }
    return rows;
}

struct Line
{
    std::string scene;
    std::string id;
    std::string actor;
    std::string english; // the "TEXT / SPEECH" column
    std::string french;
    std::string german;
    std::string spanish;
    std::string italian;
};

/// One string table: the tag of its first cell and the rows under the header
/// that carry both a SCENE ID and a TEXT ID.
struct StringTable
{
    std::string tag;
    std::vector<Row> rows;
    std::vector<std::string> header;
    std::vector<Line> lines;

    [[nodiscard]] const Line* find(std::string_view scene, std::string_view id) const
    {
        for (const Line& line : lines) {
            if (str::iequals(line.scene, scene) && str::iequals(line.id, id)) {
                return &line;
            }
        }
        return nullptr;
    }

    [[nodiscard]] size_t count(std::string Line::* column) const
    {
        return static_cast<size_t>(
            std::count_if(lines.begin(), lines.end(), [&](const Line& line) { return !(line.*column).empty(); }));
    }
};

StringTable parseTable(std::string_view xml)
{
    StringTable table;
    table.rows = tableRows(xml);
    if (!table.rows.empty() && !table.rows[0].empty()) {
        table.tag = str::trim(table.rows[0][0]);
    }
    size_t headerRow = npos;
    for (size_t i = 0; i < table.rows.size() && headerRow == npos; ++i) {
        for (const std::string& cell : table.rows[i]) {
            if (cell == "SCENE ID") {
                headerRow = i;
                break;
            }
        }
    }
    if (headerRow == npos) {
        return table;
    }
    table.header = table.rows[headerRow];
    std::map<std::string, size_t> columns;
    for (size_t j = 0; j < table.header.size(); ++j) {
        if (!table.header[j].empty()) {
            columns[table.header[j]] = j;
        }
    }
    const auto column = [&](const Row& row, const char* name) -> std::string {
        const auto it = columns.find(name);
        if (it == columns.end() || it->second >= row.size()) {
            return {};
        }
        return str::trim(row[it->second]);
    };
    for (size_t i = headerRow + 1; i < table.rows.size(); ++i) {
        const Row& row = table.rows[i];
        Line line{column(row, "SCENE ID"), column(row, "TEXT ID"), column(row, "ACTOR"),   column(row, "TEXT / SPEECH"),
                  column(row, "FRENCH"),   column(row, "GERMAN"),  column(row, "SPANISH"), column(row, "ITALIAN")};
        if (!line.scene.empty() && !line.id.empty()) {
            table.lines.push_back(std::move(line));
        }
    }
    return table;
}

// --- the XML blocks of the packs: {10 source path, 11 size, 12 text} ---

struct XmlBlock
{
    std::string pack; // file name
    u32 item = 0;
    std::string source;
    i32 declaredSize = 0;
    std::string text; // as stored, trailing NUL included
};

std::optional<XmlBlock> xmlBlock(const container::Pack& pack, u32 item)
{
    const container::Entry* entry = pack.topList().find(item);
    if (!entry) {
        return std::nullopt;
    }
    const std::optional<container::List> list = container::parseList(pack.bytes(), *entry);
    if (!list || list->size() != 3) {
        return std::nullopt;
    }
    REQUIRE(list->entries[0].id == 10);
    REQUIRE(list->entries[1].id == 11);
    REQUIRE(list->entries[2].id == 12);
    XmlBlock block;
    block.pack = file::toUtf8(pack.path().filename());
    block.item = item;
    block.source = container::readLengthString(pack.bytes(), list->entries[0]);
    block.declaredSize = container::readI32(pack.bytes(), list->entries[1]);
    const container::Entry& text = list->entries[2];
    block.text = std::string(asText(pack.bytes().subspan(text.offset(), text.size())));
    return block;
}

/// Every XML block of the installation, read once for the whole test file.
const std::vector<XmlBlock>& xmlBlocks()
{
    static const std::vector<XmlBlock> blocks = [] {
        std::vector<XmlBlock> out;
        ContentRoot content(gameRoot());
        for (const ContentFile& f : content.scan()) {
            if (f.kind != ContentKind::ResourcePack) {
                continue;
            }
            Result<container::Pack> pack = container::Pack::open(f.path);
            REQUIRE(pack);
            if (std::optional<XmlBlock> block = xmlBlock(*pack, container::packItem::kEditorXml)) {
                out.push_back(std::move(*block));
            }
            if (f.path.filename() == "System.psp") {
                for (u32 item : {82u, 83u, 84u, 85u, 90u}) {
                    std::optional<XmlBlock> block = xmlBlock(*pack, item);
                    REQUIRE(block);
                    out.push_back(std::move(*block));
                }
            }
        }
        return out;
    }();
    return blocks;
}

const XmlBlock& systemBlock(u32 item)
{
    for (const XmlBlock& block : xmlBlocks()) {
        if (block.pack == "System.psp" && block.item == item) {
            return block;
        }
    }
    FAIL("System.psp has no item " << item);
    return xmlBlocks().front();
}

const XmlBlock& packBlock(std::string_view pack)
{
    for (const XmlBlock& block : xmlBlocks()) {
        if (block.pack == pack && block.item == container::packItem::kEditorXml) {
            return block;
        }
    }
    FAIL("no XML block in " << pack);
    return xmlBlocks().front();
}

/// The text of a block without the NUL that field 11 counts.
std::string_view xmlOf(const XmlBlock& block)
{
    return std::string_view(block.text).substr(0, block.text.size() - 1);
}

std::vector<std::filesystem::path> languageLdFiles(const std::filesystem::path& root)
{
    std::vector<std::filesystem::path> files;
    for (const std::filesystem::path& dir : {root / "Language", root / "Language" / "Apps"}) {
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.is_regular_file() && str::iequals(file::toUtf8(entry.path().extension()), ".8ld")) {
                files.push_back(entry.path());
            }
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

StringTable ldTable(const std::filesystem::path& path)
{
    const Bytes text = decrypt8ld(readFile(path));
    return parseTable(asText(text));
}

/// Folder and file names differ from the table tags in case and in spaces.
std::string nameKey(std::string_view name)
{
    std::string key;
    for (const char c : str::toLower(name)) {
        if (c != ' ') {
            key += c;
        }
    }
    return key;
}

} // namespace

TEST_CASE("Language.dat holds the language name and nothing else", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    CHECK(asText(readFile(root / "Language.dat")) == "ENGLISH\r\n");
    for (const char* language : {"ENGLISH", "FRENCH", "GERMAN", "ITALIAN", "SPANISH"}) {
        const Bytes data =
            readFile(root / "Expansion" / "SplitScreenPack" / "CONFIG_FILES" / language / "Language.dat");
        CHECK(asText(data) == std::string(language) + "\r\n");
    }
}

TEST_CASE("the editor XML of the packs is a SpreadsheetML string table", "[game]")
{
    if (gameRoot().empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<XmlBlock>& blocks = xmlBlocks();
    CHECK(blocks.size() == 123);
    size_t packBlocks = 0;
    size_t rpkTags = 0;
    size_t withLines = 0;
    size_t lines = 0;
    size_t english = 0, french = 0, german = 0, spanish = 0, italian = 0;
    for (const XmlBlock& block : blocks) {
        INFO(block.pack << " item " << block.item);
        CHECK(block.declaredSize == static_cast<i32>(block.text.size()));
        CHECK(str::startsWith(block.text, "<?xml version=\"1.0\"?>\r\n<?mso-application progid=\"Excel.Sheet\"?>\r\n"));
        CHECK(block.text.back() == '\0');
        CHECK(str::endsWith(xmlOf(block), "</Workbook>\r\n"));
        CHECK(validUtf8(block.text));
        CHECK(countOf(block.text, "<Worksheet ") == 1);
        CHECK(str::endsWith(str::toLower(block.source), ".xml"));
        const StringTable table = parseTable(xmlOf(block));
        CHECK_FALSE(table.tag.empty());
        if (block.item == container::packItem::kEditorXml) {
            ++packBlocks;
            if (str::endsWith(table.tag, "_RPK")) {
                ++rpkTags;
            }
        }
        if (!table.lines.empty()) {
            ++withLines;
        }
        lines += table.lines.size();
        english += table.count(&Line::english);
        french += table.count(&Line::french);
        german += table.count(&Line::german);
        spanish += table.count(&Line::spanish);
        italian += table.count(&Line::italian);
    }
    CHECK(packBlocks == 118);
    CHECK(rpkTags == 116); // INTERFACE_PATCH and STRUCTURES_TOWER_-_ROOMS lack the suffix
    CHECK(withLines == 7);
    CHECK(lines == 1363); // 1361 distinct keys: two rows of the interface patch repeat a key
    CHECK(english == 1288);
    CHECK(french == 1285);
    CHECK(german == 1286);
    CHECK(spanish == 1286);
    CHECK(italian == 1286);

    // the seven tables with rows, by tag
    const StringTable system = parseTable(xmlOf(systemBlock(28)));
    CHECK(system.tag == "SYSTEM_RPK");
    CHECK(system.lines.size() == 307);
    CHECK(system.count(&Line::english) == 244);
    const Line* gold = system.find("GENERIC_STRINGS", "GOLD");
    REQUIRE(gold);
    CHECK(gold->english == "Gold");
    CHECK(gold->french == "Or");
    CHECK(gold->spanish == "Oro");
    CHECK(gold->italian == "Oro");
    const StringTable interface = parseTable(xmlOf(packBlock("Interface.prp")));
    CHECK(interface.tag == "SYSTEM_RPK"); // shares the tag of the system table on purpose
    CHECK(interface.lines.size() == 503);
    CHECK(parseTable(xmlOf(packBlock("Interface Patch.prp"))).tag == "INTERFACE_PATCH");
    CHECK(parseTable(xmlOf(systemBlock(82))).tag == "SYSTEM_QUESTS_RPK");
    CHECK(parseTable(xmlOf(systemBlock(82))).lines.size() == 158);
    CHECK(parseTable(xmlOf(systemBlock(84))).tag == "TUTORIALMESSAGES_RPK");
    CHECK(parseTable(xmlOf(systemBlock(84))).lines.size() == 78);
    CHECK(parseTable(xmlOf(systemBlock(85))).tag == "TUTORIALMESSAGES_RPK");
    CHECK(parseTable(xmlOf(systemBlock(85))).lines.size() == 77);

    const StringTable messages = parseTable(xmlOf(systemBlock(83)));
    CHECK(messages.tag == "Tower_GeneralMessages");
    CHECK(messages.rows.size() == 257);
    CHECK(messages.lines.size() == 201);
    CHECK(messages.count(&Line::english) == 201);
    CHECK(messages.count(&Line::italian) == 201);
    const std::vector<std::string> expectedHeader{"ORDER",
                                                  "SCENE ID",
                                                  "TEXT ID",
                                                  "SCENE CONTEXT",
                                                  "TRIGGER",
                                                  "DIRECTION",
                                                  "ACTOR",
                                                  "TEXT / SPEECH",
                                                  "TIMING",
                                                  "MODE",
                                                  "DEV TEAM / MISC NOTES",
                                                  "LOCALISATION NOTES",
                                                  "FRENCH",
                                                  "GERMAN",
                                                  "SPANISH",
                                                  "ITALIAN"};
    CHECK(messages.header == expectedHeader);
    const Line* browns = messages.find("100", "10");
    REQUIRE(browns);
    CHECK(browns->actor == "BROWN_MINION");
    CHECK(browns->english == "Browns!");
    CHECK(browns->french == "Bruns!");
    CHECK(browns->german == "Braune!");
    CHECK(browns->spanish == "Parduzcos.");
    CHECK(browns->italian == "Marroni!");

    // the credits have no TEXT ID: 348 rows of scene CREDITS, addressed by ORDER
    const StringTable credits = parseTable(xmlOf(systemBlock(90)));
    CHECK(credits.tag == "FE_CREDITS");
    CHECK(credits.lines.empty());
    size_t creditRows = 0;
    for (const Row& row : credits.rows) {
        if (row.size() > 1 && row[1] == "CREDITS") {
            ++creditRows;
        }
    }
    CHECK(creditRows == 348);
}

TEST_CASE("the Language 8ld files are the same tables under a seven byte XOR", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // known plaintext: the messages table lies in the clear in the system pack
    const Bytes messages = decrypt8ld(readFile(root / "Language" / "Tower_GeneralMessages.8ld"));
    CHECK(asText(messages) == xmlOf(systemBlock(83)));

    const std::vector<std::filesystem::path> files = languageLdFiles(root);
    CHECK(files.size() == 42);
    size_t lines = 0;
    size_t english = 0, french = 0, german = 0, spanish = 0, italian = 0;
    std::map<std::string, StringTable> tables;
    for (const std::filesystem::path& path : files) {
        INFO(file::toUtf8(path));
        const Bytes text = decrypt8ld(readFile(path));
        CHECK(str::startsWith(asText(text), "<?xml version=\"1.0\"?>\r\n"));
        CHECK(str::endsWith(asText(text), "</Workbook>\r\n"));
        CHECK(validUtf8(asText(text)));
        StringTable table = parseTable(asText(text));
        CHECK_FALSE(table.tag.empty());
        lines += table.lines.size();
        english += table.count(&Line::english);
        french += table.count(&Line::french);
        german += table.count(&Line::german);
        spanish += table.count(&Line::spanish);
        italian += table.count(&Line::italian);
        tables[file::toUtf8(path.stem())] = std::move(table);
    }
    CHECK(lines == 2310);
    CHECK(english == 2309);
    CHECK(french == 2309);
    CHECK(german == 2309);
    CHECK(spanish == 2309);
    CHECK(italian == 2309);

    const StringTable& d1 = tables.at("D1_MAIN");
    CHECK(d1.tag == "D1_MAIN");
    CHECK(d1.lines.size() == 199);
    const Line* gate = d1.find("100", "10");
    REQUIRE(gate);
    CHECK(gate->actor == "GNARL");
    CHECK(gate->english == "Ah, you made it through the Gate, Sire!");
    CHECK(gate->german == "Ah, Ihr habt das Tor durchschritten, Herr!");
    const Line* peasant = d1.find("413", "10");
    REQUIRE(peasant);
    CHECK(peasant->actor == "FIELD_PEASANT_1");
    CHECK(peasant->english == "You rescued us! Our kneecaps are safe from the Halflings!");
    CHECK(tables.at("Config").tag == "CONFIG");
    CHECK(tables.at("Config").lines.size() == 196);
    CHECK(tables.at("Launcher").tag == "LAUNCHER");
    CHECK(tables.at("Launcher").lines.size() == 7);
    const StringTable& minions = tables.at("Minion - General Speech");
    CHECK(minions.tag == "Minion General Speech");
    CHECK(minions.lines.size() == 143);
    CHECK(std::all_of(minions.lines.begin(), minions.lines.end(), [](const Line& l) { return l.scene == "ignore"; }));

    // the peripheral lighting scripts use the same cipher around amBX XML
    size_t ambx = 0, ambxEmpty = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "amBXData")) {
        if (!entry.is_regular_file() || !str::iequals(file::toUtf8(entry.path().extension()), ".8ld")) {
            continue;
        }
        const Bytes data = readFile(entry.path());
        if (data.size() == 5) {
            ++ambxEmpty;
            continue;
        }
        const std::string text = str::trim(asText(decrypt8ld(data)));
        INFO(file::toUtf8(entry.path()));
        CHECK(str::startsWith(text, "<"));
        ++ambx;
    }
    CHECK(ambx == 66);
    CHECK(ambxEmpty == 2);
}

TEST_CASE("every dialogue file is named by the key of its line", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    std::map<std::string, std::filesystem::path> ldByName;
    for (const std::filesystem::path& path : languageLdFiles(root)) {
        ldByName[nameKey(file::toUtf8(path.stem()))] = path;
    }
    size_t folders = 0;
    size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "Language" / "ENGLISH")) {
        if (!entry.is_directory()) {
            continue;
        }
        ++folders;
        const std::string folder = file::toUtf8(entry.path().filename());
        INFO(folder);
        const auto ld = ldByName.find(nameKey(folder));
        REQUIRE(ld != ldByName.end());
        const StringTable table = ldTable(ld->second);
        std::set<std::string> keys;
        for (const Line& line : table.lines) {
            keys.insert(str::toLower(table.tag + "@" + line.scene + "@" + line.id));
        }
        std::set<std::string> stems;
        for (const auto& audio : std::filesystem::directory_iterator(entry.path())) {
            if (audio.is_regular_file() && str::iequals(file::toUtf8(audio.path().extension()), ".mp3")) {
                stems.insert(str::toLower(file::toUtf8(audio.path().stem())));
            }
        }
        files += stems.size();
        CHECK(stems == keys);
        if (folder == "Tower_GeneralMessages") {
            CHECK(stems.size() == 201);
        }
    }
    CHECK(folders == 39);
    CHECK(files == 1964);
}

TEST_CASE("the quests name their strings by key", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Bytes data = readFile(root / "Resources" / "System_Quests.spf");
    const ByteSpan bytes(data.data(), data.size());
    const std::optional<container::List> top = container::parseList(bytes, Span{0, bytes.size()});
    REQUIRE(top);
    REQUIRE(top->size() == 2);
    CHECK(top->entries[0].id == 10);
    CHECK(container::readI32(bytes, top->entries[0]) == 99);
    REQUIRE(top->entries[1].id == 1);
    const std::optional<container::List> array = container::parseList(bytes, top->entries[1]);
    REQUIRE(array);
    REQUIRE(array->size() == 82);

    // the same bytes sit in the system pack as item 70 -> 99 -> {10 size, 11 blob}
    {
        Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
        REQUIRE(system);
        const container::Entry* campaign = system->topList().find(70);
        REQUIRE(campaign);
        const std::optional<container::List> fields = container::parseList(system->bytes(), *campaign);
        REQUIRE(fields);
        const container::Entry* blob = fields->find(99);
        REQUIRE(blob);
        const std::optional<container::List> pair = container::parseList(system->bytes(), *blob);
        REQUIRE(pair);
        REQUIRE(pair->size() == 2);
        CHECK(container::readI32(system->bytes(), pair->entries[0]) == static_cast<i32>(data.size()));
        const container::Entry& copy = pair->entries[1];
        CHECK(asText(system->bytes().subspan(copy.offset(), copy.size())) == asText(data));
    }

    const StringTable questTable = parseTable(xmlOf(systemBlock(82)));
    std::set<std::string> rows;
    for (const Line& line : questTable.lines) {
        rows.insert(str::toLower(line.scene + "@" + line.id));
    }
    const auto keyOf = [&](const container::List& fields, u32 id) -> std::optional<std::string> {
        const container::Entry* field = fields.find(id);
        if (!field || field->size() == 1) {
            return std::nullopt; // a lone byte stands for "no key"
        }
        const std::optional<container::List> inner = container::parseList(bytes, *field);
        REQUIRE(inner);
        REQUIRE(inner->size() == 1);
        REQUIRE(inner->entries[0].id == 20);
        return container::readLengthString(bytes, inner->entries[0]);
    };
    std::set<i32> ids;
    std::set<std::string> keys;
    size_t descriptions = 0, done = 0, doneEvil = 0, sameName = 0, scripts = 0;
    for (size_t i = 0; i < array->size(); ++i) {
        const container::Entry& entry = array->entries[i];
        CHECK(entry.id == static_cast<u32>(i));
        const std::optional<container::Record> record = container::parseRecord(bytes, entry);
        REQUIRE(record);
        CHECK(record->flag == std::array<u8, 4>{92, 0, 70, 0});
        const container::List& fields = record->list;
        const container::Entry* idField = fields.find(1);
        REQUIRE(idField);
        ids.insert(container::readI32(bytes, *idField));
        const container::Entry* nameField = fields.find(2);
        REQUIRE(nameField);
        const std::string name = container::readLengthString(bytes, *nameField);
        for (u32 field : {43u, 44u, 52u}) {
            const std::optional<std::string> key = keyOf(fields, field);
            if (!key) {
                continue;
            }
            keys.insert(str::toLower(*key));
            const std::vector<std::string> parts = str::split(*key, '@');
            REQUIRE(parts.size() == 3);
            CHECK(str::iequals(parts[0], "SYSTEM_QUESTS_RPK"));
            if (str::iequals(parts[1], name)) {
                ++sameName;
            } else {
                CHECK(name == "D4_OPEN_ROYALHALLS"); // the keys spell it ROYALLHALLS
                CHECK(parts[1] == "D4_OPEN_ROYALLHALLS");
            }
            const std::string kind = str::toLower(parts[2]);
            descriptions += kind == "description";
            done += kind == "done";
            doneEvil += kind == "done_evil";
            INFO(*key);
            CHECK(rows.count(str::toLower(parts[1] + "@" + parts[2])) == 1);
        }
        if (i == 0) {
            CHECK(name == "D1_WORLDSTONE");
            CHECK(container::readI32(bytes, *idField) == 9);
            CHECK(keyOf(fields, 43) == "SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION");
            CHECK(keyOf(fields, 44) == "SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DONE");
            const Line* line = questTable.find("D1_WORLDSTONE", "DESCRIPTION");
            REQUIRE(line);
            CHECK(line->english == "Retrieve the Tower Heart");
            CHECK(line->german == "Findet das Turmherz.");
        }
        // field 48: the OnCompleted script as {21 source lines, 22 size, 23 chunk}
        const container::Entry* script = fields.find(48);
        REQUIRE(script);
        if (script->size() > 1) {
            ++scripts;
            const std::optional<container::List> block = container::parseList(bytes, *script);
            REQUIRE(block);
            const container::Entry* size = block->find(22);
            const container::Entry* code = block->find(23);
            REQUIRE(size);
            REQUIRE(code);
            CHECK(container::readI32(bytes, *size) == static_cast<i32>(code->size()));
            const Result<script::LuaChunk> chunk = script::parseChunk(bytes.subspan(code->offset(), code->size()));
            REQUIRE(chunk);
            CHECK(chunk->size == code->size());
        }
    }
    CHECK(ids.size() == 82);
    CHECK(*ids.begin() == 8);
    CHECK(*ids.rbegin() == 98);
    CHECK(descriptions == 69);
    CHECK(done == 69);
    CHECK(doneEvil == 20);
    CHECK(sameName == 156);
    CHECK(scripts == 28);
    CHECK(keys.size() == 158);
    CHECK(rows.size() == 158); // every row of the quest table is named by a quest
}

TEST_CASE("a script line resolves to its text and its voice", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path mapPath = root / "Maps" / "domain_01" / "Main Domain" / "HalflingMain.omp";
    Result<map::Map> halfling = map::loadMap(mapPath);
    REQUIRE(halfling);
    const auto script = std::find_if(halfling->scripts.begin(), halfling->scripts.end(),
                                     [](const map::ScriptEntry& s) { return s.name == "Gnarl_Party2"; });
    REQUIRE(script != halfling->scripts.end());
    CHECK(script->source.find("ShowMinionMasterText(\"D1_MAIN@603@10\")") != std::string::npos);
    const Result<script::LuaChunk> chunk = script::parseChunk(script->bytecode);
    REQUIRE(chunk);
    const auto hasString = [](const script::LuaFunction& f, std::string_view text) {
        return std::any_of(f.constants.begin(), f.constants.end(), [&](const script::LuaConstant& c) {
            return c.type == script::LuaType::String && c.string == text;
        });
    };
    CHECK(hasString(chunk->main, "ShowMinionMasterText"));
    CHECK(hasString(chunk->main, "D1_MAIN@603@10"));
    const StringTable d1 = ldTable(root / "Language" / "D1_MAIN.8ld");
    const Line* line = d1.find("603", "10");
    REQUIRE(line);
    CHECK(line->actor == "GNARL");
    CHECK(str::startsWith(line->english, "Well, well, well it appears Melvin the Halfling hero is all grown up"));
    CHECK(str::startsWith(line->french, "Eh bien, ce Melvin semble avoir grandi"));
    CHECK(std::filesystem::exists(root / "Language" / "ENGLISH" / "D1_MAIN" / "D1_MAIN@603@10.mp3"));

    // speech lines placed on the map: entity (22,64,70,0), field 49 -> [1] ->
    // line records (8,17,70,0) = {20 -> {33 -> {20 key}, ...}, 21 line id}
    const Bytes mapData = readFile(mapPath);
    const ByteSpan mapBytes(mapData.data(), mapData.size());
    size_t placedLines = 0;
    bool foundPeasant = false;
    for (const map::EntityGroup& group : halfling->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.flag != std::array<u8, 4>{22, 64, 70, 0}) {
                continue;
            }
            const std::optional<container::Record> record = container::parseRecord(mapBytes, entity.span);
            REQUIRE(record);
            const container::Entry* lines = record->list.find(49);
            if (!lines || lines->size() == 1) {
                continue;
            }
            const std::optional<container::List> wrapper = container::parseList(mapBytes, *lines);
            REQUIRE(wrapper);
            REQUIRE(wrapper->size() == 1);
            const std::optional<container::List> list = container::parseList(mapBytes, wrapper->entries[0]);
            REQUIRE(list);
            for (const container::Entry& item : list->entries) {
                const std::optional<container::Record> speech = container::parseRecord(mapBytes, item);
                REQUIRE(speech);
                CHECK(speech->flag == std::array<u8, 4>{8, 17, 70, 0});
                ++placedLines;
                const container::Entry* settings = speech->list.find(20);
                const container::Entry* lineId = speech->list.find(21);
                REQUIRE(settings);
                REQUIRE(lineId);
                const std::optional<container::List> inner = container::parseList(mapBytes, *settings);
                REQUIRE(inner);
                const container::Entry* tag = inner->find(33);
                if (!tag || tag->size() == 1) {
                    continue;
                }
                const std::optional<container::List> tagList = container::parseList(mapBytes, *tag);
                REQUIRE(tagList);
                const std::string key = container::readLengthString(mapBytes, tagList->entries[0]);
                if (key == "D1_MAIN@413@10") {
                    foundPeasant = true;
                    CHECK(container::readI32(mapBytes, *lineId) == 99);
                    CHECK(entity.scriptName == "TUT_2WC_PEASANT_01");
                    const Line* peasant = d1.find("413", "10");
                    REQUIRE(peasant);
                    CHECK(peasant->english == "You rescued us! Our kneecaps are safe from the Halflings!");
                    CHECK(std::filesystem::exists(root / "Language" / "ENGLISH" / "D1_MAIN" / "D1_MAIN@413@10.mp3"));
                }
            }
        }
    }
    CHECK(foundPeasant);
    CHECK(placedLines > 100);

    // tutorial messages: script -> template global id -> key -> row of the mouse / gamepad table
    Result<container::Pack> tutorials = container::Pack::open(root / "Resources" / "TutorialMessages.prp");
    REQUIRE(tutorials);
    const std::vector<container::AssetRecord> templates = tutorials->recordsOf(40);
    CHECK(templates.size() == 64);
    bool foundPod = false;
    for (const container::AssetRecord& t : templates) {
        CHECK(t.record.flag == std::array<u8, 4>{141, 0, 70, 0});
        const container::Entry* field = t.record.list.find(32);
        REQUIRE(field);
        const std::optional<container::List> list = container::parseList(tutorials->bytes(), *field);
        REQUIRE(list);
        const std::string key = container::readLengthString(tutorials->bytes(), list->entries[0]);
        CHECK(str::startsWith(str::toLower(key), "tutorialmessages_rpk@")); // some keys are written in lower case
        if (t.name == "PoisonPop_Lock") {
            foundPod = true;
            const container::Entry* globalId = t.record.list.find(22);
            REQUIRE(globalId);
            CHECK(container::readI32(tutorials->bytes(), *globalId) == 574619674);
            CHECK(key == "TUTORIALMESSAGES_RPK@500@20");
        }
    }
    CHECK(foundPod);
    const StringTable mouseTable = parseTable(xmlOf(systemBlock(84)));
    const Line* mouse = mouseTable.find("500", "20");
    REQUIRE(mouse);
    CHECK(mouse->english == "Hold SHIFT to lock on the Poison Pod");
    const StringTable gamepadTable = parseTable(xmlOf(systemBlock(85)));
    const Line* gamepad = gamepadTable.find("500", "20");
    REQUIRE(gamepad);
    CHECK(gamepad->english == "Hold <I=5> to lock onto the Poison Pod");
    Result<map::Map> elf = map::loadMap(root / "Maps" / "domain_02" / "Main Domain" / "ElfMain.omp");
    REQUIRE(elf);
    const auto tutorial = std::find_if(elf->scripts.begin(), elf->scripts.end(),
                                       [](const map::ScriptEntry& s) { return s.name == "c2_tut_target_lock_check"; });
    REQUIRE(tutorial != elf->scripts.end());
    CHECK(tutorial->source.find("DisplayTutorialMsg(\"PLAYER1\",574619674,0)") != std::string::npos);
    const Result<script::LuaChunk> tutorialChunk = script::parseChunk(tutorial->bytecode);
    REQUIRE(tutorialChunk);
    CHECK(std::any_of(
        tutorialChunk->main.constants.begin(), tutorialChunk->main.constants.end(),
        [](const script::LuaConstant& c) { return c.type == script::LuaType::Number && c.number == 574619674.0; }));

    // interface layouts and the executable address the system table by key
    for (const auto& [pack, records, hits] : {std::tuple{"Interface.prp", size_t{69}, size_t{618}},
                                              std::tuple{"Interface Patch.prp", size_t{91}, size_t{662}}}) {
        Result<container::Pack> ui = container::Pack::open(root / "Resources" / pack);
        REQUIRE(ui);
        const std::vector<container::AssetRecord> layouts = ui->recordsOf(39);
        CHECK(layouts.size() == records);
        size_t found = 0;
        for (const container::AssetRecord& layout : layouts) {
            CHECK(layout.record.flag == std::array<u8, 4>{35, 0, 113, 0});
            found += countOf(str::toLower(asText(ui->recordBytes(layout))), "system_rpk@");
        }
        CHECK(found == hits);
    }
    const std::string exe = str::toLower(asText(readFile(root / "Overlord.exe")));
    CHECK(countOf(exe, "system_rpk@") == 123);
    CHECK(countOf(exe, "interface_patch@") == 18);
    CHECK(exe.find("system_rpk@generic_strings@gold") != std::string::npos);
}
