#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/render/camera.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>
#include <th/render/thumbnail.hpp>

#include <cctype>
#include <cstring>
#include <string_view>
#include <system_error>
#include <utility>

namespace th::render {

namespace {

/// Multisample count of a thumbnail. The model is opaque and the clear is
/// transparent, so the resolve weighs colour and alpha by the same coverage
/// and the edge pixels come out premultiplied.
constexpr int kThumbnailSamples = 4;

/// Characters of the readable prefix; everything else becomes '_'.
[[nodiscard]] bool plainChar(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '-' || c == '.';
}

/// 64 bit FNV-1a over the key. A hash is enough to name a cache file: a
/// collision would show one model in place of another, never corrupt anything,
/// and 64 bits are far past the tens of thousands of assets of an installation.
[[nodiscard]] u64 hashKey(std::string_view text)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (const char c : text) {
        hash ^= static_cast<u64>(static_cast<unsigned char>(c));
        hash *= 0x100000001b3ull;
    }
    return hash;
}

constexpr size_t kTgaHeaderSize = 18;

/// The image id of a stored thumbnail, right after the header: four letters
/// and the version, little endian.
constexpr char kThumbnailMagic[4] = {'T', 'H', 'T', 'N'};
constexpr size_t kTgaIdSize = sizeof(kThumbnailMagic) + 4;

/// Is `bytes` a TGA whose image id names kThumbnailVersion?
[[nodiscard]] bool ofThisVersion(const Bytes& bytes)
{
    if (bytes.size() < kTgaHeaderSize + kTgaIdSize || bytes[0] != kTgaIdSize ||
        std::memcmp(bytes.data() + kTgaHeaderSize, kThumbnailMagic, sizeof(kThumbnailMagic)) != 0) {
        return false;
    }
    const u8* v = bytes.data() + kTgaHeaderSize + sizeof(kThumbnailMagic);
    const u32 version = static_cast<u32>(v[0]) | static_cast<u32>(v[1]) << 8 | static_cast<u32>(v[2]) << 16 |
                        static_cast<u32>(v[3]) << 24;
    return version == kThumbnailVersion;
}

/// Removes a file of another version or a broken one at the name of a
/// thumbnail; a file that is not there is no error.
void removeStale(const std::filesystem::path& path)
{
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

} // namespace

std::string thumbnailFileName(const AssetRef& ref)
{
    const std::string key = ref.toString();
    // the prefix is taken from the key as well, never from the display name:
    // two references to the same asset then always name the same file
    const std::string readable = ref.chunk.empty() ? file::toUtf8(ref.file.stem()) : ref.chunk;
    std::string prefix;
    for (const char c : readable) {
        if (prefix.size() >= 24) {
            break;
        }
        prefix.push_back(plainChar(c) ? c : '_');
    }
    if (prefix.empty()) {
        prefix = "asset";
    }
    char hash[17] = {};
    const u64 value = hashKey(key);
    for (int i = 0; i < 16; ++i) {
        hash[15 - i] = "0123456789abcdef"[(value >> (i * 4)) & 0xf];
    }
    return prefix + "_" + hash + ".tga";
}

Result<Bytes> renderModelThumbnail(Renderer& renderer, const container::Pack& pack, const std::string& chunk,
                                   const geometry::PackSource* source, u32 size)
{
    if (size == 0) {
        return Error("a thumbnail needs a size");
    }
    Result<ModelScene> built = loadModelScene(pack, chunk, source);
    if (!built) {
        return built.error();
    }

    Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f); // see the header: the tile is composited by the caller
    if (Status status = uploadModelScene(*built, scene); !status) {
        return status.error();
    }

    Camera camera;
    camera.frame(built->boundsMin, built->boundsMax);
    return renderer.renderToImage(scene, camera, size, size, kThumbnailSamples);
}

ThumbnailStore::ThumbnailStore(std::filesystem::path directory) : m_directory(std::move(directory)) {}

