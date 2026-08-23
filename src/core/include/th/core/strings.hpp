#pragma once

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

} // namespace th::str
