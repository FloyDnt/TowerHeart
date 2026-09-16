// Lua byte code a resource pack keeps outside the lists the catalog walks:
// where it lies, the key that reaches it and the completeness of the answer.
// The synthetic case builds a pack with such a branch; the [game] cases hold
// the walk against the installation, where one pack of 192 carries one.

#include "lua_oracle.hpp"
#include "mini_pack.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace th;
using namespace th::project;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

Bytes compile(std::string_view source)
{
    Result<Bytes> chunk = oracle::compileLua50(source);
    REQUIRE(chunk);
    return std::move(*chunk);
}

/// A script block of the game: {21 source lines, 22 size, 23 byte code}.
Bytes scriptBlock(const std::vector<std::string>& lines, const Bytes& code)
{
    ByteWriter source;
    source.i32v(static_cast<i32>(lines.size()));
    for (const std::string& line : lines) {
        source.lengthString(line);
    }
    ByteWriter size;
    size.u32v(static_cast<u32>(code.size()));
    return ListBuilder()
        .add(21, ByteSpan(source.buffer()))
        .add(22, ByteSpan(size.buffer()))
        .add(23, ByteSpan(code))
        .build();
}

Bytes recordOf(const std::array<u8, 4>& flag, const ListBuilder& fields)
{
    ByteWriter out;
    for (const u8 byte : flag) {
        out.u8v(byte);
    }
    out.bytes(ByteSpan(fields.build()));
    return out.take();
}

/// A pack whose top list carries, beside the main asset list, a branch of the
/// shape the campaign item of the system pack has: item 70 -> 92 -> 1 -> one
/// record holding two script blocks.
Bytes packWithScriptBranch(const Bytes& first, const Bytes& second)
{
    ListBuilder fields;
    fields.add(2, "Banner 02 R 01");
    fields.add(42, ByteSpan(first));
    fields.add(43, ByteSpan(second));

    ListBuilder records;
    records.add(0, ByteSpan(recordOf({191, 0, 70, 0}, fields)));

    ByteWriter count;
    count.i32v(1);
    const Bytes branch =
        ListBuilder().addList(92, ListBuilder().add(10, ByteSpan(count.buffer())).addList(1, records)).build();

    ListBuilder top;
    top.addList(container::packItem::kRecords, ListBuilder().addList(1, ListBuilder()));
    top.add(70, ByteSpan(branch));

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(7);
    w.u16v(70);
    w.u32v(0);
    w.u32v(0);
    w.fixedString("System", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

} // namespace

TEST_CASE("a record outside the asset list is found by the field path that reaches it", "[script][project]")
{
    const std::vector<std::string> boughtSource{"Print(\"bought\")"};
    const std::vector<std::string> shownSource{"Print(\"shown\")", "Print(\"twice\")"};
    const Bytes bought = compile("Print(\"bought\")\n");
    const Bytes shown = compile("Print(\"shown\")\nPrint(\"twice\")\n");
    const Bytes bytes = packWithScriptBranch(scriptBlock(boughtSource, bought), scriptBlock(shownSource, shown));

    const Result<container::Pack> pack = container::Pack::fromMemory(bytes);
    REQUIRE(pack);

    const std::vector<PackScriptRecord> records = packScriptRecords(*pack);
    REQUIRE(records.size() == 1);
    CHECK(records[0].path == "70/92/1/0");
    CHECK(records[0].name == "Banner 02 R 01");
    CHECK(records[0].chunks == 2);
    CHECK(records[0].flag == std::array<u8, 4>{191, 0, 70, 0});

    // the key of such a record and the way back from it
    const std::string key = scriptChunkKey(records[0].path);
    CHECK(key == "script:70/92/1/0");
    CHECK(scriptChunkPath(key) == "70/92/1/0");
    CHECK(scriptChunkPath("[4884]0").empty());

    const Span span = packSpanAt(*pack, records[0].path);
    CHECK(span.offset == records[0].span.offset);
    CHECK(span.size() == records[0].span.size());
    CHECK(packSpanAt(*pack, "70/92/1/1").empty());
    CHECK(packSpanAt(*pack, "nonsense").empty());

    // a selector is the path or the name the record carries
    const std::optional<PackScriptRecord> byName = findPackScriptRecord(*pack, "banner 02 r 01");
    REQUIRE(byName);
    CHECK(byName->path == "70/92/1/0");
    CHECK(findPackScriptRecord(*pack, "70/92/1/0")->path == "70/92/1/0");
    CHECK_FALSE(findPackScriptRecord(*pack, "no such record"));

    // the two chunks of the record: the field each sits in, its bytes and the
    // source the editor stored in the same block
    const ByteSpan record = pack->bytes().subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
    const std::vector<RecordChunk> chunks = recordChunks(record);
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].path == "42");
    CHECK(chunks[1].path == "43");
    CHECK(chunks[0].stored == "Print(\"bought\")");
    CHECK(chunks[1].stored == "Print(\"shown\")\nPrint(\"twice\")");
    CHECK(chunks[0].span.size() == bought.size());
    CHECK(chunks[1].span.size() == shown.size());
    for (const RecordChunk& chunk : chunks) {
        const Result<script::LuaChunk> parsed = script::parseChunk(
            record.subspan(static_cast<size_t>(chunk.span.offset), static_cast<size_t>(chunk.span.size())));
        REQUIRE(parsed);
    }
}

