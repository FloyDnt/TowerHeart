#pragma once

#include <th/core/types.hpp>

#include <array>

namespace th::image {

/// One 565 colour of a DXT block widened to eight bits a channel by repeating
/// the high bits, so 31 becomes 255: red, green, blue.
inline std::array<u8, 3> expand565(u16 colour)
{
    const u32 r5 = (colour >> 11) & 0x1fu;
    const u32 g6 = (colour >> 5) & 0x3fu;
    const u32 b5 = colour & 0x1fu;
    return {static_cast<u8>((r5 << 3) | (r5 >> 2)), static_cast<u8>((g6 << 2) | (g6 >> 4)),
            static_cast<u8>((b5 << 3) | (b5 >> 2))};
}

} // namespace th::image
