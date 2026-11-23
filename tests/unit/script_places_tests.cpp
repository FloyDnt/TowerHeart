// The places a Lua chunk lives in, as a writer of a chunk meets them: what
// in a file depends on the bytes of a chunk besides its field 22, which
// places keep the source of the editor and whether it compiles to the stored
// byte code, and which places come back byte for byte when every chunk is
// written again with the bytes compiled from its own decompiled text.

#include "chunk_sites.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/quest_links.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/script/compile.hpp>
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
using th::test::ChunkSite;
using th::test::filesWith;
using th::test::gameRootOrSkip;
using th::test::placeOf;
using th::test::siteOf;

namespace {

using container::Entry;
using container::List;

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

bool compilesTo(const std::string& source, ByteSpan code, script::Numerals numerals)
{
    const script::Compiled compiled = script::compile(source, numerals);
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
    const script::Numerals numerals = script::numeralsOf(chunk);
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

/// A chunk of a map outside item 25 written again from its own stored source:
/// the bytes the source compiles to (`fromText`; the stored bytes where it
/// compiles to others, `asStored`) and its lines; a condition its lines
/// alone, `fromText` counting those that compile.
Result<container::EntryReplacement> rewriteWalked(const lab::EditableFile& file, const lab::FileScript& one,
                                                  RewriteFacts& facts)
{
    REQUIRE(one.stored);
    const std::vector<std::string> lines = lab::sourceLines(*one.stored);
    if (one.place == lab::ScriptPlace::EntityCondition) {
        (script::compile(*one.stored) ? facts.fromText : facts.asStored) += 1;
        return lab::writeSourceLines(file, one, lines);
    }
    const ByteSpan code =
        file.bytes().subspan(static_cast<size_t>(one.bytecode.offset), static_cast<size_t>(one.bytecode.size()));
    const Result<script::LuaChunk> chunk = script::parseChunk(code);
    REQUIRE(chunk);
    const Bytes written(code.begin(), code.end());
    const script::Compiled compiled = script::compile(*one.stored, script::numeralsOf(*chunk));
    (compiled && *compiled == written ? facts.fromText : facts.asStored) += 1;
    return lab::writeChunk(file, one, written, lines);
}

/// A chunk of a record written again: the bytes compiled from its
/// decompiled text (`fromText`; the stored bytes where no text compiles to
/// them, `asStored`) and its stored lines.
Result<container::EntryReplacement> rewriteRecordChunk(const lab::EditableFile& file, const lab::FileScript& one,
                                                       RewriteFacts& facts)
{
    const ByteSpan code =
        file.bytes().subspan(static_cast<size_t>(one.bytecode.offset), static_cast<size_t>(one.bytecode.size()));
    const Result<script::LuaChunk> chunk = script::parseChunk(code);
    REQUIRE(chunk);
    const Bytes written(code.begin(), code.end());
    const Result<std::string> text = script::decompile(*chunk);
    const script::Compiled compiled = text ? script::compile(*text, script::numeralsOf(*chunk)) : script::Compiled{};
    (text && compiled && *compiled == written ? facts.fromText : facts.asStored) += 1;
    std::optional<std::vector<std::string>> lines;
    if (one.stored) {
        lines = lab::sourceLines(*one.stored);
    }
    return lab::writeChunk(file, one, written, lines);
}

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
        const Result<container::EntryReplacement> again =
            lab::namedByWalk(one.place) ? rewriteWalked(*opened, one, facts) : rewriteRecordChunk(*opened, one, facts);
        if (again && std::equal(again->bytes.begin(), again->bytes.end(), bytes.begin(), bytes.end())) {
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
    // the slave camp: items 33, 36 and 127, and 14 conditions, one of them no Lua
    CHECK(places["map chunk"].chunks == 3);
    CHECK(places["entity condition"].chunks == 14);
    CHECK(places["entity condition"].asStored == 1);
}

TEST_CASE("every chunk of the tower outside item 25 written again from its own source gives the file back",
          "[script][edit][game]")
{
    std::map<std::string, RewriteFacts> places = rewriteAll({gameRootOrSkip() / "Maps/Tower/Tower.omp"});
    CHECK(places["map chunk"].chunks == 6);
    CHECK(places["map chunk"].fromText == 6);
    CHECK(places["cutscene event"].chunks > 0);
    CHECK(places["cutscene event"].fromText == places["cutscene event"].chunks);
    CHECK(places["entity condition"].chunks == 85);
    CHECK(places["entity condition"].fromText == 85);
}

TEST_CASE("research: every chunk of every place written again gives its file back", "[script][edit][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::map<std::string, RewriteFacts> places = rewriteAll(filesWith(root, {"omp", "prp", "psp", "pvp", "debug-vpk"}));
    CHECK(places.size() == 8);
    CHECK(places["map record"].chunks == 4890);
    // EVIL_MINIONS_05_B and DEBUG: no text compiles to their bytes, which go back as stored
    CHECK(places["map record"].asStored == 2);
    CHECK(places["template"].chunks == 1101);
    CHECK(places["buyable"].chunks == 90);
    CHECK(places["debug command"].chunks == 62);
    CHECK(places["quest copy"].chunks == 28);
    // the 1 306 chunks of byte code outside item 25, each compiled from its own
    // stored source to its stored bytes, and the 390 conditions, 389 of them Lua
    CHECK(places["map chunk"].chunks == 96);
    CHECK(places["map chunk"].fromText == 96);
    CHECK(places["cutscene event"].chunks == 1210);
    CHECK(places["cutscene event"].fromText == 1210);
    CHECK(places["entity condition"].chunks == 390);
    CHECK(places["entity condition"].fromText == 389);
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

LongerChunk writeLonger(const std::filesystem::path& path, std::string_view selector)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> before = lab::openEditable(std::move(*data), file::extension(path));
    REQUIRE(before);
    const std::vector<lab::FileScript> scripts = lab::scriptsOf(*before);
    const auto at =
        std::find_if(scripts.begin(), scripts.end(), [&](const lab::FileScript& s) { return s.selector == selector; });
    REQUIRE(at != scripts.end());
    const Result<script::LuaChunk> chunk = script::parseChunk(spanBytes(before->bytes(), at->bytecode));
    REQUIRE(chunk);
    const Result<std::string> text = script::decompile(*chunk);
    REQUIRE(text);
    LongerChunk out{*before, {}, *at, {}, *text + "\nSetMetaBool(\"TH_WRITTEN_BACK\", true)"};
    script::Compiled code = script::compile(out.source, script::numeralsOf(*chunk));
    REQUIRE(code);
    CHECK(code->size() > at->bytecode.size());
    out.code = std::move(code.bytecode);
    Result<container::EntryReplacement> written = lab::writeChunk(*before, *at, out.code, lab::sourceLines(out.source));
    REQUIRE(written);
    Result<lab::EditableFile> after = lab::openEditable(std::move(written->bytes), file::extension(path));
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
        if (after[i].selector == longer.script.selector && after[i].index == longer.script.index) {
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
    // a sample without a selector writes the first chunk of its place
    struct Sample
    {
        std::filesystem::path file;
        std::string name;
        lab::ScriptPlace place = lab::ScriptPlace::Template;
    };
    const Sample samples[] = {
        {"Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp", "c_open_gate"},
        {"Expansion/SplitScreenPack/Resources/Exp - Props MP.prp", ""},
        {"Resources/System.psp", "70/92/1/0#0"},
        {"Resources/System.psp", "70/98/1/0"},
        {"Maps/Tower/Tower.omp", "scripts36"},
        {"Maps/Tower/Tower.omp", "", lab::ScriptPlace::CutsceneEvent},
    };
    for (const Sample& sample : samples) {
        if (!std::filesystem::exists(root / sample.file)) {
            continue;
        }
        std::string name = sample.name;
        if (name.empty()) {
            Result<Bytes> data = file::readAll(root / sample.file);
            REQUIRE(data);
            Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), file::extension(sample.file));
            REQUIRE(opened);
            for (const lab::FileScript& script : lab::scriptsOf(*opened)) {
                name = name.empty() && script.place == sample.place ? script.selector : name;
            }
        }
        INFO(file::toUtf8(sample.file) << " " << name);
        const LongerChunk longer = writeLonger(root / sample.file, name);
        checkScriptsAfter(longer);
        checkOtherItems(longer);
    }
}

namespace {

/// The tower with the condition of line 4 of the jester given `source`.
struct ChangedCondition
{
    lab::EditableFile before;
    lab::EditableFile after;
    lab::ScriptWrite written;
};

ChangedCondition changeJester(std::string_view source)
{
    const std::filesystem::path path = gameRootOrSkip() / "Maps/Tower/Tower.omp";
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> before = lab::openEditable(std::move(*data), "omp");
    REQUIRE(before);
    std::string selector;
    for (const lab::FileScript& script : lab::scriptsOf(*before)) {
        selector = script.name == "JESTER_MINION / line 4" ? script.selector : selector;
    }
    REQUIRE_FALSE(selector.empty());
    Result<lab::ScriptWrite> written = lab::writeScript(*before, selector, source);
    REQUIRE(written);
    Result<lab::EditableFile> after = lab::openEditable(written->file, "omp");
    REQUIRE(after);
    return ChangedCondition{std::move(*before), std::move(*after), std::move(*written)};
}

/// The lines of the jester as the map reader reads them.
std::vector<map::EntityLine> jesterLines(const lab::EditableFile& file)
{
    Result<map::Map> parsed = map::parseMap(file.bytes());
    REQUIRE(parsed);
    for (const map::EntityGroup& group : parsed->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.scriptName == "JESTER_MINION") {
                return entity.lines;
            }
        }
    }
    FAIL("no jester");
    return {};
}

} // namespace

