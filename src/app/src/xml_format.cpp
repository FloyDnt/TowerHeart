#include "xml_format.hpp"

#include <th/core/strings.hpp>

#include <cctype>
#include <vector>

namespace th::app {
namespace {

// Recursion depth guard, the way script::parseChunk bounds its own nested
// prototypes: a real document never nests this deep, a hostile or corrupt one
// should fail rather than blow the stack.
constexpr int kMaxDepth = 200;

struct Attribute
{
    std::string name;
    std::string value; // quotes stripped, entities left as written
};

struct Node
{
    enum class Kind
    {
        Element,
        Text,
        Comment,     // inner text, without <!-- -->
        Instruction, // <?target ...?>, `raw` holds everything between <? and ?>
        Other,       // <!DOCTYPE ...>, <![CDATA[...]]>: printed back verbatim
    } kind;
    std::string name;                  // Element only
    std::vector<Attribute> attributes; // Element only
    std::string raw;                   // Text / Comment / Instruction / Other
    std::vector<Node> children;        // Element only
};

bool isNameChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == '.' || c == ':';
}

/// True when every character is XML whitespace; text between two tags that
/// carries none of its own is dropped rather than printed as an empty line.
bool blank(std::string_view text)
{
    for (const char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) {
            return false;
        }
    }
    return true;
}

/// Reads the attributes of a start tag, from right after the tag name up to
/// (not including) the '>' or "/>" that ends it. False on anything that is
/// not a well formed name="value" pair.
bool parseAttributes(std::string_view xml, size_t& pos, std::vector<Attribute>& out)
{
    while (pos < xml.size()) {
        while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos])) != 0) {
            ++pos;
        }
        if (pos >= xml.size()) {
            return false;
        }
        if (xml[pos] == '>' || (xml[pos] == '/' && pos + 1 < xml.size() && xml[pos + 1] == '>')) {
            return true;
        }
        const size_t nameStart = pos;
        while (pos < xml.size() && isNameChar(xml[pos])) {
            ++pos;
        }
        if (pos == nameStart) {
            return false;
        }
        Attribute attr;
        attr.name = std::string(xml.substr(nameStart, pos - nameStart));
        while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos])) != 0) {
            ++pos;
        }
        if (pos >= xml.size() || xml[pos] != '=') {
            return false;
        }
        ++pos;
        while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos])) != 0) {
            ++pos;
        }
        if (pos >= xml.size() || (xml[pos] != '"' && xml[pos] != '\'')) {
            return false;
        }
        const char quote = xml[pos++];
        const size_t valueStart = pos;
        while (pos < xml.size() && xml[pos] != quote) {
            ++pos;
        }
        if (pos >= xml.size()) {
            return false;
        }
        attr.value = std::string(xml.substr(valueStart, pos - valueStart));
        ++pos; // the closing quote
        out.push_back(std::move(attr));
    }
    return false;
}

bool parseNodes(std::string_view xml, size_t& pos, std::vector<Node>& out, std::string_view closing, int depth);

/// Parses one element: its name, attributes, and, unless self closed, its
/// children and closing tag. `pos` sits right after the '<' on entry.
bool parseElement(std::string_view xml, size_t& pos, Node& node, int depth)
{
    if (depth > kMaxDepth) {
        return false;
    }
    const size_t nameStart = pos;
    while (pos < xml.size() && isNameChar(xml[pos])) {
        ++pos;
    }
    if (pos == nameStart) {
        return false;
    }
    node.kind = Node::Kind::Element;
    node.name = std::string(xml.substr(nameStart, pos - nameStart));
    if (!parseAttributes(xml, pos, node.attributes)) {
        return false;
    }
    if (pos + 1 < xml.size() && xml[pos] == '/' && xml[pos + 1] == '>') {
        pos += 2;
        return true;
    }
    if (pos >= xml.size() || xml[pos] != '>') {
        return false;
    }
    ++pos; // the '>' that opens the element
    return parseNodes(xml, pos, node.children, node.name, depth + 1);
}

