#include <th/core/strings.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iterator>

namespace th::str {

std::string toLower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool iequals(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool startsWith(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

std::vector<std::string> split(std::string_view text, char separator)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(separator, start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        out.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

std::string trim(std::string_view text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string groupDigits(u64 value)
{
    std::string digits = std::to_string(value);
    std::string out;
    int count = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (count != 0 && count % 3 == 0) {
            out.push_back(' ');
        }
        out.push_back(*it);
        ++count;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string hex(ByteSpan bytes, size_t maxBytes)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    const size_t n = std::min(bytes.size(), maxBytes);
    out.reserve(n * 3);
    for (size_t i = 0; i < n; ++i) {
        if (i != 0) {
            out.push_back(' ');
        }
        out.push_back(kDigits[bytes[i] >> 4]);
        out.push_back(kDigits[bytes[i] & 0x0F]);
    }
    if (bytes.size() > maxBytes) {
        out += " ..";
    }
    return out;
}

std::string printable(ByteSpan bytes, size_t maxBytes)
{
    std::string out;
    const size_t n = std::min(bytes.size(), maxBytes);
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const u8 c = bytes[i];
        out.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '.');
    }
    return out;
}

bool isPrintableAscii(ByteSpan bytes)
{
    return std::all_of(bytes.begin(), bytes.end(), [](u8 c) { return c >= 0x20 && c < 0x7F; });
}

namespace {

/// Length of the well formed UTF-8 sequence at `at`, zero when the bytes
/// there do not start one. Never looks past the end of `text`.
size_t utf8SequenceAt(std::string_view text, size_t at)
{
    const auto byte = [&](size_t i) { return static_cast<u8>(text[i]); };
    const u8 lead = byte(at);
    if (lead < 0x80) {
        return 1;
    }
    size_t length = 0;
    u8 low = 0x80; // bounds of the second byte rule out overlong forms, surrogates and values above U+10FFFF
    u8 high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        low = lead == 0xE0 ? u8{0xA0} : u8{0x80};
        high = lead == 0xED ? u8{0x9F} : u8{0xBF};
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        low = lead == 0xF0 ? u8{0x90} : u8{0x80};
        high = lead == 0xF4 ? u8{0x8F} : u8{0xBF};
    } else {
        return 0;
    }
    if (text.size() - at < length) {
        return 0;
    }
    if (byte(at + 1) < low || byte(at + 1) > high) {
        return 0;
    }
    for (size_t i = 2; i < length; ++i) {
        if (byte(at + i) < 0x80 || byte(at + i) > 0xBF) {
            return 0;
        }
    }
    return length;
}

void appendCodePoint(std::string& out, u32 code)
{
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

constexpr u32 kReplacement = 0xFFFD;

/// Windows-1252 0x80..0x9F; the five bytes the code page leaves empty map to
/// the replacement character. 0xA0..0xFF are U+00A0..U+00FF.
constexpr u32 kCp1252High[32] = {
    0x20AC,       kReplacement, 0x201A, 0x0192, 0x201E, 0x2026,       0x2020, 0x2021,
    0x02C6,       0x2030,       0x0160, 0x2039, 0x0152, kReplacement, 0x017D, kReplacement,
    kReplacement, 0x2018,       0x2019, 0x201C, 0x201D, 0x2022,       0x2013, 0x2014,
    0x02DC,       0x2122,       0x0161, 0x203A, 0x0153, kReplacement, 0x017E, 0x0178,
};

} // namespace

bool isUtf8(std::string_view text)
{
    for (size_t at = 0; at < text.size();) {
        const size_t length = utf8SequenceAt(text, at);
        if (length == 0) {
            return false;
        }
        at += length;
    }
    return true;
}

std::string utf8FromFileBytes(std::string_view bytes)
{
    if (isUtf8(bytes)) {
        return std::string(bytes);
    }
    std::string out;
    out.reserve(bytes.size() + bytes.size() / 2);
    for (const char c : bytes) {
        const auto byte = static_cast<u8>(c);
        if (byte < 0x80) {
            out.push_back(c);
        } else if (byte < 0xA0) {
            appendCodePoint(out, kCp1252High[byte - 0x80]);
        } else {
            appendCodePoint(out, byte);
        }
    }
    return out;
}

std::string_view withoutUtf8ByteOrderMark(std::string_view bytes)
{
    constexpr std::string_view kMark = "\xEF\xBB\xBF";
    return startsWith(bytes, kMark) ? bytes.substr(kMark.size()) : bytes;
}

Result<std::string> windows1252FromUtf8(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    for (size_t at = 0; at < utf8.size();) {
        const size_t length = utf8SequenceAt(utf8, at);
        if (length == 0) {
            return Error(format("the text is not UTF-8: byte {} starts no character", at));
        }
        const auto lead = static_cast<u8>(utf8[at]);
        u32 code = length == 1 ? lead : lead & (0x7Fu >> length);
        for (size_t i = 1; i < length; ++i) {
            code = (code << 6) | (static_cast<u8>(utf8[at + i]) & 0x3Fu);
        }
        if (code < 0x80 || (code >= 0xA0 && code <= 0xFF)) {
            out.push_back(static_cast<char>(code));
        } else {
            const u32* const found = std::find(std::begin(kCp1252High), std::end(kCp1252High), code);
            if (code == kReplacement || found == std::end(kCp1252High)) {
                char name[16];
                std::snprintf(name, sizeof(name), "U+%04X", code);
                return Error(format("the character {} at byte {} has no Windows-1252 byte", name, at));
            }
            out.push_back(static_cast<char>(0x80 + (found - std::begin(kCp1252High))));
        }
        at += length;
    }
    return out;
}

std::string utf8Sanitized(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t at = 0; at < text.size();) {
        const size_t length = utf8SequenceAt(text, at);
        if (length == 0) {
            appendCodePoint(out, kReplacement);
            ++at;
            continue;
        }
        out.append(text.substr(at, length));
        at += length;
    }
    return out;
}

} // namespace th::str
