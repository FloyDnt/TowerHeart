#include <th/core/strings.hpp>
#include <th/text/spreadsheet.hpp>

#include <optional>

namespace th::text {
namespace {

constexpr size_t npos = std::string_view::npos;

/// Every workbook of the game starts with exactly this, CR LF included.
constexpr std::string_view kDeclaration = "<?xml version=\"1.0\"?>\r\n";

struct Tag
{
    std::string_view name;       // "Cell", "ss:Data"
    std::string_view attributes; // everything behind the name
    bool closing = false;
    bool selfClosing = false;
    size_t begin = 0; // the '<'
    size_t end = 0;   // one past the '>'
};

/// Walks the element tags of the document. Declarations and comments are
/// skipped; an attribute value may hold anything but a quote.
class TagScanner
{
public:
    explicit TagScanner(std::string_view xml) : m_xml(xml) {}

    [[nodiscard]] std::optional<Tag> next()
    {
        while (m_pos < m_xml.size()) {
            const size_t open = m_xml.find('<', m_pos);
            if (open == npos) {
                m_pos = m_xml.size();
                return std::nullopt;
            }
            size_t i = open + 1;
            bool quoted = false;
            while (i < m_xml.size() && (quoted || m_xml[i] != '>')) {
                if (m_xml[i] == '"') {
                    quoted = !quoted;
                }
                ++i;
            }
            if (i >= m_xml.size()) {
                m_failed = true;
                return std::nullopt;
            }
            std::string_view body = m_xml.substr(open + 1, i - open - 1);
            m_pos = i + 1;
            if (!body.empty() && (body.front() == '?' || body.front() == '!')) {
                continue; // declaration, comment or doctype
            }
            Tag tag;
            tag.begin = open;
            tag.end = i + 1;
            if (!body.empty() && body.front() == '/') {
                tag.closing = true;
                body.remove_prefix(1);
            }
            if (!body.empty() && body.back() == '/') {
                tag.selfClosing = true;
                body.remove_suffix(1);
            }
            const size_t space = body.find_first_of(" \t\r\n");
            tag.name = body.substr(0, space);
            tag.attributes = space == npos ? std::string_view() : body.substr(space);
            return tag;
        }
        return std::nullopt;
    }