TEST_CASE("a condition changed: its lines alone, read back by the map reader and the links, the rest as it was",
          "[script][edit][game]")
{
    const std::string source = "if GetQuestCompleted(\"D1_KAHN\") then\n  return true\nend\nreturn false";
    const ChangedCondition changed = changeJester(source);
    CHECK(changed.written.oldCode == 0);
    CHECK(changed.written.newCode == 0);
    CHECK(changed.written.newLines == std::optional<size_t>(4));
    // the map reader: line 4 holds the text, every other line as it was
    const std::vector<map::EntityLine> was = jesterLines(changed.before);
    const std::vector<map::EntityLine> is = jesterLines(changed.after);
    REQUIRE(is.size() == was.size());
    for (size_t i = 0; i < is.size(); ++i) {
        INFO("line " << i);
        CHECK(is[i].key == was[i].key);
        CHECK(is[i].condition == (i == 4 ? source : was[i].condition));
    }
    // the block keeps its lines alone; every other chunk and every other item
    // of the main list as they were
    const std::vector<lab::FileScript> after = lab::scriptsOf(changed.after);
    const std::vector<lab::FileScript> before = lab::scriptsOf(changed.before);
    REQUIRE(after.size() == before.size());
    for (size_t i = 0; i < after.size(); ++i) {
        CHECK(sameBytes(spanBytes(changed.after.bytes(), after[i].bytecode),
                        spanBytes(changed.before.bytes(), before[i].bytecode)));
        CHECK(after[i].stored == (after[i].name == "JESTER_MINION / line 4" ? source : before[i].stored));
    }
    const List& mainBefore = changed.before.tops[1];
    const List& mainAfter = changed.after.tops[1];
    for (size_t i = 0; i < mainBefore.entries.size(); ++i) {
        if (mainBefore.entries[i].id != 21) {
            CHECK(sameBytes(spanBytes(changed.after.bytes(), mainAfter.entries[i].data),
                            spanBytes(changed.before.bytes(), mainBefore.entries[i].data)));
        }
    }
    // the links of a made-up installation holding the changed map
    const std::filesystem::path root = test::scratchInstallation("th_script_condition_links");
    std::filesystem::create_directories(root / "Maps/Tower");
    REQUIRE(file::writeAll(root / "Maps/Tower/Tower.omp", changed.after.bytes()));
    Result<std::vector<quest::Quest>> quests = quest::loadQuests(gameRootOrSkip() / "Resources/System_Quests.spf");
    REQUIRE(quests);
    Result<std::vector<lab::ScriptChunk>> chunks = lab::installationChunks(root);
    REQUIRE(chunks);
    const lab::QuestLinks links = lab::questLinks(*quests, *chunks);
    size_t kahn = 0;
    for (const lab::QuestSite& site : links.sites) {
        const lab::ChunkPlace& chunk = links.chunks[site.chunk];
        kahn += chunk.name == "JESTER_MINION / line 4" && site.quest == "D1_KAHN" && site.line == 1 ? 1 : 0;
    }
    CHECK(kahn == 1);
}

