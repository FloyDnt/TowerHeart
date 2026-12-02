#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace th::str {

/// Replaces every "{}" in `pattern` with the next argument (streamed through
/// std::ostream). Good enough for logs and messages without a formatting
/// library.
template <typename... Args>
std::string format(std::string_view pattern, const Args&... args)
{
    std::vector<std::string> parts;
    parts.reserve(sizeof...(Args));
    (parts.push_back((std::ostringstream() << args).str()), ...);

    std::string out;
    out.reserve(pattern.size() + parts.size() * 8);
    size_t next = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '{' && i + 1 < pattern.size() && pattern[i + 1] == '}') {
            out += next < parts.size() ? parts[next] : std::string("{}");
            ++next;
            ++i;
        } else {
            out += pattern[i];
        }
    }
    return out;
}

[[nodiscard]] std::string toLower(std::string_view text);
[[nodiscard]] bool iequals(std::string_view a, std::string_view b);
[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix);
[[nodiscard]] bool startsWith(std::string_view text, std::string_view prefix);
[[nodiscard]] std::vector<std::string> split(std::string_view text, char separator);
[[nodiscard]] std::string trim(std::string_view text);

/// "1 234 567" style grouping for counters in the UI and the CLI.
[[nodiscard]] std::string groupDigits(u64 value);

/// Hex dump of at most `maxBytes` bytes: "52 50 4b 00".
[[nodiscard]] std::string hex(ByteSpan bytes, size_t maxBytes = 32);

/// Printable ASCII with '.' for everything else.
[[nodiscard]] std::string printable(ByteSpan bytes, size_t maxBytes = 32);

/// True when every byte is printable ASCII (space .. '~').
[[nodiscard]] bool isPrintableAscii(ByteSpan bytes);

/// True when `text` is well formed UTF-8: no stray continuation byte, no cut
/// sequence, no overlong form, no surrogate, nothing above U+10FFFF.
[[nodiscard]] bool isUtf8(std::string_view text);

/// The text of a string stored in a game file, as UTF-8. The editor wrote its
/// names, labels and Lua sources in Windows-1252 and the localisation tables
/// in UTF-8: bytes that are valid UTF-8 pass unchanged, any other string is
/// read as Windows-1252 whole (0x81, 0x8D, 0x8F, 0x90 and 0x9D have no
/// character there and become U+FFFD). Applying it twice changes nothing.
[[nodiscard]] std::string utf8FromFileBytes(std::string_view bytes);

/// `bytes` without the UTF-8 byte order mark (EF BB BF) in front, which a
/// text editor may write at the head of a source file and no stored source of
/// the game carries; bytes without one pass unchanged.
[[nodiscard]] std::string_view withoutUtf8ByteOrderMark(std::string_view bytes);

/// The Windows-1252 bytes of UTF-8 text: the way back of utf8FromFileBytes()
/// for the strings the editor wrote. ASCII and U+00A0..U+00FF stand for
/// themselves, the 27 characters of 0x80..0x9F take their byte. Text that is
/// not UTF-8, or a character the code page lacks (U+FFFD among them, which is
/// what the five empty bytes of the code page were read as), is an error
/// naming the character and where it stands.
[[nodiscard]] Result<std::string> windows1252FromUtf8(std::string_view utf8);

/// `text` with every byte that does not belong to a well formed UTF-8
/// sequence replaced by U+FFFD.
[[nodiscard]] std::string utf8Sanitized(std::string_view text);

} // namespace th::str
