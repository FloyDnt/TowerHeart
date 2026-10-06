// The LZX decoder and the packed packs over it. The synthetic cases write LZX
// streams bit by bit: an uncompressed block, a verbatim block with its three
// trees sent through pretrees and one match, and the call translation. The
// [game] cases read the loose files in the root of the installation the
// catalog files as unknown: seven console packs through the compressor, five
// small PC packs and six mangled copies of the console particle map.

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/lzx.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Bits into 16 bit little endian words, each filled from its top bit: the
/// order the decoder reads them in.
class BitWriter
{
public:
    void put(u32 value, u32 count)
    {
        for (u32 i = count; i-- > 0;) {
            m_word = (m_word << 1) | ((value >> i) & 1u);
            if (++m_bits == 16) {
                flush();
            }
        }
    }

    /// Zero bits up to the end of the current word.
    void pad()
    {
        while (m_bits != 0) {
            put(0, 1);
        }
    }

    void raw(const Bytes& bytes) { m_out.insert(m_out.end(), bytes.begin(), bytes.end()); }

    [[nodiscard]] Bytes finish()
    {
        pad();
        return m_out;
    }

private:
    void flush()
    {
        m_out.push_back(static_cast<u8>(m_word & 0xFF));
        m_out.push_back(static_cast<u8>(m_word >> 8));
        m_word = 0;
        m_bits = 0;
    }

    Bytes m_out;
    u32 m_word = 0;
    u32 m_bits = 0;
};

Bytes le32(u32 value)
{
    return {static_cast<u8>(value), static_cast<u8>(value >> 8), static_cast<u8>(value >> 16),
            static_cast<u8>(value >> 24)};
}

/// One uncompressed block: the header ends four bits into a word, so four
/// bits of padding come before the three repeated offsets and the bytes.
Bytes uncompressedStream(const Bytes& data, bool translate, u32 translationSize)
{
    BitWriter bits;
    bits.put(translate ? 1u : 0u, 1);
    if (translate) {
        bits.put(translationSize, 32);
    }
    bits.put(3, 3);
    bits.put(static_cast<u32>(data.size()), 24);
    bits.pad();
    for (u32 i = 0; i < 3; ++i) {
        bits.raw(le32(1));
    }
    Bytes body = data;
    if (body.size() % 2 != 0) {
        body.push_back(0);
    }
    bits.raw(body);
    return bits.finish();
}

/// A pretree in which symbols 13, 17 and 18 have two bit codes 00, 01 and 10:
/// enough to send lengths of 4 and runs of zeros.
void sendPretree(BitWriter& bits)
{
    for (u32 symbol = 0; symbol < 20; ++symbol) {
        bits.put(symbol == 13 || symbol == 17 || symbol == 18 ? 2u : 0u, 4);
    }
}

void zeros(BitWriter& bits, u32 count)
{
    while (count >= 20) {
        const u32 run = std::min<u32>(count, 51);
        bits.put(2, 2); // symbol 18: 20 to 51 zeros
        bits.put(run - 20, 5);
        count -= run;
    }
    if (count >= 4) {
        bits.put(1, 2); // symbol 17: 4 to 19 zeros
        bits.put(count - 4, 4);
        count = 0;
    }
    REQUIRE(count == 0);
}

void fours(BitWriter& bits, u32 count)
{
    for (u32 i = 0; i < count; ++i) {
        bits.put(0, 2); // symbol 13: a length of 4 down from 0, modulo 17
    }
}

} // namespace

TEST_CASE("an uncompressed LZX block hands its bytes back", "[container]")
{
    const Bytes data{'R', 'P', 'K', 0, 6};
    const Bytes stream = uncompressedStream(data, false, 0);
    Result<Bytes> out = container::lzxDecode(stream, data.size(), 17);
    REQUIRE(out);
    CHECK(*out == data);

    // a window the format does not have, and a stream that stops short
    CHECK_FALSE(container::lzxDecode(stream, data.size(), 14).ok());
    CHECK_FALSE(container::lzxDecode(ByteSpan(stream.data(), 6), data.size(), 17).ok());
}

TEST_CASE("a verbatim LZX block decodes its literals and a match", "[container]")
{
    // main tree: the literals A to H and the match element 280 (slot 3, the
    // offset 1, the shortest length 2) four bits each, everything else unused
    BitWriter bits;
    bits.put(0, 1);  // no call translation
    bits.put(1, 3);  // verbatim block
    bits.put(5, 24); // of five bytes
    sendPretree(bits);
    zeros(bits, 65);
    fours(bits, 8);
    zeros(bits, 256 - 73);
    sendPretree(bits);
    zeros(bits, 24);
    fours(bits, 1);
    zeros(bits, 528 - 281);
    sendPretree(bits);
    zeros(bits, 249);
    // the codes in the order of their symbols: A 0000 ... H 0111, 280 1000
    bits.put(0b0000, 4); // A
    bits.put(0b0001, 4); // B
    bits.put(0b1000, 4); // the match: B once more, twice
    bits.put(0b0010, 4); // C
    const Bytes stream = bits.finish();

    Result<Bytes> out = container::lzxDecode(stream, 5, 17);
    REQUIRE(out);
    CHECK(std::string(out->begin(), out->end()) == "ABBBC");
}

