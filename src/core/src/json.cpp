#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace th::json {

namespace {

const Value& nullValue()
{
    static const Value instance;
    return instance;
}

class Parser
{
public:
    explicit Parser(std::string_view text) : m_text(text) {}

    Result<Value> run()
    {
        // one UTF-8 byte order mark at the very start, as a text editor saves
        // a file; anywhere else it is an error like any other character
        if (m_text.starts_with("\xEF\xBB\xBF")) {
            m_pos = 3;
        }
        try {
            Value v = value();
            skipSpace();
            if (m_pos != m_text.size()) {
                fail("trailing characters");
            }
            return v;
        } catch (const Error& e) {
            return e;
        }
    }

private:
    [[noreturn]] void fail(const std::string& what) const
    {
        throw Error("json: " + what + " at offset " + std::to_string(m_pos));
    }

    void skipSpace()
    {
        while (m_pos < m_text.size() &&
               (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' || m_text[m_pos] == '\n' || m_text[m_pos] == '\r')) {
            ++m_pos;
        }
    }

    bool consume(char c)
    {
        skipSpace();
        if (m_pos < m_text.size() && m_text[m_pos] == c) {
            ++m_pos;
            return true;
        }
        return false;
    }

    void expect(char c)
    {
        if (!consume(c)) {
            fail(std::string("expected '") + c + "'");
        }
    }

    Value value()
    {
        skipSpace();
        if (m_pos >= m_text.size()) {
            fail("unexpected end");
        }
        const char c = m_text[m_pos];
        if (c == '{' || c == '[') {
            // every level is a call of its own, so a text from elsewhere nested
            // without end would take the stack down
            if (++m_depth > kMaxDepth) {
                fail("nested deeper than " + std::to_string(kMaxDepth) + " levels");
            }
            Value nested = c == '{' ? object() : array();
            --m_depth;
            return nested;
        }
        if (c == '"') {
            return Value(string());
        }
        if (m_text.substr(m_pos, 4) == "true") {
            m_pos += 4;
            return Value(true);
        }
        if (m_text.substr(m_pos, 5) == "false") {
            m_pos += 5;
            return Value(false);
        }
        if (m_text.substr(m_pos, 4) == "null") {
            m_pos += 4;
            return Value(nullptr);
        }
        return number();
    }

    Value object()
    {
        expect('{');
        Value::Object members;
        if (consume('}')) {
            return Value(std::move(members));
        }
        for (;;) {
            skipSpace();
            std::string key = string();
            expect(':');
            members.emplace_back(std::move(key), value());
            if (consume(',')) {
                continue;
            }
            expect('}');
            return Value(std::move(members));
        }
    }

    Value array()
    {
        expect('[');
        Value::Array items;
        if (consume(']')) {
            return Value(std::move(items));
        }
        for (;;) {
            items.push_back(value());
            if (consume(',')) {
                continue;
            }
            expect(']');
            return Value(std::move(items));
        }
    }

    Value number()
    {
        const size_t start = m_pos;
        while (m_pos < m_text.size() &&
               (std::isdigit(static_cast<unsigned char>(m_text[m_pos])) || m_text[m_pos] == '-' ||
                m_text[m_pos] == '+' || m_text[m_pos] == '.' || m_text[m_pos] == 'e' || m_text[m_pos] == 'E')) {
            ++m_pos;
        }
        if (start == m_pos) {
            fail("unexpected character");
        }
        const std::string token(m_text.substr(start, m_pos - start));
        char* end = nullptr;
        const double v = std::strtod(token.c_str(), &end);
        if (end != token.c_str() + token.size()) {
            fail("bad number");
        }
        return Value(v);
    }

    std::string string()
    {
        expect('"');
        std::string out;
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos++];
            if (c == '"') {
                return out;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (m_pos >= m_text.size()) {
                break;
            }
            const char e = m_text[m_pos++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': appendUtf8(out, escapedCode()); break;
            default: fail("bad escape");
            }
        }
        fail("unterminated string");
    }