    [[nodiscard]] bool failed() const { return m_failed; }

private:
    std::string_view m_xml;
    size_t m_pos = 0;
    bool m_failed = false;
};

/// Value of `name="..."` in a tag's attributes, still escaped.
std::optional<std::string_view> attribute(std::string_view attributes, std::string_view name)
{
    for (size_t pos = attributes.find(name); pos != npos; pos = attributes.find(name, pos + 1)) {
        const size_t after = pos + name.size();
        const bool boundary = pos == 0 || attributes[pos - 1] == ' ' || attributes[pos - 1] == '\t' ||
                              attributes[pos - 1] == '\r' || attributes[pos - 1] == '\n';
        if (!boundary || after + 1 >= attributes.size() || attributes[after] != '=' || attributes[after + 1] != '"') {
            continue;
        }
        const size_t close = attributes.find('"', after + 2);
        if (close == npos) {
            return std::nullopt;
        }
        return attributes.substr(after + 2, close - after - 2);
    }
    return std::nullopt;
}

/// A decimal count in an attribute; nullopt when the attribute is absent.
/// `ok` goes false when it is there but is not a count.
std::optional<size_t> countAttribute(std::string_view attributes, std::string_view name, bool& ok)
{
    const std::optional<std::string_view> text = attribute(attributes, name);
    if (!text) {
        return std::nullopt;
    }
    if (text->empty()) {
        ok = false;
        return std::nullopt;
    }
    size_t value = 0;
    for (const char c : *text) {
        if (c < '0' || c > '9' || value > (npos - 9) / 10) {
            ok = false;
            return std::nullopt;
        }
        value = value * 10 + static_cast<size_t>(c - '0');
    }
    return value;
}

void appendUtf8(std::string& out, u32 code)
{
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
}

/// One entity: the five named ones plus decimal and hexadecimal references.
/// `end` receives the position behind the ';'.
bool decodeEntity(std::string_view raw, size_t start, std::string& out, size_t& end)
{
    const size_t semicolon = raw.find(';', start);
    if (semicolon == npos || semicolon == start + 1) {
        return false;
    }
    const std::string_view name = raw.substr(start + 1, semicolon - start - 1);
    end = semicolon + 1;
    if (name == "amp") {
        out += '&';
    } else if (name == "lt") {
        out += '<';
    } else if (name == "gt") {
        out += '>';
    } else if (name == "quot") {
        out += '"';
    } else if (name == "apos") {
        out += '\'';
    } else if (name.size() > 1 && name[0] == '#') {
        const bool hex = name[1] == 'x' || name[1] == 'X';
        u32 code = 0;
        for (size_t i = hex ? 2 : 1; i < name.size(); ++i) {
            const char c = name[i];
            const u32 digit = c >= '0' && c <= '9'   ? static_cast<u32>(c - '0')
                              : c >= 'a' && c <= 'f' ? static_cast<u32>(c - 'a' + 10)
                              : c >= 'A' && c <= 'F' ? static_cast<u32>(c - 'A' + 10)
                                                     : 16u;
            if (digit >= (hex ? 16u : 10u) || code > 0x10FFFF) {
                return false;
            }
            code = code * (hex ? 16u : 10u) + digit;
        }
        if (code > 0x10FFFF) {
            return false;
        }
        appendUtf8(out, code);
    } else {
        return false;
    }
    return true;
}

/// The text of a Data element: the markup of a formatted cell (<B>, <I>,
/// <Font>) dropped, entities decoded.
std::string textOf(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        const char c = raw[i];
        if (c == '<') {
            const size_t close = raw.find('>', i);
            i = close == npos ? raw.size() : close + 1;
        } else if (c == '&') {
            size_t end = 0;
            if (decodeEntity(raw, i, out, end)) {
                i = end;
            } else {
                out += c;
                ++i;
            }
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

bool isDataTag(std::string_view name)
{
    return name == "Data" || name == "ss:Data";
}

/// Where a cell lies in the text: its tags and the tags of its Data.
struct CellPlace
{
    size_t column = 0;
    size_t begin = 0;      // the '<' of <Cell
    size_t openEnd = 0;    // one past the '>' of the opening tag
    size_t closeBegin = 0; // the '<' of </Cell>; the end of a <Cell/>
    size_t end = 0;        // one past </Cell>, or past a <Cell/>
    std::string_view attributes;
    bool selfClosing = false;
    bool hasIndex = false;
    bool hasFormula = false;
    bool hasOther = false;   // a Comment or another element beside the Data
    size_t dataBegin = npos; // the '<' of the Data element, npos without one
    size_t dataOpenEnd = 0;
    size_t dataCloseBegin = 0;
    size_t dataEnd = 0;
    bool dataSelfClosing = false;
    std::string_view dataType;
    bool formatted = false; // html40 markup in the Data
};

/// Where a row lies in the text, and its cells in the order written.
struct RowPlace
{
    size_t openEnd = 0;
    bool selfClosing = false;
    std::vector<CellPlace> cells;
};

/// The table of the workbook and, when `layout` is given, where its rows and
/// cells lie: one RowPlace per row of the sheet, in the same order.
Result<Sheet> readSheet(std::string_view xml, std::vector<RowPlace>* layout);

/// Where the line of the element at `pos` starts: the CR LF in front of the
/// spaces before it, or `pos` when the element shares its line.
size_t lineStartOf(std::string_view xml, size_t pos)
{
    size_t i = pos;
    while (i > 0 && (xml[i - 1] == ' ' || xml[i - 1] == '\t')) {
        --i;
    }
    if (i == 0 || xml[i - 1] != '\n') {
        return pos;
    }
    --i;
    if (i > 0 && xml[i - 1] == '\r') {
        --i;
    }
    return i;
}

/// The attributes of a cell hold nothing but an ss:Index (or nothing).
bool onlyIndex(std::string_view attributes)
{
    std::string rest(attributes);
    if (const size_t at = rest.find("ss:Index=\""); at != std::string::npos) {
        const size_t close = rest.find('"', at + 10);
        rest.erase(at, close == std::string::npos ? std::string::npos : close + 1 - at);
    }
    return rest.find_first_not_of(" \t\r\n") == std::string::npos;
}

bool blank(std::string_view text)
{
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

} // namespace

std::string_view Sheet::cell(size_t row, size_t column) const
{
    if (row >= rows.size() || column >= rows[row].size()) {
        return {};
    }
    return rows[row][column];
}

Result<Sheet> parseSheet(std::string_view xml)
{
    return readSheet(xml, nullptr);
}

namespace {

Result<Sheet> readSheet(std::string_view xml, std::vector<RowPlace>* layout)
{
    // The pack copies store the text with the NUL their size field counts.
    while (!xml.empty() && xml.back() == '\0') {
        xml.remove_suffix(1);
    }
    if (!str::startsWith(xml, kDeclaration)) {
        return Error("not a workbook of the game: it does not open on the XML declaration");
    }

    Sheet sheet;
    std::string worksheet;
    std::vector<std::string> row;
    std::string value;
    size_t tables = 0;
    size_t column = 0;
    size_t commentDepth = 0;
    size_t dataStart = npos;
    bool root = true;
    bool inTable = false;
    bool inRow = false;
    bool inCell = false;
    bool haveValue = false;
    RowPlace rowPlace;
    CellPlace cellPlace;

    TagScanner scanner(xml);
    while (const std::optional<Tag> tag = scanner.next()) {
        if (root) {
            if (tag->name != "Workbook") {
                return Error("not a workbook of the game: the root element is " + std::string(tag->name));
            }
            root = false;
            continue;
        }
        if (dataStart != npos) {
            // inside a cell value: its own markup is skipped, the closing tag ends it
            if (tag->closing && isDataTag(tag->name)) {
                value = textOf(xml.substr(dataStart, tag->begin - dataStart));
                haveValue = true;
                if (layout) {
                    cellPlace.dataCloseBegin = tag->begin;
                    cellPlace.dataEnd = tag->end;
                }
                dataStart = npos;
            } else if (layout) {
                cellPlace.formatted = true;
            }
            continue;
        }
        if (tag->name == "Comment") {
            // the developers' comment on a header cell carries a Data of its
            // own, which is not the value of the cell
            if (tag->closing) {
                commentDepth -= commentDepth > 0 ? 1 : 0;
            } else if (!tag->selfClosing) {
                ++commentDepth;
            }
            cellPlace.hasOther = cellPlace.hasOther || inCell;
            continue;
        }
        if (inCell && commentDepth == 0 && !haveValue && !tag->closing && isDataTag(tag->name)) {
            const std::optional<std::string_view> type = attribute(tag->attributes, "ss:Type");
            if (!type || (*type != "String" && *type != "Number" && *type != "Boolean")) {
                return Error("cell data of an unexpected type: " + std::string(type ? *type : "none"));
            }
            if (layout) {
                cellPlace.dataBegin = tag->begin;
                cellPlace.dataOpenEnd = tag->end;
                cellPlace.dataType = *type;
                cellPlace.formatted = tag->attributes.find("html40") != std::string_view::npos;
            }
            if (tag->selfClosing) {
                haveValue = true; // <Data ss:Type="String"/> is an empty cell
                cellPlace.dataSelfClosing = true;
                cellPlace.dataCloseBegin = tag->end;
                cellPlace.dataEnd = tag->end;
            } else {
                dataStart = tag->end;
            }
            continue;
        }
        if (inCell && commentDepth == 0 && tag->name != "Cell") {
            // a second Data, a NamedCell: kept when the cell is written again
            cellPlace.hasOther = true;
        }
        if (tag->name == "Worksheet") {
            if (!tag->closing) {
                const std::optional<std::string_view> name = attribute(tag->attributes, "ss:Name");
                worksheet = name ? textOf(*name) : std::string();
            }
            continue;
        }
        if (tag->name == "Table") {
            if (tag->closing) {
                inTable = false;
            } else if (++tables > 1) {
                return Error("the workbook holds more than one table");
            } else {
                inTable = !tag->selfClosing;
                sheet.name = worksheet;
            }
            continue;
        }
        if (!inTable) {
            continue;
        }
        if (tag->name == "Row") {
            if (tag->closing) {
                if (!inRow) {
                    return Error("a row ends where none began");
                }
                sheet.rows.push_back(std::move(row));
                row.clear();
                if (layout) {
                    layout->push_back(std::move(rowPlace));
                }
                inRow = false;
                continue;
            }
            if (inRow) {
                return Error("a row begins inside a row");
            }
            // ss:Index says where the row sits on the sheet. Nothing addresses
            // a row by that position - the dictionary reads columns by name -
            // and the empty templates of the packs end on a formatting row at
            // 65536, so the rows are kept as they are written.
            bool ok = true;
            if (const std::optional<size_t> index = countAttribute(tag->attributes, "ss:Index", ok)) {
                if (*index == 0 || *index - 1 < sheet.rows.size()) {
                    return Error("a row index runs backwards");
                }
            }
            if (!ok) {
                return Error("a row index is not a number");
            }
            column = 0;
            rowPlace = RowPlace{};
            rowPlace.openEnd = tag->end;
            rowPlace.selfClosing = tag->selfClosing;
            if (tag->selfClosing) {
                sheet.rows.emplace_back();
                if (layout) {
                    layout->push_back(std::move(rowPlace));
                }
            } else {
                inRow = true;
            }
            continue;
        }
        if (tag->name == "Cell" && inRow) {
            if (tag->closing) {
                if (!inCell) {
                    return Error("a cell ends where none began");
                }
                row.resize(column);
                row.push_back(std::move(value));
                value.clear();
                if (layout) {
                    cellPlace.closeBegin = tag->begin;
                    cellPlace.end = tag->end;
                    rowPlace.cells.push_back(cellPlace);
                }
                ++column;
                inCell = false;
                haveValue = false;
                continue;
            }
            if (inCell) {
                return Error("a cell begins inside a cell");
            }
            // ss:Index names the column; the cells it skips are not written
            bool ok = true;
            const std::optional<size_t> index = countAttribute(tag->attributes, "ss:Index", ok);
            if (index) {
                if (*index == 0 || *index - 1 < column) {
                    return Error("a cell index runs backwards");
                }
                column = *index - 1;
            }
            if (!ok) {
                return Error("a cell index is not a number");
            }
            cellPlace = CellPlace{};
            cellPlace.column = column;
            cellPlace.begin = tag->begin;
            cellPlace.openEnd = tag->end;
            cellPlace.attributes = tag->attributes;
            cellPlace.selfClosing = tag->selfClosing;
            cellPlace.hasIndex = index.has_value();
            cellPlace.hasFormula = attribute(tag->attributes, "ss:Formula").has_value();
            if (tag->selfClosing) {
                row.resize(column);
                row.emplace_back();
                if (layout) {
                    cellPlace.closeBegin = tag->end;
                    cellPlace.end = tag->end;
                    rowPlace.cells.push_back(cellPlace);
                }
                ++column;
            } else {
                inCell = true;
                haveValue = false;
                value.clear();
            }
        }
    }
    if (scanner.failed()) {
        return Error("a tag of the workbook is not terminated");
    }
    if (inTable || inRow || inCell || dataStart != npos) {
        return Error("the workbook ends inside an element");
    }
    if (tables == 0) {
        return Error("the workbook holds no table");
    }
    return sheet;
}

} // namespace

std::string escapeCellText(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + text.size() / 8);
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\n': out += "&#10;"; break;
        case '-':
            // the sheets never write two hyphens in a row: every hyphen that
            // another follows is a reference
            out += i + 1 < text.size() && text[i + 1] == '-' ? "&#45;" : "-";
            break;
        default:
            if (static_cast<u8>(c) == 0xC2 && i + 1 < text.size() && static_cast<u8>(text[i + 1]) == 0xA0) {
                out += "&#160;"; // U+00A0, the no-break space
                ++i;
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

std::string_view cellChangeName(CellChange change)
{
    switch (change) {
    case CellChange::Unchanged: return "unchanged";
    case CellChange::Replaced: return "replaced";
    case CellChange::Written: return "written into an empty cell";
    case CellChange::Inserted: return "inserted";
    case CellChange::Plain: return "made a plain String cell";
    case CellChange::Emptied: return "emptied";
    case CellChange::Removed: return "removed";
    }
    return "unchanged";
}

Result<CellRewrite> rewriteCell(std::string_view xml, size_t row, size_t column, std::string_view text)
{
    if (!str::isUtf8(text)) {
        return Error("the text is not UTF-8");
    }
    for (const char c : text) {
        if (static_cast<u8>(c) < 0x20 && c != '\n' && c != '\t') {
            return Error(c == '\r' ? std::string("the text holds a carriage return; a line break in a cell is a line "
                                                 "feed alone")
                                   : str::format("the text holds the control character {}", static_cast<int>(c)));
        }
    }
    std::vector<RowPlace> rows;
    Result<Sheet> sheet = readSheet(xml, &rows);
    if (!sheet) {
        return sheet.error();
    }
    if (row >= rows.size()) {
        return Error(str::format("the table has {} rows; there is no row {}", rows.size(), row));
    }
    const RowPlace& place = rows[row];
    if (place.selfClosing) {
        return Error(str::format("row {} is written as <Row/>, which holds no cell", row));
    }
    const CellPlace* cell = nullptr;
    const CellPlace* previous = nullptr;
    const CellPlace* next = nullptr;
    for (const CellPlace& each : place.cells) {
        if (each.column < column) {
            previous = &each;
        } else if (each.column == column) {
            cell = &each;
        } else if (next == nullptr) {
            next = &each;
        }
    }

    CellRewrite out;
    out.oldText = std::string(sheet->cell(row, column));
    const std::string escaped = escapeCellText(text);
    const std::string data = "<Data ss:Type=\"String\">" + escaped + "</Data>";
    const auto splice = [&](size_t from, size_t to, std::string_view with, CellChange change) {
        out.xml.reserve(xml.size() - (to - from) + with.size());
        out.xml.append(xml.substr(0, from));
        out.xml.append(with);
        out.xml.append(xml.substr(to));
        out.change = change;
        return std::move(out);
    };
    const auto unchanged = [&]() {
        out.xml = std::string(xml);
        out.change = CellChange::Unchanged;
        return std::move(out);
    };

    if (cell == nullptr) {
        if (text.empty()) {
            return unchanged();
        }
        // an index only where the column does not follow the cell before it,
        // as the sheets write it; the cell behind the gap names its column
        // already, so it stays where it is
        const bool indexed = column != (previous != nullptr ? previous->column + 1 : 0);
        std::string inserted;
        if (const CellPlace* sibling = next != nullptr ? next : previous) {
            const size_t start = lineStartOf(xml, sibling->begin);
            inserted = std::string(xml.substr(start, sibling->begin - start));
        }
        inserted += "<Cell";
        if (indexed) {
            inserted += str::format(" ss:Index=\"{}\"", column + 1);
        }
        inserted += ">" + data + "</Cell>";
        const size_t at = previous != nullptr ? previous->end : place.openEnd;
        return splice(at, at, inserted, CellChange::Inserted);
    }
    if (cell->hasFormula) {
        return Error(str::format("the cell at row {}, column {} holds a formula, whose result the sheet would write "
                                 "again",
                                 row, column + 1));
    }
    const std::string attributes(cell->attributes);
    if (cell->dataBegin == npos) {
        if (text.empty()) {
            return unchanged();
        }
        if (cell->selfClosing) {
            return splice(cell->begin, cell->end, "<Cell" + attributes + ">" + data + "</Cell>", CellChange::Written);
        }
        return splice(cell->openEnd, cell->openEnd, data, CellChange::Written);
    }
    if (text.empty()) {
        // the sheets write an empty cell without a Data element, and leave out
        // a cell that would carry nothing but its column
        const bool alone = !cell->hasOther && blank(xml.substr(cell->openEnd, cell->dataBegin - cell->openEnd)) &&
                           blank(xml.substr(cell->dataEnd, cell->closeBegin - cell->dataEnd));
        if (!alone) {
            return splice(cell->dataBegin, cell->dataEnd, {}, CellChange::Emptied);
        }
        if (onlyIndex(cell->attributes) && (next == nullptr || next->hasIndex)) {
            return splice(lineStartOf(xml, cell->begin), cell->end, {}, CellChange::Removed);
        }
        return splice(cell->begin, cell->end, "<Cell" + attributes + "/>", CellChange::Emptied);
    }
    if (!cell->formatted && cell->dataType == "String" && !cell->dataSelfClosing) {
        return splice(cell->dataOpenEnd, cell->dataCloseBegin, escaped, CellChange::Replaced);
    }
    return splice(cell->dataBegin, cell->dataEnd, data,
                  cell->formatted || cell->dataType != "String" ? CellChange::Plain : CellChange::Replaced);
}

} // namespace th::text