TEST_CASE("the call translation of an LZX stream is undone", "[container]")
{
    // an E8 byte at 3 with the absolute target 15 becomes the displacement 12,
    // one at 8 with -2 becomes -2 + 100; nothing within the last ten bytes moves
    Bytes data{0x90, 0x90, 0x90, 0xE8, 15,   0,    0,    0,    0xE8, 0xFE, 0xFF, 0xFF, 0xFF, 0x90,
               0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xE8, 1,    0,    0,    0};
    const Bytes stream = uncompressedStream(data, true, 100);
    Result<Bytes> out = container::lzxDecode(stream, data.size(), 17);
    REQUIRE(out);
    Bytes expected = data;
    expected[4] = 12;
    expected[9] = 98;
    expected[10] = 0;
    expected[11] = 0;
    expected[12] = 0;
    CHECK(*out == expected);
}

TEST_CASE("a packed pack is told by the magic after its size word", "[container]")
{
    Bytes head(64, 0);
    head[0] = 0x7D;
    head[1] = 0x1D;
    head[4] = 0x0F;
    head[5] = 0xF5;
    head[6] = 0x12;
    head[7] = 0xEE;
    CHECK(container::isPackedPack(head));
    CHECK(container::detectFileKind(head, 4096) == container::FileKind::PackedPack);
    head[7] = 0xED;
    CHECK_FALSE(container::isPackedPack(head));
    CHECK_FALSE(container::unpackPack(head).ok());
}

TEST_CASE("the seven packed files of the root are packs of the console build", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    struct Expected
    {
        const char* file;
        const char* title;
        u32 packId;
        u32 unpacked;
        u32 blockSize;
    };
    const std::array<Expected, 7> files{{
        {"lightset1.dta", "TutorialMessages", 137, 7549, 2048},
        {"lightset2.dta", "CS_gates", 309, 2009, 1024},
        {"lightset3.dta", "CS PaladinBoss", 311, 65629, 13312},
        {"lightset4.dta", "Env Paladin - Temple", 94, 27765, 6144},
        {"lightset5.dta", "SFX Quarry", 55, 34276, 7168},
        {"lightset6.dta", "State Invisible WP", 92, 54122, 11264},
        {"diffuse1.clr", "Tower Objects - Interface", 4, 16381, 4096},
    }};
    for (const Expected& expected : files) {
        INFO(expected.file);
        Result<Bytes> data = file::readAll(root / expected.file);
        REQUIRE(data);
        CHECK(container::detectFileKind(*data, data->size()) == container::FileKind::PackedPack);
        Result<container::PackedPackHeader> header = container::readPackedPackHeader(*data);
        REQUIRE(header);
        CHECK(header->version == 0x0100);
        CHECK(header->windowSize == 0x20000);
        CHECK(header->partitionSize == 0x80000);
        CHECK(header->unpackedSize == expected.unpacked);
        CHECK(header->blockSize == expected.blockSize);

        // the pack opens as the pack inside: a PC header and list framing,
        // the tail of a pack, and the values in the lists big endian
        Result<container::Pack> pack = container::Pack::open(root / expected.file);
        REQUIRE(pack);
        CHECK(pack->bytes().size() == expected.unpacked + 16);
        CHECK(pack->header().title == expected.title);
        CHECK(pack->header().packId == expected.packId);
        CHECK(pack->header().payloadSize == expected.unpacked - 176);
        const container::Entry* marker = pack->topList().find(container::kConsoleMarkerItem);
        REQUIRE(marker != nullptr);
        CHECK(marker->size() == 1);
        CHECK(pack->bytes()[marker->offset()] == 1);
        const container::Entry* id = pack->topList().find(container::packItem::kPackId);
        REQUIRE(id != nullptr);
        const u64 at = id->offset();
        const ByteSpan bytes = pack->bytes();
        const u32 bigEndian = (static_cast<u32>(bytes[at]) << 24) | (static_cast<u32>(bytes[at + 1]) << 16) |
                              (static_cast<u32>(bytes[at + 2]) << 8) | static_cast<u32>(bytes[at + 3]);
        CHECK(bigEndian == expected.packId);
    }
}