    /// The four hexadecimal digits behind \u.
    unsigned hexDigits()
    {
        unsigned code = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_pos < m_text.size() ? m_text[m_pos] : '\0';
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                fail("bad unicode escape: \\u takes four hexadecimal digits");
            }
            code = code * 16 + static_cast<unsigned>(
                                   std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(c) - 'a' + 10);
            ++m_pos;
        }
        return code;
    }

    /// The character of a \u escape: a character past the basic plane is a
    /// pair, a high half then \u and a low half; a half alone is no character.
    unsigned escapedCode()
    {
        const unsigned first = hexDigits();
        if (first >= 0xDC00 && first <= 0xDFFF) {
            fail("bad unicode escape: a low half of a pair alone");
        }
        if (first < 0xD800 || first > 0xDBFF) {
            return first;
        }
        if (m_text.substr(m_pos, 2) != "\\u") {
            fail("bad unicode escape: a high half of a pair alone");
        }
        m_pos += 2;
        const unsigned second = hexDigits();
        if (second < 0xDC00 || second > 0xDFFF) {
            fail("bad unicode escape: a high half followed by no low half");
        }
        return 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00);
    }

    static void appendUtf8(std::string& out, unsigned code)
    {
        if (code < 0x80) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    static constexpr size_t kMaxDepth = 256;

    std::string_view m_text;
    size_t m_pos = 0;
    size_t m_depth = 0;
};

void writeString(std::string& out, const std::string& s)
{
    // JSON text is UTF-8; a string that is not was read off a file without
    // str::utf8FromFileBytes(), and is repaired here rather than written broken
    const bool valid = str::isUtf8(s);
    assert(valid && "a string handed to the JSON writer is not UTF-8");
    const std::string repaired = valid ? std::string() : str::utf8Sanitized(s);
    out.push_back('"');
    for (const char c : valid ? s : repaired) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out.push_back(c);
            }
        }
    }
    out.push_back('"');
}

void write(std::string& out, const Value& v, bool pretty, int depth)
{
    const std::string indent = pretty ? std::string(static_cast<size_t>(depth) * 2, ' ') : std::string();
    const std::string inner = pretty ? std::string(static_cast<size_t>(depth + 1) * 2, ' ') : std::string();
    const char* nl = pretty ? "\n" : "";

    switch (v.type()) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += v.asBool() ? "true" : "false"; break;
    case Value::Type::Number: {
        const double n = v.asNumber();
        if (std::floor(n) == n && std::fabs(n) < 1e15) {
            out += std::to_string(static_cast<long long>(n));
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.17g", n);
            out += buf;
        }
        break;
    }
    case Value::Type::String: writeString(out, v.asString()); break;
    case Value::Type::Array: {
        if (v.asArray().empty()) {
            out += "[]";
            break;
        }
        out += "[";
        out += nl;
        bool first = true;
        for (const Value& item : v.asArray()) {
            if (!first) {
                out += ",";
                out += nl;
            }
            first = false;
            out += inner;
            write(out, item, pretty, depth + 1);
        }
        out += nl;
        out += indent + "]";
        break;
    }
    case Value::Type::Object: {
        if (v.asObject().empty()) {
            out += "{}";
            break;
        }
        out += "{";
        out += nl;
        bool first = true;
        for (const auto& [key, item] : v.asObject()) {
            if (!first) {
                out += ",";
                out += nl;
            }
            first = false;
            out += inner;
            writeString(out, key);
            out += pretty ? ": " : ":";
            write(out, item, pretty, depth + 1);
        }
        out += nl;
        out += indent + "}";
        break;
    }
    }
}

} // namespace

const Value& Value::get(std::string_view key) const
{
    for (const auto& [k, v] : m_object) {
        if (k == key) {
            return v;
        }
    }
    return nullValue();
}

bool Value::has(std::string_view key) const
{
    for (const auto& [k, v] : m_object) {
        if (k == key) {
            return true;
        }
    }
    return false;
}

Value& Value::set(std::string key, Value value)
{
    if (m_type != Type::Object) {
        m_type = Type::Object;
        m_object.clear();
    }
    for (auto& [k, v] : m_object) {
        if (k == key) {
            v = std::move(value);
            return v;
        }
    }
    m_object.emplace_back(std::move(key), std::move(value));
    return m_object.back().second;
}

void Value::push(Value value)
{
    if (m_type != Type::Array) {
        m_type = Type::Array;
        m_array.clear();
    }
    m_array.push_back(std::move(value));
}

Result<Value> parse(std::string_view text)
{
    Parser parser(text);
    return parser.run();
}

std::string stringify(const Value& value, bool pretty)
{
    std::string out;
    write(out, value, pretty, 0);
    if (pretty) {
        out.push_back('\n');
    }
    return out;
}

} // namespace th::json