/// Parses siblings up to the tag that closes `closing`, consuming it; an
/// empty `closing` means the top of the document, where nothing closes and
/// the loop instead runs to the end of the input.
bool parseNodes(std::string_view xml, size_t& pos, std::vector<Node>& out, std::string_view closing, int depth)
{
    while (pos < xml.size()) {
        if (xml[pos] != '<') {
            const size_t start = pos;
            const size_t next = xml.find('<', pos);
            pos = next == std::string_view::npos ? xml.size() : next;
            Node text;
            text.kind = Node::Kind::Text;
            text.raw = std::string(xml.substr(start, pos - start));
            out.push_back(std::move(text));
            continue;
        }
        if (xml.compare(pos, 4, "<!--") == 0) {
            const size_t end = xml.find("-->", pos + 4);
            if (end == std::string_view::npos) {
                return false;
            }
            Node comment;
            comment.kind = Node::Kind::Comment;
            comment.raw = std::string(xml.substr(pos + 4, end - (pos + 4)));
            out.push_back(std::move(comment));
            pos = end + 3;
            continue;
        }
        if (xml.compare(pos, 9, "<![CDATA[") == 0) {
            const size_t end = xml.find("]]>", pos + 9);
            if (end == std::string_view::npos) {
                return false;
            }
            Node other;
            other.kind = Node::Kind::Other;
            other.raw = std::string(xml.substr(pos, end + 3 - pos));
            out.push_back(std::move(other));
            pos = end + 3;
            continue;
        }
        if (xml.compare(pos, 2, "<?") == 0) {
            const size_t end = xml.find("?>", pos + 2);
            if (end == std::string_view::npos) {
                return false;
            }
            Node instruction;
            instruction.kind = Node::Kind::Instruction;
            instruction.raw = std::string(xml.substr(pos + 2, end - (pos + 2)));
            out.push_back(std::move(instruction));
            pos = end + 2;
            continue;
        }
        if (xml.compare(pos, 2, "</") == 0) {
            if (closing.empty()) {
                return false; // a close tag with nothing open to match
            }
            size_t p = pos + 2;
            const size_t nameStart = p;
            while (p < xml.size() && isNameChar(xml[p])) {
                ++p;
            }
            if (xml.substr(nameStart, p - nameStart) != closing) {
                return false; // mismatched close tag
            }
            while (p < xml.size() && std::isspace(static_cast<unsigned char>(xml[p])) != 0) {
                ++p;
            }
            if (p >= xml.size() || xml[p] != '>') {
                return false;
            }
            pos = p + 1;
            return true;
        }
        if (pos + 1 < xml.size() && xml[pos + 1] == '!') {
            // a doctype or another declaration this viewer does not expect to
            // meet in the game's tables; printed back verbatim rather than
            // interpreted
            const size_t end = xml.find('>', pos);
            if (end == std::string_view::npos) {
                return false;
            }
            Node other;
            other.kind = Node::Kind::Other;
            other.raw = std::string(xml.substr(pos, end + 1 - pos));
            out.push_back(std::move(other));
            pos = end + 1;
            continue;
        }
        // an element start tag
        Node element;
        ++pos; // consume '<'
        if (!parseElement(xml, pos, element, depth)) {
            return false;
        }
        out.push_back(std::move(element));
    }
    return closing.empty();
}

void indent(int depth, std::string& out)
{
    out.append(static_cast<size_t>(depth) * 2, ' ');
}

void printAttributes(const Node& node, std::string& out)
{
    for (const Attribute& a : node.attributes) {
        out += ' ';
        out += a.name;
        out += "=\"";
        out += a.value;
        out += '"';
    }
}

void printSiblings(const std::vector<Node>& nodes, int depth, std::string& out);

void printNode(const Node& node, int depth, std::string& out)
{
    switch (node.kind) {
    case Node::Kind::Instruction:
        indent(depth, out);
        out += "<?";
        out += node.raw;
        out += "?>\r\n";
        return;
    case Node::Kind::Comment:
        indent(depth, out);
        out += "<!--";
        out += node.raw;
        out += "-->\r\n";
        return;
    case Node::Kind::Other:
        indent(depth, out);
        out += node.raw;
        out += "\r\n";
        return;
    case Node::Kind::Text: return; // a stray one is handled by printSiblings
    case Node::Kind::Element: break;
    }

    indent(depth, out);
    out += '<';
    out += node.name;
    printAttributes(node, out);
    if (node.children.empty()) {
        out += "/>\r\n";
        return;
    }
    if (node.children.size() == 1 && node.children.front().kind == Node::Kind::Text &&
        !blank(node.children.front().raw)) {
        out += '>';
        out += str::trim(node.children.front().raw);
        out += "</";
        out += node.name;
        out += ">\r\n";
        return;
    }
    out += ">\r\n";
    printSiblings(node.children, depth + 1, out);
    indent(depth, out);
    out += "</";
    out += node.name;
    out += ">\r\n";
}

void printSiblings(const std::vector<Node>& nodes, int depth, std::string& out)
{
    for (const Node& n : nodes) {
        if (n.kind == Node::Kind::Text) {
            if (!blank(n.raw)) {
                indent(depth, out);
                out += str::trim(n.raw);
                out += "\r\n";
            }
            continue;
        }
        printNode(n, depth, out);
    }
}

} // namespace

FormattedXml formatXml(std::string_view xml)
{
    std::vector<Node> nodes;
    size_t pos = 0;
    if (!parseNodes(xml, pos, nodes, {}, 0) || pos != xml.size()) {
        return {std::string(xml), false};
    }
    std::string out;
    printSiblings(nodes, 0, out);
    return {std::move(out), true};
}

} // namespace th::app
