// The places a Lua chunk lives in, as a writer of a chunk meets them: what
// in a file depends on the bytes of a chunk besides its field 22, which
// places keep the source of the editor and whether it compiles to the stored
// byte code, and which places come back byte for byte when every chunk is
// written again with the bytes compiled from its own decompiled text.

#include "lua_oracle.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/script_edit.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using th::test::gameRootOrSkip;

namespace {

using container::Entry;
using container::List;

/// The files of the installation with one of the extensions, sorted.
std::vector<std::filesystem::path> filesWith(const std::filesystem::path& root, const std::vector<std::string>& exts)
{
    std::vector<std::filesystem::path> out;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() &&
            std::find(exts.begin(), exts.end(), file::extension(entry.path())) != exts.end()) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// The numerals a chunk was compiled with: six chunks of the maps keep a
/// fraction no float holds, the compiler of the game read every fraction as a float.
oracle::Numerals numeralsOf(const script::LuaChunk& chunk)
{
    for (const script::LuaConstant& k : chunk.main.constants) {
        if (k.type == script::LuaType::Number && k.number != std::floor(k.number) &&
            static_cast<f64>(static_cast<f32>(k.number)) != k.number) {
            return oracle::Numerals::Double;
        }
    }
    return oracle::Numerals::Game;
}

/// The list an entry holds, or the list of the record it holds.
std::optional<List> inner(ByteSpan file, const Entry& entry)
{
    if (std::optional<List> list = container::parseList(file, entry); list && !list->empty()) {
        return list;
    }
    if (entry.size() > 5) {
        if (std::optional<container::Record> record = container::parseRecord(file, entry);
            record && !record->list.empty()) {
            return record->list;
        }
    }
    return std::nullopt;
}

/// Where one chunk sits: the field ids from the top list down to field 23,
/// and the block that holds it.
struct ChunkSite
{
    std::vector<u32> path; // the top item first, 23 last
    List block;
    bool found = false;
};

ChunkSite siteOf(ByteSpan file, const List& top, u64 offset)
{
    ChunkSite site;
    List list = top;
    for (int depth = 0; depth < 24; ++depth) {
        const auto at = std::find_if(list.entries.begin(), list.entries.end(),
                                     [&](const Entry& e) { return e.data.contains(offset); });
        if (at == list.entries.end()) {
            return site;
        }
        site.path.push_back(at->id);
        if (at->offset() == offset) {
            site.block = list;
            site.found = true;
            return site;
        }
        std::optional<List> next = inner(file, *at);
        if (!next) {
            return site;
        }
        list = std::move(*next);
    }
    return site;
}

/// The place a census counts a chunk under, read off its path.
std::string placeOf(container::FileKind kind, const std::vector<u32>& path)
{
    if (kind == container::FileKind::MapFile) {
        const u32 item = path.front();
        if (item == 25 || item == 33 || item == 36 || item == 127 || item == 120) {
            return "map " + std::to_string(item);
        }
        return "map other";
    }
    if (kind == container::FileKind::BareList) {
        return "quest file";
    }
    if (path.size() >= 2 && path[0] == 70) {
        return "pack 70/" + std::to_string(path[1]);
    }
    return "pack template";
}

/// What the census learns of the chunks of one place.
struct PlaceFacts
{
    u64 chunks = 0;
    u64 sizeEquals22 = 0;    // field 22 holds the size of the chunk
    u64 tails = 0;           // field 23 runs past the chunk
    u64 otherSizes = 0;      // another four byte field of the block holds the size of the chunk
    u64 sources = 0;         // the block keeps a field 21
    u64 linesBack = 0;       // field 21 comes back from its text byte for byte
    u64 storedEqual = 0;     // the stored source compiles to the stored byte code
    u64 decompiledEqual = 0; // the decompiled text compiles to the stored byte code
    std::vector<std::string> storedDiffer;
};

/// Field 21 read as text and written again.
bool linesComeBack(ByteSpan file, const Entry& lines)
{
    std::string text;
    ByteReader r = container::readerFor(file, lines);
    const i32 count = r.i32v();
    std::vector<std::string> read;
    for (i32 i = 0; i < count; ++i) {
        const i32 length = r.i32v();
        read.push_back(str::utf8FromFileBytes(asText(r.bytes(static_cast<u64>(length)))));
    }
    Result<Bytes> again = lab::sourceLinesBytes(read);
    const ByteSpan stored = file.subspan(static_cast<size_t>(lines.offset()), static_cast<size_t>(lines.size()));
    return again && std::equal(again->begin(), again->end(), stored.begin(), stored.end());
}

std::string joinedSource(ByteSpan file, const Entry& lines)
{
    std::string text;
    ByteReader r = container::readerFor(file, lines);
    const i32 count = r.i32v();
    for (i32 i = 0; i < count; ++i) {
        const i32 length = r.i32v();
        text += (i == 0 ? "" : "\n") + str::utf8FromFileBytes(asText(r.bytes(static_cast<u64>(length))));
    }
    return text;
}

bool compilesTo(const std::string& source, ByteSpan code, oracle::Numerals numerals)
{
    const Result<Bytes> compiled = oracle::compileLua50(source, "", numerals);
    return compiled && std::equal(compiled->begin(), compiled->end(), code.begin(), code.end());
}

/// Every four byte entry of the block but 22 that holds the size.
u64 sizeTwins(ByteSpan file, const List& block, u64 size)
{
    u64 twins = 0;
    for (const Entry& e : block.entries) {
        if (e.id != 22 && e.size() == 4 && container::readU32(file, e) == size) {
            ++twins;
        }
    }
    return twins;
}

/// `site` names the chunk by its field 23, which starts with its bytes.
void countChunk(ByteSpan file, const ChunkSite& site, const script::LuaChunk& chunk, PlaceFacts& facts)
{
    facts.chunks += 1;
    const ByteSpan code =
        file.subspan(static_cast<size_t>(site.block.find(23)->offset()), static_cast<size_t>(chunk.size));
    const Entry* size = site.block.find(22);
    if (size != nullptr && size->size() == 4 && container::readU32(file, *size) == chunk.size) {
        facts.sizeEquals22 += 1;
    }
    if (const Entry* body = site.block.find(23); body != nullptr && body->size() > chunk.size) {
        facts.tails += 1;
    }
    facts.otherSizes += sizeTwins(file, site.block, chunk.size);
    const oracle::Numerals numerals = numeralsOf(chunk);
    if (const Entry* lines = site.block.find(21)) {
        facts.sources += 1;
        facts.linesBack += linesComeBack(file, *lines) ? 1 : 0;
        if (compilesTo(joinedSource(file, *lines), code, numerals)) {
            facts.storedEqual += 1;
        } else {
            facts.storedDiffer.push_back(std::to_string(code.size()));
        }
    }
    if (const Result<std::string> text = script::decompile(chunk); text && compilesTo(*text, code, numerals)) {
        facts.decompiledEqual += 1;
    }
}

void censusOfFile(const std::filesystem::path& path, std::map<std::string, PlaceFacts>& places)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), file::extension(path));
    REQUIRE(opened);
    const ByteSpan bytes = opened->bytes();
    for (const Span& span : script::findChunks(bytes)) {
        const Result<script::LuaChunk> chunk = script::parseChunk(bytes.subspan(static_cast<size_t>(span.offset)));
        REQUIRE(chunk);
        ChunkSite site;
        for (const List& top : opened->tops) {
            if (!site.found) {
                site = siteOf(bytes, top, span.offset);
            }
        }
        INFO(file::toUtf8(path) << " at " << span.offset);
        REQUIRE(site.found);
        CHECK(site.path.back() == 23);
        countChunk(bytes, site, *chunk, places[placeOf(opened->kind, site.path)]);
    }
}

} // namespace

