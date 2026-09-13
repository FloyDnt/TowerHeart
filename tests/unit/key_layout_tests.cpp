// The cap a Windows virtual key stands for, which is what a shortcut spells on
// a keyboard layout whose letters are not Latin. The viewport reads this table
// for its movement keys and the event filter of the application reads it for
// the shortcuts of the menus and the panels, so what a key means is pinned once
// here; the part that needs a window is a scenario of the application.

#include "key_layout.hpp"

#include <catch2/catch_test_macros.hpp>

using th::app::latinKeyForVirtualKey;

TEST_CASE("a virtual key stands for the cap a shortcut spells", "[app][keys]")
{
    // the movement keys of the viewport: what a Cyrillic layout hid
    CHECK(latinKeyForVirtualKey(0x57) == 'W');
    CHECK(latinKeyForVirtualKey(0x41) == 'A');
    CHECK(latinKeyForVirtualKey(0x53) == 'S');
    CHECK(latinKeyForVirtualKey(0x44) == 'D');
    CHECK(latinKeyForVirtualKey(0x51) == 'Q');
    CHECK(latinKeyForVirtualKey(0x45) == 'E');
    // Frame scene, and the camera presets on the digits
    CHECK(latinKeyForVirtualKey(0x46) == 'F');
    CHECK(latinKeyForVirtualKey(0x31) == '1');
    CHECK(latinKeyForVirtualKey(0x33) == '3');
    CHECK(latinKeyForVirtualKey(0x37) == '7');
    // the punctuation caps, each as it reads unshifted
    CHECK(latinKeyForVirtualKey(0xbb) == '=');
    CHECK(latinKeyForVirtualKey(0xbd) == '-');
    CHECK(latinKeyForVirtualKey(0xbf) == '/');
    CHECK(latinKeyForVirtualKey(0xdb) == '[');
    CHECK(latinKeyForVirtualKey(0xdd) == ']');

    // a key that spells no shortcut of its own is left to Qt: the modifiers,
    // the function keys and the keypad do not depend on the layout at all
    CHECK(latinKeyForVirtualKey(0x00) == 0);
    CHECK(latinKeyForVirtualKey(0x08) == 0); // VK_BACK
    CHECK(latinKeyForVirtualKey(0x10) == 0); // VK_SHIFT
    CHECK(latinKeyForVirtualKey(0x11) == 0); // VK_CONTROL
    CHECK(latinKeyForVirtualKey(0x1b) == 0); // VK_ESCAPE
    CHECK(latinKeyForVirtualKey(0x20) == 0); // VK_SPACE
    CHECK(latinKeyForVirtualKey(0x25) == 0); // VK_LEFT
    CHECK(latinKeyForVirtualKey(0x5b) == 0); // VK_LWIN, right past VK_Z
    CHECK(latinKeyForVirtualKey(0x61) == 0); // VK_NUMPAD1
    CHECK(latinKeyForVirtualKey(0x74) == 0); // VK_F5, the Fly switch
    CHECK(latinKeyForVirtualKey(0xff) == 0);
}

TEST_CASE("the caps of a layout are the letters, the digits and the marks", "[app][keys]")
{
    // the key codes of Qt are the ASCII codes of these caps (Qt::Key_A == 'A'),
    // which is what lets the table be stated without Qt: the answer for a
    // letter or a digit is the virtual key itself, and printable ASCII for the
    // eleven marks
    int caps = 0;
    for (unsigned int vk = 0; vk <= 0xff; ++vk) {
        const int cap = latinKeyForVirtualKey(vk);
        if (cap == 0) {
            continue;
        }
        ++caps;
        CHECK(cap > 0x20);
        CHECK(cap < 0x7f);
        const bool letterOrDigit = (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z');
        CHECK(letterOrDigit == (cap == static_cast<int>(vk)));
    }
    CHECK(caps == 26 + 10 + 11);
}
