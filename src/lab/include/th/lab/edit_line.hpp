#pragma once

#include <string_view>

namespace th::lab {

/// The words of an edit line (parseEditRequest()), read from the front: a
/// word runs to the first space outside a quoted name, from a double or a
/// single quote to the next of the same, so a walk step #"SlaveCamp -
/// Halfling" stays one word; the spaces in front of a word are skipped, and
/// the one space behind it is taken with it, so what is left after the last
/// word read is the value of the line as typed.
class EditLineReader
{
public:
    explicit EditLineReader(std::string_view line) : m_rest(line) {}

    /// The next word; empty at the end of the line.
    [[nodiscard]] std::string_view word();

    /// What follows the last word read and the one space behind it.
    [[nodiscard]] std::string_view rest() const { return m_rest; }

private:
    std::string_view m_rest;
};

} // namespace th::lab