TEST_CASE("research: the places of the chunks and what depends on their bytes", "[script][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::map<std::string, PlaceFacts> places;
    for (const std::filesystem::path& path : filesWith(root, {"omp", "prp", "psp", "pvp", "debug-vpk", "spf"})) {
        censusOfFile(path, places);
    }
    // chunks of a place, and of them those whose stored source and whose
    // decompiled text compile to the stored byte code
    const std::map<std::string, std::array<u64, 3>> expected = {
        {"map 25", {4890, 4888, 4888}},
        {"map 33", {29, 29, 29}},
        {"map 36", {36, 36, 36}},
        {"map 127", {20, 20, 20}},
        {"map 120", {1210, 1210, 1210}},
        {"map other", {11, 11, 11}},
        {"pack template", {1101, 1101, 1101}},
        {"pack 70/92", {90, 90, 90}},
        {"pack 70/98", {62, 62, 62}},
        {"pack 70/99", {28, 28, 28}},
        {"quest file", {28, 28, 28}},
    };
    CHECK(places.size() == expected.size());
    for (const auto& [name, counts] : expected) {
        INFO(name);
        const PlaceFacts& f = places[name];
        CHECK(f.chunks == counts[0]);
        CHECK(f.storedEqual == counts[1]);
        CHECK(f.decompiledEqual == counts[2]);
        // field 22 is the size of the chunk everywhere, field 23 ends with
        // the chunk, no other field of a block holds that size, every block
        // keeps its source and its lines come back from their text
        CHECK(f.sizeEquals22 == f.chunks);
        CHECK(f.tails == 0);
        CHECK(f.otherSizes == 0);
        CHECK(f.sources == f.chunks);
        CHECK(f.linesBack == f.chunks);
    }
}