TEST_CASE("a condition that is no Lua is refused with the line of the compiler, the one of the game among them",
          "[script][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<Bytes> data = file::readAll(root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp");
    REQUIRE(data);
    Result<lab::EditableFile> camp = lab::openEditable(std::move(*data), "omp");
    REQUIRE(camp);
    const std::vector<lab::FileScript> scripts = lab::scriptsOf(*camp);
    const auto slave = std::find_if(scripts.begin(), scripts.end(),
                                    [](const lab::FileScript& s) { return s.name == "SLAVE1 / line 0"; });
    REQUIRE(slave != scripts.end());
    REQUIRE(slave->stored);
    // its own text, as the file keeps it
    Result<lab::ScriptWrite> own = lab::writeScript(*camp, slave->selector, *slave->stored);
    REQUIRE_FALSE(own);
    CHECK(own.error().message == "line 1: `=' expected near `=='");
    // another condition given a text that is no Lua
    const auto other = std::find_if(scripts.begin(), scripts.end(), [](const lab::FileScript& s) {
        return s.place == lab::ScriptPlace::EntityCondition && s.name != "SLAVE1 / line 0";
    });
    REQUIRE(other != scripts.end());
    Result<lab::ScriptWrite> broken = lab::writeScript(*camp, other->selector, "return true\nif then");
    REQUIRE_FALSE(broken);
    CHECK(broken.error().message.rfind("line 2:", 0) == 0);
    // a character Windows-1252 lacks
    Result<lab::ScriptWrite> arrow = lab::writeScript(*camp, other->selector, "-- \xE2\x86\x92\nreturn true");
    REQUIRE_FALSE(arrow);
    CHECK(arrow.error().message.rfind("line 1:", 0) == 0);
}

