#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/strings.hpp>

#include <cstring>

namespace th::container {

namespace {

bool startsWith(ByteSpan head, const char* magic, size_t length)
{
    return head.size() >= length && std::memcmp(head.data(), magic, length) == 0;
}

} // namespace

const char* fileKindName(FileKind kind)
{
    switch (kind) {
    case FileKind::Unknown: return "unknown";
    case FileKind::ResourcePack: return "resource pack";
    case FileKind::PackedPack: return "packed resource pack";
    case FileKind::MapFile: return "map";
    case FileKind::BareList: return "list";
    case FileKind::BinkVideo: return "Bink video";
    case FileKind::DdsTexture: return "DDS texture";
    case FileKind::RiffWave: return "WAV audio";
    case FileKind::Mp3: return "MP3 audio";
    case FileKind::TrueTypeFont: return "TrueType font";
    case FileKind::LuaBytecode: return "Lua bytecode";
    case FileKind::Utf16Text: return "UTF-16 text";
    case FileKind::Text: return "text";
    }
    return "?";
}

FileKind detectFileKind(ByteSpan head, u64 fileSize)
{
    if (head.size() < 4) {
        return FileKind::Unknown;
    }
    if (fileSize < head.size()) {
        fileSize = head.size();
    }
    if (startsWith(head, "RPK\0", 4)) {
        return FileKind::ResourcePack;
    }
    if (isPackedPack(head)) {
        return FileKind::PackedPack;
    }
    if (startsWith(head, "OMP\0", 4)) {
        return FileKind::MapFile;
    }
    if (startsWith(head, "BIK", 3)) {
        return FileKind::BinkVideo;
    }
    if (startsWith(head, "DDS ", 4)) {
        return FileKind::DdsTexture;
    }
    if (startsWith(head, "RIFF", 4) && head.size() >= 12 && std::memcmp(head.data() + 8, "WAVE", 4) == 0) {
        return FileKind::RiffWave;
    }
    if (startsWith(head, "ID3", 3) || (head[0] == 0xFF && (head[1] & 0xE0) == 0xE0)) {
        return FileKind::Mp3;
    }
    if (startsWith(head, "\x1bLua", 4)) {
        return FileKind::LuaBytecode;
    }
    if (startsWith(head, "\x00\x01\x00\x00", 4) || startsWith(head, "true", 4)) {
        return FileKind::TrueTypeFont;
    }
    if (head[0] == 0xFF && head[1] == 0xFE) {
        return FileKind::Utf16Text;
    }
    // a file that is nothing but a list (.env, .spf)
    if (std::optional<List> list = parseList(head, Span{0, fileSize}); list && !list->empty()) {
        return FileKind::BareList;
    }
    if (str::isPrintableAscii(head.subspan(0, std::min<size_t>(head.size(), 64)))) {
        return FileKind::Text;
    }
    return FileKind::Unknown;
}

} // namespace th::container