namespace {

/// What the rewrite of every chunk of one place gave.
struct RewriteFacts
{
    u64 chunks = 0;
    u64 fromText = 0;  // written with the bytes compiled from the decompiled text
    u64 asStored = 0;  // no text compiles to its bytes: written with the stored bytes
    u64 identical = 0; // the file came back byte for byte
    std::vector<std::string> differ;
};

void rewriteFile(const std::filesystem::path& path, std::map<std::string, RewriteFacts>& places)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), file::extension(path));
    REQUIRE(opened);
    const ByteSpan bytes = opened->bytes();
    for (const lab::FileScript& one : lab::scriptsOf(*opened)) {
        RewriteFacts& facts = places[lab::scriptPlaceName(one.place)];
        facts.chunks += 1;
        const ByteSpan code =
            bytes.subspan(static_cast<size_t>(one.bytecode.offset), static_cast<size_t>(one.bytecode.size()));
        const Result<script::LuaChunk> chunk = script::parseChunk(code);
        REQUIRE(chunk);
        Bytes written(code.begin(), code.end());
        const Result<std::string> text = script::decompile(*chunk);
        const Result<Bytes> compiled =
            text ? oracle::compileLua50(*text, "", numeralsOf(*chunk)) : Result<Bytes>(text.error());
        if (compiled && *compiled == written) {
            facts.fromText += 1;
        } else {
            facts.asStored += 1;
        }
        std::optional<std::vector<std::string>> lines;
        if (one.stored) {
            lines = lab::sourceLines(*one.stored);
        }
        const Result<Bytes> again = lab::writeChunk(*opened, one, written, lines);
        if (again && std::equal(again->begin(), again->end(), bytes.begin(), bytes.end())) {
            facts.identical += 1;
        } else {
            facts.differ.push_back(file::toUtf8(path.filename()) + " " + one.name + ": " +
                                   (again ? std::string("bytes differ") : again.error().message));
        }
    }
}

} // namespace

namespace {

/// The rewrite of every chunk of `files`: every one of them gives its file back.
std::map<std::string, RewriteFacts> rewriteAll(const std::vector<std::filesystem::path>& files)
{
    std::map<std::string, RewriteFacts> places;
    for (const std::filesystem::path& path : files) {
        rewriteFile(path, places);
    }
    for (const auto& [name, f] : places) {
        INFO(name << (f.differ.empty() ? "" : ": " + f.differ.front()));
        CHECK(f.identical == f.chunks);
        CHECK(f.fromText + f.asStored == f.chunks);
    }
    return places;
}

} // namespace

TEST_CASE("research: every chunk of a sample written again gives its file back", "[script][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path files[] = {
        root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp",
        root / "Resources/System.psp",
        root / "Expansion/SplitScreenPack/Resources/Exp - Props MP.prp",
    };
    std::map<std::string, RewriteFacts> places = rewriteAll({std::begin(files), std::end(files)});
    CHECK(places["map record"].chunks == 117);
    CHECK(places["template"].chunks == 27 + 16);
    CHECK(places["buyable"].chunks == 90);
    CHECK(places["debug command"].chunks == 62);
    CHECK(places["quest copy"].chunks == 28);
}

TEST_CASE("research: every chunk of every place written again gives its file back", "[script][edit][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::map<std::string, RewriteFacts> places = rewriteAll(filesWith(root, {"omp", "prp", "psp", "pvp", "debug-vpk"}));
    CHECK(places.size() == 5);
    CHECK(places["map record"].chunks == 4890);
    // EVIL_MINIONS_05_B and DEBUG: no text compiles to their bytes, which go back as stored
    CHECK(places["map record"].asStored == 2);
    CHECK(places["template"].chunks == 1101);
    CHECK(places["buyable"].chunks == 90);
    CHECK(places["debug command"].chunks == 62);
    CHECK(places["quest copy"].chunks == 28);
}

namespace {

ByteSpan spanBytes(ByteSpan file, Span span)
{
    return file.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
}

bool sameBytes(ByteSpan a, ByteSpan b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end());
}

/// A file with one chunk written longer than it was, and what it was before.
struct LongerChunk
{
    lab::EditableFile before;
    lab::EditableFile after;
    lab::FileScript script;
    Bytes code;
    std::string source;
};

