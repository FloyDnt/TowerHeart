#pragma once

#include <th/container/pack.hpp>
#include <th/core/types.hpp>

#include <string>

namespace th::app {

/// One editor XML block of a pack: top item 28 (the XML the pack's editor
/// tables were built from) or, only in System.psp, one of the extra text
/// items 82 (quests), 83 (tower messages), 84/85 (tutorial, mouse/gamepad),
/// 90 (credits). Free of Qt, so the XML document and the tests read it the
/// same way.
struct XmlBlock
{
    u32 item = 0;
    bool present = false; // false when the pack carries no such item at all
    std::string path;     // field 10: the source path on the editor's machine
    i32 declaredSize = 0; // field 11
    std::string text;     // field 12, as stored - the trailing NUL included
};

/// Reads item `item` of `pack`'s top list. 74 of the 192 packs carry item 28
/// as an empty list rather than the {10 path, 11 size, 12 text} shape above -
/// the resourcepack template with nothing written into it - which comes back
/// `present` but otherwise default rather than as a failure; an item the pack
/// does not carry at all comes back with `present` false.
[[nodiscard]] XmlBlock readXmlBlock(const container::Pack& pack, u32 item);

} // namespace th::app