TEST_CASE("a pack whose byte code sits in its records carries no script record", "[script][project]")
{
    const Bytes bytes = test::miniPack();
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes);
    REQUIRE(pack);
    CHECK(packScriptRecords(*pack).empty());
}

TEST_CASE("the byte code of the system pack lies in three branches of its campaign item", "[script][project][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path file = root / "Resources" / "System.psp";
    if (!std::filesystem::exists(file)) {
        SKIP("System.psp is not in this installation");
    }
    const Result<container::Pack> pack = container::Pack::open(file);
    REQUIRE(pack);
    // every chunk of the pack, inside its records and outside them
    CHECK(script::findChunks(pack->bytes()).size() == 207);

    const std::vector<PackScriptRecord> records = packScriptRecords(*pack);
    // 135 records over three branches of item 70: the buy menu of the tower,
    // the debug commands and the copy of the quest file
    CHECK(records.size() == 135);

    std::map<std::string, size_t> byBranch;  // branch -> records
    std::map<std::string, size_t> chunksOf;  // branch -> chunks
    std::map<std::string, size_t> namedOf;   // branch -> records with a name
    std::map<std::string, size_t> classesOf; // class -> records
    for (const PackScriptRecord& record : records) {
        const size_t cut = record.path.find_last_of('/');
        const std::string branch = record.path.substr(0, cut);
        ++byBranch[branch];
        chunksOf[branch] += record.chunks;
        namedOf[branch] += record.name.empty() ? 0 : 1;
        container::Record classOnly;
        classOnly.flag = record.flag;
        ++classesOf[classOnly.flagText()];
    }
    CHECK(byBranch == std::map<std::string, size_t>{{"70/92/1", 45}, {"70/98/1", 62}, {"70/99/11/1", 28}});
    CHECK(chunksOf == std::map<std::string, size_t>{{"70/92/1", 90}, {"70/98/1", 62}, {"70/99/11/1", 28}});
    // every one of the 135 carries a name of its own
    CHECK(namedOf == byBranch);
    CHECK(classesOf == std::map<std::string, size_t>{{"(191,0,70,0)", 45}, {"(199,0,70,0)", 62}, {"(92,0,70,0)", 28}});

    // the branch of the quests is the file System_Quests.spf byte for byte,
    // which is why its records are read by the same reader
    const Span quests = packSpanAt(*pack, "70/99/11");
    const Result<Bytes> questFile = file::readAll(root / "Resources" / "System_Quests.spf");
    REQUIRE(questFile);
    REQUIRE(quests.size() == questFile->size());
    const ByteSpan embedded =
        pack->bytes().subspan(static_cast<size_t>(quests.offset), static_cast<size_t>(quests.size()));
    CHECK(std::equal(embedded.begin(), embedded.end(), questFile->begin()));

    // every chunk of the three branches keeps the source the editor compiled
    size_t stored = 0;
    for (const PackScriptRecord& record : records) {
        const ByteSpan bytes =
            pack->bytes().subspan(static_cast<size_t>(record.span.offset), static_cast<size_t>(record.span.size()));
        for (const RecordChunk& chunk : recordChunks(bytes)) {
            stored += chunk.stored.empty() ? 0 : 1;
        }
    }
    CHECK(stored == 180);
}

