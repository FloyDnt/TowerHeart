#pragma once

#include <th/core/types.hpp>

#include <string>

namespace th::container {

/// Concrete file format detected from the first bytes of a file.
enum class FileKind
{
    Unknown,
    ResourcePack, // "RPK\0" header: .prp .psp .pvp .rpk .debug-vpk
    PackedPack,   // a pack through the console compressor: lightset1..6.dta, diffuse1.clr
    MapFile,      // "OMP\0" header: .omp
    BareList,     // a list without a file header: .env .spf
    BinkVideo,    // "BIK" header: .bik
    DdsTexture,   // "DDS " header
    RiffWave,     // "RIFF" + "WAVE"
    Mp3,          // ID3 tag or MPEG frame sync
    TrueTypeFont, // 00 01 00 00 / "true"
    LuaBytecode,  // "\x1bLua"
    Utf16Text,    // BOM ff fe (lang.ini)
    Text          // printable text (ini/txt)
};

[[nodiscard]] const char* fileKindName(FileKind kind);

/// Looks at the first bytes (at least 16, ideally 512) and decides. Pass the
/// real file size when `head` is only a prefix so list offsets can be checked.
[[nodiscard]] FileKind detectFileKind(ByteSpan head, u64 fileSize = 0);

} // namespace th::container
