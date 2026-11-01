#include "cell_text.hpp"

namespace th::app {

namespace {

/// A backslash a typed cell reads as the start of an escape: one in front of
/// n, r or another backslash.
bool startsEscape(std::string_view text, size_t at)
{
    const char next = at + 1 < text.size() ? text[at + 1] : '\0';
    return text[at] == '\\' && (next == 'n' || next == 'r' || next == '\\');
}

} // namespace

std::string shownCellText(std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        const char next = i + 1 < value.size() ? value[i + 1] : '\0';
        if (value[i] == '\n') {
            out += "\\n";
        } else if (value[i] == '\r') {
            out += "\\r";
        } else if (startsEscape(value, i) || (value[i] == '\\' && (next == '\n' || next == '\r'))) {
            // a backslash the editor would read as an escape is doubled; a
            // path keeps its other backslashes as they are
            out += "\\\\";
        } else {
            out += value[i];
        }
    }
    return out;
}

std::string typedCellText(std::string_view shown)
{
    std::string out;
    out.reserve(shown.size());
    for (size_t i = 0; i < shown.size(); ++i) {
        if (startsEscape(shown, i)) {
            const char next = shown[i + 1];
            out += next == 'n' ? '\n' : next == 'r' ? '\r' : next;
            ++i;
        } else {
            out += shown[i];
        }
    }
    return out;
}

} // namespace th::app