LongerChunk writeLonger(const std::filesystem::path& path, std::string_view name)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> before = lab::openEditable(std::move(*data), file::extension(path));
    REQUIRE(before);
    const std::vector<lab::FileScript> scripts = lab::scriptsOf(*before);
    const auto at =
        std::find_if(scripts.begin(), scripts.end(), [&](const lab::FileScript& s) { return s.name == name; });
    REQUIRE(at != scripts.end());
    const Result<script::LuaChunk> chunk = script::parseChunk(spanBytes(before->bytes(), at->bytecode));
    REQUIRE(chunk);
    const Result<std::string> text = script::decompile(*chunk);
    REQUIRE(text);
    LongerChunk out{*before, {}, *at, {}, *text + "\nSetMetaBool(\"TH_WRITTEN_BACK\", true)"};
    Result<Bytes> code = oracle::compileLua50(out.source, "", numeralsOf(*chunk));
    REQUIRE(code);
    CHECK(code->size() > at->bytecode.size());
    out.code = std::move(*code);
    Result<Bytes> written = lab::writeChunk(*before, *at, out.code, lab::sourceLines(out.source));
    REQUIRE(written);
    Result<lab::EditableFile> after = lab::openEditable(std::move(*written), file::extension(path));
    REQUIRE(after);
    out.after = std::move(*after);
    return out;
}

/// Every chunk of the file after the write: the one written holds the new
/// bytes and lines, every other one the bytes and lines it had.
void checkScriptsAfter(const LongerChunk& longer)
{
    const std::vector<lab::FileScript> before = lab::scriptsOf(longer.before);
    const std::vector<lab::FileScript> after = lab::scriptsOf(longer.after);
    REQUIRE(after.size() == before.size());
    for (size_t i = 0; i < after.size(); ++i) {
        INFO(after[i].name << " #" << after[i].index);
        CHECK(after[i].name == before[i].name);
        if (after[i].name == longer.script.name && after[i].index == longer.script.index) {
            CHECK(sameBytes(spanBytes(longer.after.bytes(), after[i].bytecode), longer.code));
            CHECK(after[i].stored == std::optional<std::string>(longer.source));
            continue;
        }
        CHECK(sameBytes(spanBytes(longer.after.bytes(), after[i].bytecode),
                        spanBytes(longer.before.bytes(), before[i].bytecode)));
        CHECK(after[i].stored == before[i].stored);
    }
}

/// The entries of the top lists that do not hold the chunk are the same bytes.
void checkOtherItems(const LongerChunk& longer)
{
    REQUIRE(longer.after.tops.size() == longer.before.tops.size());
    u64 others = 0;
    for (size_t t = 0; t < longer.before.tops.size(); ++t) {
        const List& was = longer.before.tops[t];
        const List& is = longer.after.tops[t];
        REQUIRE(is.entries.size() == was.entries.size());
        for (size_t i = 0; i < was.entries.size(); ++i) {
            CHECK(is.entries[i].id == was.entries[i].id);
            if (was.entries[i].data.contains(longer.script.bytecode.offset)) {
                continue; // the item of the record, its size moved by the block
            }
            ++others;
            CHECK(sameBytes(spanBytes(longer.after.bytes(), is.entries[i].data),
                            spanBytes(longer.before.bytes(), was.entries[i].data)));
        }
    }
    CHECK(others > 0);
    if (longer.after.kind == container::FileKind::ResourcePack) {
        // the payload size of the header is the size of the top list
        u32 payload = 0;
        std::memcpy(&payload, longer.after.bytes().data() + 12, 4);
        CHECK(payload == longer.after.tops.front().bounds.size());
    }
}

} // namespace

TEST_CASE("research: a chunk written longer changes its block and the lists above it alone", "[script][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    struct Sample
    {
        std::filesystem::path file;
        std::string name;
    };
    const Sample samples[] = {
        {"Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp", "c_open_gate"},
        {"Expansion/SplitScreenPack/Resources/Exp - Props MP.prp", ""},
        {"Resources/System.psp", "70/92/1/0"},
        {"Resources/System.psp", "70/98/1/0"},
    };
    for (const Sample& sample : samples) {
        if (!std::filesystem::exists(root / sample.file)) {
            continue;
        }
        std::string name = sample.name;
        if (name.empty()) {
            Result<Bytes> data = file::readAll(root / sample.file);
            REQUIRE(data);
            Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), "prp");
            REQUIRE(opened);
            name = lab::scriptsOf(*opened).front().name;
        }
        INFO(file::toUtf8(sample.file) << " " << name);
        const LongerChunk longer = writeLonger(root / sample.file, name);
        checkScriptsAfter(longer);
        checkOtherItems(longer);
    }
}
