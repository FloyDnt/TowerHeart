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
                dataStart = npos;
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
            continue;
        }
        if (inCell && commentDepth == 0 && !haveValue && !tag->closing && isDataTag(tag->name)) {
            const std::optional<std::string_view> type = attribute(tag->attributes, "ss:Type");
            if (!type || (*type != "String" && *type != "Number" && *type != "Boolean")) {
                return Error("cell data of an unexpected type: " + std::string(type ? *type : "none"));
            }
            if (tag->selfClosing) {
                haveValue = true; // <Data ss:Type="String"/> is an empty cell
            } else {
                dataStart = tag->end;
            }
            continue;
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
            if (tag->selfClosing) {
                sheet.rows.emplace_back();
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
            if (const std::optional<size_t> index = countAttribute(tag->attributes, "ss:Index", ok)) {
                if (*index == 0 || *index - 1 < column) {
                    return Error("a cell index runs backwards");
                }
                column = *index - 1;
            }
            if (!ok) {
                return Error("a cell index is not a number");
            }
            if (tag->selfClosing) {
                row.resize(column);
                row.emplace_back();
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

} // namespace th::text