TEST_CASE("every Lua chunk of every pack is named by one asset of the catalog", "[script][project][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<Catalog> catalog = Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // the span of every record the catalog indexes, per pack, with the kind
    // of the asset that holds it
    struct Held
    {
        Span span;
        AssetKind kind = AssetKind::Unknown;
    };
    std::map<std::filesystem::path, std::vector<Held>> indexed;
    for (const AssetEntry& entry : catalog->assets()) {
        if (!entry.chunk.empty() && entry.size > 0 && file::extension(entry.file) != "omp") {
            indexed[entry.file].push_back(Held{Span{entry.offset, entry.offset + entry.size}, entry.kind});
        }
    }

    size_t total = 0;
    std::map<std::string, size_t> byKind;  // kind of the asset holding the chunk
    std::map<std::string, size_t> orphans; // pack -> chunks no asset holds
    for (auto& [file, records] : indexed) {
        const Result<container::Pack> pack = container::Pack::open(file);
        REQUIRE(pack);
        std::sort(records.begin(), records.end(),
                  [](const Held& a, const Held& b) { return a.span.offset < b.span.offset; });
        for (const Span& chunk : script::findChunks(pack->bytes())) {
            ++total;
            const auto after = std::upper_bound(records.begin(), records.end(), chunk.offset,
                                                [](u64 offset, const Held& held) { return offset < held.span.offset; });
            if (after != records.begin() && std::prev(after)->span.contains(chunk.offset)) {
                ++byKind[assetKindName(std::prev(after)->kind)];
            } else {
                ++orphans[file::toUtf8(file.filename())];
            }
        }
    }
    // the 1 281 chunks of the packs: 1 101 in the entity templates, 180 in the
    // campaign records of the system pack. Not one of them is left without an
    // asset to name it
    CHECK(total == 1281);
    CHECK(orphans.empty());
    CHECK(byKind == std::map<std::string, size_t>{{"template", 1101}, {"script", 180}});
}

TEST_CASE("every chunk of the campaign records parses and comes back byte for byte", "[script][project][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path file = root / "Resources" / "System.psp";
    if (!std::filesystem::exists(file)) {
        SKIP("System.psp is not in this installation");
    }
    const Result<container::Pack> pack = container::Pack::open(file);
    REQUIRE(pack);

    size_t total = 0;
    size_t decompiled = 0;
    size_t identical = 0;
    std::vector<std::string> differ;
    for (const PackScriptRecord& record : packScriptRecords(*pack)) {
        const ByteSpan bytes =
            pack->bytes().subspan(static_cast<size_t>(record.span.offset), static_cast<size_t>(record.span.size()));
        for (const RecordChunk& chunk : recordChunks(bytes)) {
            ++total;
            const ByteSpan code =
                bytes.subspan(static_cast<size_t>(chunk.span.offset), static_cast<size_t>(chunk.span.size()));
            const Result<script::LuaChunk> parsed = script::parseChunk(code);
            INFO(record.path << " field " << chunk.path);
            REQUIRE(parsed);
            const Result<std::string> source = script::decompile(*parsed);
            if (!source) {
                differ.push_back(record.path + ": " + source.error().message);
                continue;
            }
            ++decompiled;
            const Result<Bytes> again = oracle::compileLua50(*source);
            REQUIRE(again);
            if (again->size() == code.size() && std::equal(again->begin(), again->end(), code.begin())) {
                ++identical;
            } else {
                differ.push_back(record.path + " field " + chunk.path);
            }
        }
    }
    INFO((differ.empty() ? std::string("none") : differ.front()));
    CHECK(total == 180);
    // not one of them is refused, and every one of them compiles back to the
    // bytes it was read from
    CHECK(decompiled == 180);
    CHECK(identical == 180);
}
