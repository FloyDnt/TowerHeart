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
/// skipped, a comment to its -->; an attribute value may hold anything but a
/// quote.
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
            // a comment ends at its -->, whatever it holds
            if (m_xml.compare(open, 4, "<!--") == 0) {
                const size_t close = m_xml.find("-->", open + 4);
                if (close == npos) {
                    m_failed = true;
                    return std::nullopt;
                }
                m_pos = close + 3;
                continue;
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

/// Whether a reference names a character: a NUL, a code past the last plane
/// and the halves of a surrogate pair are none.
bool isCharacter(u32 code)
{
    return code != 0 && code <= 0x10FFFF && (code < 0xD800 || code > 0xDFFF);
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
        if (!isCharacter(code)) {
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

/// The place ss:Index names, counted from 1, as an index from 0; none when
/// the tag carries none. Refused when it is no count or lies in front of
/// `next`, the first place the tag may take: the rows and the cells of a
/// sheet only ever move on.
Result<std::optional<size_t>> indexAttribute(std::string_view attributes, size_t next, std::string_view what)
{
    bool ok = true;
    const std::optional<size_t> index = countAttribute(attributes, "ss:Index", ok);
    if (index && (*index == 0 || *index - 1 < next)) {
        return Error(str::format("a {} index runs backwards", what));
    }
    if (!ok) {
        return Error(str::format("a {} index is not a number", what));
    }
    if (!index) {
        return std::optional<size_t>();
    }
    return std::optional<size_t>(*index - 1);
}

/// Reads the one table of a workbook tag by tag. The layout of the sheet -
/// the rows, the cursor of the cells with the columns ss:Index skips, and
/// where each row and cell lies when a layout is asked for - is kept apart
/// from the reading of the value of a cell: its Data element, its type, the
/// text of a formatted cell, the comment a header cell carries.
class SheetReader
{
public:
    SheetReader(std::string_view xml, std::vector<RowPlace>* layout) : m_xml(xml), m_layout(layout) {}

    /// One tag of the document, in the order written.
    [[nodiscard]] Status take(const Tag& tag);

    /// The table once every tag is read; `unterminated` when the scanner
    /// stopped on a tag without its '>'.
    [[nodiscard]] Result<Sheet> finish(bool unterminated);

private:
    // the value of a cell
    void takeDataEnd(const Tag& tag);
    void takeComment(const Tag& tag);
    [[nodiscard]] Status takeDataOpen(const Tag& tag);

    // the layout of the sheet
    [[nodiscard]] Status takeLayout(const Tag& tag);
    [[nodiscard]] Status takeTable(const Tag& tag);
    [[nodiscard]] Status openRow(const Tag& tag);
    [[nodiscard]] Status closeRow();
    [[nodiscard]] Status openCell(const Tag& tag);
    [[nodiscard]] Status closeCell(const Tag& tag);
    /// The value read into the column of the cursor, which moves on by one.
    void placeValue(std::string value);

    std::string_view m_xml;
    std::vector<RowPlace>* m_layout;
    Sheet m_sheet;
    std::string m_worksheet;
    std::vector<std::string> m_row;
    size_t m_tables = 0;
    size_t m_column = 0;
    bool m_root = true;
    bool m_inTable = false;
    bool m_inRow = false;
    bool m_inCell = false;
    RowPlace m_rowPlace;
    CellPlace m_cellPlace;

    std::string m_value;
    bool m_haveValue = false;
    size_t m_dataStart = npos;
    size_t m_commentDepth = 0;
};

Status SheetReader::take(const Tag& tag)
{
    if (m_root) {
        if (tag.name != "Workbook") {
            return Error("not a workbook of the game: the root element is " + std::string(tag.name));
        }
        m_root = false;
        return Status::success();
    }
    if (m_dataStart != npos) {
        takeDataEnd(tag);
        return Status::success();
    }
    if (tag.name == "Comment") {
        takeComment(tag);
        return Status::success();
    }
    const bool inValue = m_inCell && m_commentDepth == 0;
    if (inValue && !m_haveValue && !tag.closing && isDataTag(tag.name)) {
        return takeDataOpen(tag);
    }
    if (inValue && tag.name != "Cell") {
        // a second Data, a NamedCell: kept when the cell is written again
        m_cellPlace.hasOther = true;
    }
    return takeLayout(tag);
}

/// A tag of the layout: the worksheet, the table, a row, a cell.
Status SheetReader::takeLayout(const Tag& tag)
{
    if (tag.name == "Worksheet") {
        if (!tag.closing) {
            const std::optional<std::string_view> name = attribute(tag.attributes, "ss:Name");
            m_worksheet = name ? textOf(*name) : std::string();
        }
        return Status::success();
    }
    if (tag.name == "Table") {
        return takeTable(tag);
    }
    if (!m_inTable) {
        return Status::success();
    }
    if (tag.name == "Row") {
        return tag.closing ? closeRow() : openRow(tag);
    }
    if (tag.name == "Cell" && m_inRow) {
        return tag.closing ? closeCell(tag) : openCell(tag);
    }
    return Status::success();
}

/// Inside a cell value: its own markup is skipped, the closing tag ends it.
void SheetReader::takeDataEnd(const Tag& tag)
{
    if (tag.closing && isDataTag(tag.name)) {
        m_value = textOf(m_xml.substr(m_dataStart, tag.begin - m_dataStart));
        m_haveValue = true;
        m_cellPlace.dataCloseBegin = tag.begin;
        m_cellPlace.dataEnd = tag.end;
        m_dataStart = npos;
    } else {
        m_cellPlace.formatted = true;
    }
}

/// The developers' comment on a header cell carries a Data of its own, which
/// is not the value of the cell.
void SheetReader::takeComment(const Tag& tag)
{
    if (tag.closing) {
        m_commentDepth -= m_commentDepth > 0 ? 1 : 0;
    } else if (!tag.selfClosing) {
        ++m_commentDepth;
    }
    m_cellPlace.hasOther = m_cellPlace.hasOther || m_inCell;
}

Status SheetReader::takeDataOpen(const Tag& tag)
{
    const std::optional<std::string_view> type = attribute(tag.attributes, "ss:Type");
    if (!type || (*type != "String" && *type != "Number" && *type != "Boolean")) {
        return Error("cell data of an unexpected type: " + std::string(type ? *type : "none"));
    }
    m_cellPlace.dataBegin = tag.begin;
    m_cellPlace.dataOpenEnd = tag.end;
    m_cellPlace.dataType = *type;
    m_cellPlace.formatted = tag.attributes.find("html40") != std::string_view::npos;
    if (tag.selfClosing) {
        m_haveValue = true; // <Data ss:Type="String"/> is an empty cell
        m_cellPlace.dataSelfClosing = true;
        m_cellPlace.dataCloseBegin = tag.end;
        m_cellPlace.dataEnd = tag.end;
    } else {
        m_dataStart = tag.end;
    }
    return Status::success();
}

Status SheetReader::takeTable(const Tag& tag)
{
    if (tag.closing) {
        m_inTable = false;
    } else if (++m_tables > 1) {
        return Error("the workbook holds more than one table");
    } else {
        m_inTable = !tag.selfClosing;
        m_sheet.name = m_worksheet;
    }
    return Status::success();
}

Status SheetReader::openRow(const Tag& tag)
{
    if (m_inRow) {
        return Error("a row begins inside a row");
    }
    // ss:Index says where the row sits on the sheet. Nothing addresses a row
    // by that position - the dictionary reads columns by name - and the empty
    // templates of the packs end on a formatting row at 65536, so the rows are
    // kept as they are written.
    if (Result<std::optional<size_t>> index = indexAttribute(tag.attributes, m_sheet.rows.size(), "row"); !index) {
        return index.error();
    }
    m_column = 0;
    m_rowPlace = RowPlace{};
    m_rowPlace.openEnd = tag.end;
    m_rowPlace.selfClosing = tag.selfClosing;
    if (tag.selfClosing) {
        m_sheet.rows.emplace_back();
        if (m_layout) {
            m_layout->push_back(std::move(m_rowPlace));
        }
    } else {
        m_inRow = true;
    }
    return Status::success();
}

Status SheetReader::closeRow()
{
    if (!m_inRow) {
        return Error("a row ends where none began");
    }
    m_sheet.rows.push_back(std::move(m_row));
    m_row.clear();
    if (m_layout) {
        m_layout->push_back(std::move(m_rowPlace));
    }
    m_inRow = false;
    return Status::success();
}

Status SheetReader::openCell(const Tag& tag)
{
    if (m_inCell) {
        return Error("a cell begins inside a cell");
    }
    // ss:Index names the column; the cells it skips are not written
    Result<std::optional<size_t>> index = indexAttribute(tag.attributes, m_column, "cell");
    if (!index) {
        return index.error();
    }
    m_column = index->value_or(m_column);
    m_cellPlace = CellPlace{};
    m_cellPlace.column = m_column;
    m_cellPlace.begin = tag.begin;
    m_cellPlace.openEnd = tag.end;
    m_cellPlace.attributes = tag.attributes;
    m_cellPlace.selfClosing = tag.selfClosing;
    m_cellPlace.hasIndex = index->has_value();
    m_cellPlace.hasFormula = attribute(tag.attributes, "ss:Formula").has_value();
    if (tag.selfClosing) {
        m_cellPlace.closeBegin = tag.end;
        m_cellPlace.end = tag.end;
        placeValue(std::string());
    } else {
        m_inCell = true;
        m_haveValue = false;
        m_value.clear();
    }
    return Status::success();
}

Status SheetReader::closeCell(const Tag& tag)
{
    if (!m_inCell) {
        return Error("a cell ends where none began");
    }
    m_cellPlace.closeBegin = tag.begin;
    m_cellPlace.end = tag.end;
    placeValue(std::move(m_value));
    m_value.clear();
    m_inCell = false;
    m_haveValue = false;
    return Status::success();
}

void SheetReader::placeValue(std::string value)
{
    m_row.resize(m_column);
    m_row.push_back(std::move(value));
    if (m_layout) {
        m_rowPlace.cells.push_back(m_cellPlace);
    }
    ++m_column;
}

Result<Sheet> SheetReader::finish(bool unterminated)
{
    if (unterminated) {
        return Error("a tag of the workbook is not terminated");
    }
    if (m_inTable || m_inRow || m_inCell || m_dataStart != npos || m_commentDepth != 0) {
        return Error("the workbook ends inside an element");
    }
    if (m_tables == 0) {
        return Error("the workbook holds no table");
    }
    return std::move(m_sheet);
}

Result<Sheet> readSheet(std::string_view xml, std::vector<RowPlace>* layout)
{
    // The pack copies store the text with the NUL their size field counts.
    while (!xml.empty() && xml.back() == '\0') {
        xml.remove_suffix(1);
    }
    if (!str::startsWith(xml, kDeclaration)) {
        return Error("not a workbook of the game: it does not open on the XML declaration");
    }
    SheetReader reader(xml, layout);
    TagScanner scanner(xml);
    while (const std::optional<Tag> tag = scanner.next()) {
        if (Status status = reader.take(*tag); !status) {
            return status.error();
        }
    }
    return reader.finish(scanner.failed());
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

namespace {

/// The text a cell takes: UTF-8 with no control character but a line feed
/// and a tab.
Status checkCellText(std::string_view text)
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
    return Status::success();
}

/// The cell of a row at a column, if the row writes one, and the cells the
/// row writes in front of it and behind it.
struct CellNeighbours
{
    const CellPlace* cell = nullptr;
    const CellPlace* previous = nullptr;
    const CellPlace* next = nullptr;
};

CellNeighbours neighboursOf(const RowPlace& row, size_t column)
{
    CellNeighbours out;
    for (const CellPlace& each : row.cells) {
        if (each.column < column) {
            out.previous = &each;
        } else if (each.column == column) {
            out.cell = &each;
        } else if (out.next == nullptr) {
            out.next = &each;
        }
    }
    return out;
}

/// What a rewrite works on: the text, the row and the cell with its
/// neighbours, the column, and the new text escaped and as a Data element.
struct CellContext
{
    std::string_view xml;
    const RowPlace& row;
    CellNeighbours around;
    size_t column = 0;
    std::string escaped;
    std::string data;
};

/// One change of the text: the bytes from `from` to `to` replaced by `with`.
struct CellSplice
{
    size_t from = 0;
    size_t to = 0;
    std::string with;
    CellChange change = CellChange::Unchanged;
};

/// A cell the row does not write, put in behind the cell before it. An
/// index only where the column does not follow the cell before it, as the
/// sheets write it; the cell behind the gap names its column already, so it
/// stays where it is.
CellSplice insertedCell(const CellContext& at)
{
    const CellPlace* previous = at.around.previous;
    const bool indexed = at.column != (previous != nullptr ? previous->column + 1 : 0);
    std::string inserted;
    if (const CellPlace* sibling = at.around.next != nullptr ? at.around.next : previous) {
        const size_t start = lineStartOf(at.xml, sibling->begin);
        inserted = std::string(at.xml.substr(start, sibling->begin - start));
    }
    inserted += "<Cell";
    if (indexed) {
        inserted += str::format(" ss:Index=\"{}\"", at.column + 1);
    }
    inserted += ">" + at.data + "</Cell>";
    const size_t place = previous != nullptr ? previous->end : at.row.openEnd;
    return {place, place, std::move(inserted), CellChange::Inserted};
}

/// A cell without a Data element given one.
CellSplice writtenCell(const CellContext& at)
{
    const CellPlace& cell = *at.around.cell;
    if (cell.selfClosing) {
        return {cell.begin, cell.end, "<Cell" + std::string(cell.attributes) + ">" + at.data + "</Cell>",
                CellChange::Written};
    }
    return {cell.openEnd, cell.openEnd, at.data, CellChange::Written};
}

/// The sheets write an empty cell without a Data element, and leave out a
/// cell that would carry nothing but its column.
CellSplice emptiedCell(const CellContext& at)
{
    const CellPlace& cell = *at.around.cell;
    const bool alone = !cell.hasOther && blank(at.xml.substr(cell.openEnd, cell.dataBegin - cell.openEnd)) &&
                       blank(at.xml.substr(cell.dataEnd, cell.closeBegin - cell.dataEnd));
    if (!alone) {
        return {cell.dataBegin, cell.dataEnd, {}, CellChange::Emptied};
    }
    if (onlyIndex(cell.attributes) && (at.around.next == nullptr || at.around.next->hasIndex)) {
        return {lineStartOf(at.xml, cell.begin), cell.end, {}, CellChange::Removed};
    }
    return {cell.begin, cell.end, "<Cell" + std::string(cell.attributes) + "/>", CellChange::Emptied};
}

/// The text of a plain String cell replaced in place; any other Data element
/// replaced by a plain String one.
CellSplice replacedData(const CellContext& at)
{
    const CellPlace& cell = *at.around.cell;
    if (!cell.formatted && cell.dataType == "String" && !cell.dataSelfClosing) {
        return {cell.dataOpenEnd, cell.dataCloseBegin, at.escaped, CellChange::Replaced};
    }
    return {cell.dataBegin, cell.dataEnd, at.data,
            cell.formatted || cell.dataType != "String" ? CellChange::Plain : CellChange::Replaced};
}

/// The change the text makes to the cell; refused on a cell with a formula.
Result<CellSplice> spliceOf(const CellContext& at, std::string_view text, CellPosition position)
{
    const CellPlace* cell = at.around.cell;
    if (cell == nullptr) {
        return text.empty() ? CellSplice{} : insertedCell(at);
    }
    if (cell->hasFormula) {
        return Error(str::format("the cell at row {}, column {} holds a formula, whose result the sheet would write "
                                 "again",
                                 position.row, position.column + 1));
    }
    if (cell->dataBegin == npos) {
        return text.empty() ? CellSplice{} : writtenCell(at);
    }
    return text.empty() ? emptiedCell(at) : replacedData(at);
}

} // namespace

Result<CellRewrite> rewriteCell(std::string_view xml, CellPosition position, std::string_view text)
{
    if (Status status = checkCellText(text); !status) {
        return status.error();
    }
    std::vector<RowPlace> rows;
    Result<Sheet> sheet = readSheet(xml, &rows);
    if (!sheet) {
        return sheet.error();
    }
    if (position.row >= rows.size()) {
        return Error(str::format("the table has {} rows; there is no row {}", rows.size(), position.row));
    }
    const RowPlace& row = rows[position.row];
    if (row.selfClosing) {
        return Error(str::format("row {} is written as <Row/>, which holds no cell", position.row));
    }
    const std::string escaped = escapeCellText(text);
    const CellContext at{xml,
                         row,
                         neighboursOf(row, position.column),
                         position.column,
                         escaped,
                         "<Data ss:Type=\"String\">" + escaped + "</Data>"};
    Result<CellSplice> splice = spliceOf(at, text, position);
    if (!splice) {
        return splice.error();
    }
    CellRewrite out;
    out.oldText = std::string(sheet->cell(position.row, position.column));
    out.xml.reserve(xml.size() - (splice->to - splice->from) + splice->with.size());
    out.xml.append(xml.substr(0, splice->from));
    out.xml.append(splice->with);
    out.xml.append(xml.substr(splice->to));
    out.change = splice->change;
    return out;
}

} // namespace th::text