TEST_CASE("a walk names its chunk as the listing does, and a walk by places gives the selector by names",
          "[script][edit][game]")
{
    CHECK(lab::walkName("scripts123") == "item 123");
    CHECK(lab::walkName("120/#'BUYABLE_CS'/20/#@0/34/30/#'Script - A/B'/30") == "BUYABLE_CS / Script - A/B");
    CHECK(lab::walkName("120/#@3/20/#@0/34/30/#@7/30") == "#@3 / #@7");
    CHECK(lab::walkName("21/20/#'BASE'/32/#'JESTER_MINION'/49/#@4/20/25") == "JESTER_MINION / line 4");
    CHECK(lab::walkName("CS Buyable - OnEnd CS").empty());
    CHECK(lab::walkName("scripts").empty());

    const std::filesystem::path path = gameRootOrSkip() / "Maps/Tower/Tower.omp";
    Result<Bytes> bytes = file::readAll(path);
    REQUIRE(bytes);
    Result<map::Map> parsed = map::parseMap(*bytes, "Tower.omp");
    REQUIRE(parsed);
    Result<lab::EditableFile> tower = lab::openEditable(std::move(*bytes), "omp");
    REQUIRE(tower);
    // every chunk the listing names by a walk is called what walkName reads
    // off it; an event whose label another event of its track carries goes by
    // its place, which tells the two apart
    size_t named = 0;
    size_t byPlace = 0;
    for (const lab::FileScript& script : lab::scriptsOf(*tower)) {
        if (!lab::namedByWalk(script.place) || script.place == lab::ScriptPlace::EntityCondition) {
            continue;
        }
        const std::string name = lab::walkName(script.selector);
        if (name.find("#@") != std::string::npos) {
            CHECK(name.substr(0, name.find(" / ")) == script.name.substr(0, script.name.find(" / ")));
            ++byPlace;
        } else {
            CHECK(name == script.name);
        }
        ++named;
    }
    CHECK(byPlace > 0);
    CHECK(named > 6);
    // the Cutscenes panel walks to an event by places; the selector it opens is the listing's
    size_t events = 0;
    for (size_t b = 0; b < parsed->cutsceneBodies.size(); ++b) {
        const map::CutsceneBody& body = parsed->cutsceneBodies[b];
        for (size_t t = 0; t < body.tracks.size(); ++t) {
            for (size_t e = 0; e < body.tracks[t].events.size(); ++e) {
                const map::CutsceneEvent& event = body.tracks[t].events[e];
                if (event.recordClass != map::cutsceneEvent::kScript || event.script.bytecode.empty()) {
                    continue;
                }
                const std::string walk = str::format("120/#@{}/20/#@{}/34/30/#@{}/30", b, t, e);
                const std::optional<std::string> listed = lab::listedSelector(*tower, walk);
                REQUIRE(listed);
                CHECK(listed->find("120/#@") == std::string::npos);
                CHECK(lab::walkName(*listed).rfind(body.name + " / ", 0) == 0);
                ++events;
            }
        }
    }
    CHECK(events + 6 == named);
}