TEST_CASE("the other five colour files of the root are small PC packs of an older build", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    struct Expected
    {
        const char* file;
        const char* title;
        u32 packId;
        const char* library; // item 21: the library the pack was built from
        const char* shipped; // the pack of the installation under that id
    };
    const std::array<Expected, 5> files{{
        {"diffuse2.clr", "Waterfall", 107, "Terrain\\Waterfall.clb", "Waterfall.prp"},
        {"diffuse3.clr", "Wizard _SFX_CS", 165, "SoundTest\\SFX_WizardCS.clb", "Wizard _SFX_CS.prp"},
        {"diffuse4.clr", "Tower_Bedscene", 312, "SoundTest\\SFX_Bedroom.clb", "CS Bedroom.prp"},
        {"diffuse5.clr", "Dwarf_RoyalHallsSFX", 164, "SoundTest\\SFX_RoyalHallsCS.clb", "Dwarf_RoyalHallsSFX.prp"},
        {"diffuse6.clr", "Wizard _SFX_CS", 165, "SoundTest\\SFX_WizardCS.clb", "Wizard _SFX_CS.prp"},
    }};
    for (const Expected& expected : files) {
        INFO(expected.file);
        Result<container::Pack> pack = container::Pack::open(root / expected.file);
        REQUIRE(pack);
        CHECK(pack->header().title == expected.title);
        CHECK(pack->header().packId == expected.packId);
        CHECK_FALSE(pack->topList().has(container::kConsoleMarkerItem));
        CHECK(pack->bytes().size() == pack->header().payloadSize + 192);

        // item 21: one path, the library whose stem is the namespace of the
        // records the shipped pack of the same id holds
        const container::Entry* item = pack->topList().find(21);
        REQUIRE(item != nullptr);
        const ByteSpan bytes = pack->bytes();
        REQUIRE(container::readI32(bytes, *item) == 1);
        const container::Entry path{0, Span{item->offset() + 4, item->data.end}};
        const std::string library = container::readLengthString(bytes, path);
        CHECK(library == expected.library);
        std::string stem = library.substr(library.rfind('\\') + 1);
        stem = stem.substr(0, stem.rfind('.'));
        std::transform(stem.begin(), stem.end(), stem.begin(),
                       [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });

        Result<container::Pack> shipped = container::Pack::open(root / "Resources" / expected.shipped);
        REQUIRE(shipped);
        CHECK(shipped->header().packId == expected.packId);
        const std::vector<container::AssetRecord> records = shipped->assetRecords();
        REQUIRE_FALSE(records.empty());
        CHECK(str::startsWith(records.front().chunk, "[" + stem + "]"));
        // the stub is far smaller: no record of its own in the main list
        CHECK(pack->assetRecords().empty());
        CHECK(pack->bytes().size() * 100 < shipped->bytes().size());
    }

    Result<Bytes> three = file::readAll(root / "diffuse3.clr");
    Result<Bytes> six = file::readAll(root / "diffuse6.clr");
    REQUIRE(three);
    REQUIRE(six);
    CHECK(*three == *six);
}

TEST_CASE("the texture set maps are the console particle map with its zero bytes spaced out", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // item 87 of the system pack: {10 size, 11 the table behind the magic CPTX}
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const ByteSpan bytes = system->bytes();
    const container::Entry* item = system->topList().find(87);
    REQUIRE(item != nullptr);
    const std::optional<container::List> wrapper = container::parseList(bytes, *item);
    REQUIRE(wrapper);
    const container::Entry* table = wrapper->find(11);
    REQUIRE(table != nullptr);
    Bytes spaced(bytes.begin() + static_cast<std::ptrdiff_t>(table->offset()),
                 bytes.begin() + static_cast<std::ptrdiff_t>(table->data.end));
    REQUIRE(spaced.size() == 1413);
    for (u8& byte : spaced) {
        byte = byte == 0 ? u8{0x20} : byte;
    }

    for (int number = 1; number <= 6; ++number) {
        const std::string name = "textureset" + std::to_string(number) + ".map";
        INFO(name);
        Result<Bytes> data = file::readAll(root / name);
        REQUIRE(data);
        CHECK(std::find(data->begin(), data->end(), u8{0}) == data->end());
        // past its mangled magic, the table runs through the file in order with
        // short runs of keyboard noise between its bytes
        size_t at = 0;
        size_t matched = 0;
        for (size_t i = 8; i < spaced.size(); ++i) {
            while (at < data->size() && (*data)[at] != spaced[i]) {
                ++at;
            }
            if (at == data->size()) {
                break;
            }
            ++at;
            ++matched;
        }
        CHECK(matched == spaced.size() - 8);
        CHECK(data->size() > spaced.size() + 30);
        CHECK(data->size() < spaced.size() + 70);
    }
}
