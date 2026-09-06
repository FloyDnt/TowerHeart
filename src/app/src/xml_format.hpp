#pragma once

#include <string>
#include <string_view>

namespace th::app {

/// Result of pretty printing one XML block for display. `wellFormed` is false
/// when the text could not be read as tags nested one inside another - a
/// mismatched or unterminated tag, an unclosed comment - in which case `text`
/// is the input unchanged: the viewer must show something, and inventing a
/// shape the bytes do not have would be worse than showing them raw.
struct FormattedXml
{
    std::string text;
    bool wellFormed = false;
};

/// Indents `xml` by nesting depth, one tag per line; an element whose only
/// child is text collapses onto that line ("<Data ...>Gold</Data>"). Display
/// only - it does not change what the bytes say, which is why the XML
/// document offers an "as stored" view alongside it.
[[nodiscard]] FormattedXml formatXml(std::string_view xml);

} // namespace th::app