std::filesystem::path ThumbnailStore::fileOf(const AssetRef& ref) const
{
    return m_directory / file::fromUtf8(thumbnailFileName(ref));
}

Result<Bytes> ThumbnailStore::load(Renderer& renderer, const AssetRef& ref, const container::Pack& pack,
                                   const geometry::PackSource* source, u32 size, bool* fromDisk)
{
    Result<Bytes> stored = read(ref, size);
    if (fromDisk != nullptr) {
        *fromDisk = static_cast<bool>(stored);
    }
    if (stored) {
        return stored;
    }
    removeStale(fileOf(ref)); // even when nothing can be drawn in its place
    Result<Bytes> pixels = renderModelThumbnail(renderer, pack, ref.chunk, source, size);
    if (!pixels) {
        return pixels;
    }
    if (Status status = write(ref, size, *pixels); !status) {
        return status.error();
    }
    return pixels;
}

Result<Bytes> ThumbnailStore::read(const AssetRef& ref, u32 size) const
{
    const std::filesystem::path path = fileOf(ref);
    Result<Bytes> stored = file::readAll(path);
    if (!stored) {
        return stored.error();
    }
    const Bytes& bytes = *stored;
    if (!ofThisVersion(bytes)) {
        return Error("not a thumbnail of this version: " + file::toUtf8(path));
    }
    const size_t pixels = static_cast<size_t>(size) * size;
    if (bytes.size() != kTgaHeaderSize + kTgaIdSize + pixels * 4 || bytes[2] != 2 || bytes[16] != 32 ||
        bytes[17] != 0x28) {
        return Error("not a thumbnail of this size: " + file::toUtf8(path));
    }
    const u32 width = static_cast<u32>(bytes[12]) | static_cast<u32>(bytes[13]) << 8;
    const u32 height = static_cast<u32>(bytes[14]) | static_cast<u32>(bytes[15]) << 8;
    if (width != size || height != size) {
        return Error("not a thumbnail of this size: " + file::toUtf8(path));
    }
    Bytes rgba(pixels * 4);
    for (size_t i = 0; i < pixels; ++i) {
        const u8* bgra = bytes.data() + kTgaHeaderSize + kTgaIdSize + i * 4;
        rgba[i * 4] = bgra[2];
        rgba[i * 4 + 1] = bgra[1];
        rgba[i * 4 + 2] = bgra[0];
        rgba[i * 4 + 3] = bgra[3];
    }
    return rgba;
}

Status ThumbnailStore::write(const AssetRef& ref, u32 size, const Bytes& rgba) const
{
    const size_t pixels = static_cast<size_t>(size) * size;
    if (rgba.size() != pixels * 4) {
        return Error("thumbnail pixels do not match the size");
    }
    std::error_code ec;
    std::filesystem::create_directories(m_directory, ec);
    if (ec) {
        return Error("cannot create " + file::toUtf8(m_directory) + ": " + ec.message());
    }

    // uncompressed 32 bit TGA, first row on top, the version in its image id
    ByteWriter w;
    w.u8v(static_cast<u8>(kTgaIdSize));
    w.u8v(0);
    w.u8v(2); // uncompressed true colour
    for (u32 i = 0; i < 5; ++i) {
        w.u8v(0);
    }
    w.u16v(0);
    w.u16v(0);
    w.u16v(static_cast<u16>(size));
    w.u16v(static_cast<u16>(size));
    w.u8v(32);
    w.u8v(0x28); // eight alpha bits, first row on top
    w.bytes(kThumbnailMagic, sizeof(kThumbnailMagic));
    w.u32v(kThumbnailVersion);
    for (size_t i = 0; i < pixels; ++i) {
        w.u8v(rgba[i * 4 + 2]);
        w.u8v(rgba[i * 4 + 1]);
        w.u8v(rgba[i * 4]);
        w.u8v(rgba[i * 4 + 3]);
    }
    return file::writeAll(fileOf(ref), w.buffer());
}

} // namespace th::render
