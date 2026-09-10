#include "key_layout.hpp"

namespace th::app {

int latinKeyForVirtualKey(unsigned int virtualKey)
{
    // VK_0..VK_9 and VK_A..VK_Z are the ASCII codes of the caps themselves
    if ((virtualKey >= '0' && virtualKey <= '9') || (virtualKey >= 'A' && virtualKey <= 'Z')) {
        return static_cast<int>(virtualKey);
    }
    // the OEM caps, each as it reads unshifted on a Latin layout
    switch (virtualKey) {
    case 0xba: return ';';  // VK_OEM_1
    case 0xbb: return '=';  // VK_OEM_PLUS
    case 0xbc: return ',';  // VK_OEM_COMMA
    case 0xbd: return '-';  // VK_OEM_MINUS
    case 0xbe: return '.';  // VK_OEM_PERIOD
    case 0xbf: return '/';  // VK_OEM_2
    case 0xc0: return '`';  // VK_OEM_3
    case 0xdb: return '[';  // VK_OEM_4
    case 0xdc: return '\\'; // VK_OEM_5
    case 0xdd: return ']';  // VK_OEM_6
    case 0xde: return '\''; // VK_OEM_7
    default: return 0;
    }
}

} // namespace th::app
