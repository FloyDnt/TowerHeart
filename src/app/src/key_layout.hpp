#pragma once

namespace th::app {

/// The key code the cap of a Windows virtual key stands for: the letters, the
/// digits and the punctuation caps of a Latin layout, which is what a shortcut
/// spells. 0 for a virtual key that is none of them.
///
/// A non-Latin layout hands Qt the letter the key types, not the one printed on
/// the cap, so a letter QKeySequence never matches, QKeyEvent::matches never
/// recognises Ctrl+A and a movement key reads as some other codepoint; the
/// native virtual key is the cap itself. Every code this returns is ASCII, and
/// the Qt key of a letter, a digit or an ASCII punctuation mark is that same
/// ASCII code (Qt::Key_A == 'A'), so the table states it without Qt and the
/// viewport, the event filter and the tests read the one table.
[[nodiscard]] int latinKeyForVirtualKey(unsigned int virtualKey);

} // namespace th::app
