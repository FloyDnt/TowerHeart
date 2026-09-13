// The script exporter: the byte code of the game as source, as the listing
// beside it and as the source the record stored. The synthetic cases compile
// their chunks with the oracle (Lua 5.0.3 itself) and hold every written file
// against what th_script answers for the same chunk; the [game] cases run over
// the installation and are skipped unless TH_GAME_ROOT is set. The [.sweep]
// one writes every chunk there is and is left out of a plain run.

#include "lua_oracle.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/script_exporter.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace th;
using namespace th::exporter;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path makeOutputDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir);
    return dir;
}

void removeTree(const std::filesystem::path& dir)
{
    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

/// The pipeline hands an exporter a callback that is always callable.
const ProgressCallback kQuiet = [](const JobProgress&) {};

AssetRef makeAsset(AssetKind kind, const std::filesystem::path& file, std::string chunk = {}, std::string name = {})
{
    AssetRef ref;
    ref.kind = kind;
    ref.file = file;
    ref.chunk = std::move(chunk);
    ref.name = name.empty() ? ref.chunk : std::move(name);
    return ref;
}

/// One asset through the exporter, its target taken from the plan the way a
/// run takes it.
Result<ExportOutput> exportOne(ScriptExporter& exporter, const AssetRef& asset, const ExportOptions& options,
                               const ExportContext& context, const std::filesystem::path& out)
{
    ExportRequest request;
    request.assets = {asset};
    request.options = options;
    request.options.outputDir = out;
    const ExportPlan plan = planExport(request, context);
    REQUIRE(plan.entries.size() == 1);
    return exporter.run(asset, plan.entries[0].target, request.options, context, kQuiet, CancelToken{});
}

std::string textOf(const std::filesystem::path& file)
{
    const Result<Bytes> bytes = file::readAll(file);
    REQUIRE(bytes);
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

std::vector<std::string> namesUnder(const std::filesystem::path& dir)
{
    std::vector<std::string> names;
    std::error_code error;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(dir, error)) {
        if (entry.is_regular_file(error)) {
            names.push_back(file::toUtf8(entry.path().filename()));
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

/// A chunk of byte code compiled the way the game compiled its scripts.
Bytes compile(std::string_view source)
{
    Result<Bytes> chunk = oracle::compileLua50(source);
    REQUIRE(chunk);
    return std::move(*chunk);
}

/// The same chunk with an opcode the scripts of the game never carry, which
/// is what the decompiler refuses. The code closes a chunk, so the first of
/// its words lies four bytes per instruction from the end.
Bytes withUnusedOpcode(Bytes chunk)
{
    const Result<script::LuaChunk> parsed = script::parseChunk(ByteSpan(chunk));
    REQUIRE(parsed);
    REQUIRE_FALSE(parsed->main.code.empty());
    const size_t at = chunk.size() - 4 * parsed->main.code.size();
    chunk[at] = static_cast<u8>((chunk[at] & ~0x3f) | 9); // SETTABLE
    return chunk;
}

/// A map holding one script record apiece: the four class bytes of a script
/// record and the field list the editor writes, 30 -> {20 name, 21 source as
/// a line count and one length prefixed line each, 22 size, 23 byte code}.
Bytes miniMap(const std::vector<std::pair<std::string, std::string>>& scripts, const std::vector<Bytes>& code)
{
    ListBuilder records;
    for (size_t i = 0; i < scripts.size(); ++i) {
        ByteWriter source;
        const std::vector<std::string> lines = str::split(scripts[i].second, '\n');
        source.i32v(static_cast<i32>(lines.size()));
        for (const std::string& text : lines) {
            source.lengthString(text);
        }
        ByteWriter size;
        size.u32v(static_cast<u32>(code[i].size()));

        ListBuilder fields;
        fields.add(20, scripts[i].first);
        fields.add(21, ByteSpan(source.buffer()));
        fields.add(22, ByteSpan(size.buffer()));
        fields.add(23, ByteSpan(code[i]));

        ByteWriter record;
        for (const u8 byte : std::array<u8, 4>{149, 0, 0, 4}) { // the class of a script record
            record.u8v(byte);
        }
        record.bytes(ByteSpan(ListBuilder().addList(30, fields).build()));
        records.add(static_cast<u32>(i + 1), ByteSpan(record.buffer()));
    }

    ByteWriter number;
    number.u32v(1);
    const Bytes main = ListBuilder()
                           .add(20, ByteSpan(number.buffer()))
                           .add(21, ByteSpan(number.buffer()))
                           .addList(25, ListBuilder().addList(1, records))
                           // an id past a byte, which is what makes the
                           // builder write the big header the reader scans for
                           .add(300, ByteSpan(number.buffer()))
                           .build();

    const Bytes header = ListBuilder()
                             .add(20, ByteSpan(number.buffer()))
                             .add(21, ByteSpan(number.buffer()))
                             .add(30, "Mini")
                             .add(31, ByteSpan(main))
                             .build();

    ByteWriter out;
    out.bytes("OMP\0", 4);
    while (out.size() < 0x2B) { // the header list of a map starts there
        out.u8v(0);
    }
    out.bytes(ByteSpan(header));
    return out.take();
}

} // namespace

TEST_CASE("the script exporter takes the assets byte code lives in", "[script][export]")
{
    const ScriptExporter exporter;
    CHECK(exporter.accepts(AssetKind::Map));
    CHECK(exporter.accepts(AssetKind::Template));
    CHECK(exporter.accepts(AssetKind::Script));
    CHECK(exporter.accepts(AssetKind::Text));
    CHECK_FALSE(exporter.accepts(AssetKind::Texture));
    CHECK_FALSE(exporter.accepts(AssetKind::Model));
    CHECK_FALSE(exporter.accepts(AssetKind::Sound));
    CHECK_FALSE(exporter.accepts(AssetKind::Unknown));

    // of the text of an installation only the quest file, whose records carry
    // a script apiece; the language name file carries none, and neither does
    // the key a string table goes out under
    CHECK(exporter.accepts(makeAsset(AssetKind::Text, file::fromUtf8("Resources/System_Quests.spf"))));
    CHECK_FALSE(exporter.accepts(makeAsset(AssetKind::Text, file::fromUtf8("Language.dat"))));
    CHECK_FALSE(
        exporter.accepts(makeAsset(AssetKind::Text, file::fromUtf8("Resources/System_Quests.spf"), "text:quests")));
}

TEST_CASE("a chunk goes out as the source, the listing and the stored source", "[script][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_script_one");
    const std::string source = "Print(\"hello\")\nSetMetaBool(\"GATE\", true)\n";
    const Bytes code = compile(source);
    const std::filesystem::path loose = dir / "Beetle_lua_0.luac";
    REQUIRE(file::writeAll(loose, ByteSpan(code)));

    const Result<script::LuaChunk> chunk = script::parseChunk(ByteSpan(code));
    REQUIRE(chunk);
    const Result<std::string> decompiled = script::decompile(*chunk);
    REQUIRE(decompiled);

    ScriptExporter exporter;
    const ExportContext context;
    ExportOptions options;
    const AssetRef asset = makeAsset(AssetKind::Script, loose);

    // a file that is one chunk lands on the name the plan handed out, without
    // a folder of its own
    const Result<ExportOutput> written = exportOne(exporter, asset, options, context, dir / "plain");
    REQUIRE(written);
    REQUIRE(written->written.size() == 1);
    CHECK(file::toUtf8(written->written[0].filename()) == "Beetle_lua_0.lua");
    CHECK(textOf(written->written[0]) == *decompiled);
    // and what came out compiles back to the bytes it was read from
    const Result<Bytes> again = oracle::compileLua50(*decompiled);
    REQUIRE(again);
    CHECK(*again == code);

    // the listing is the one th_script writes, and only on request
    options.scriptListing = true;
    const Result<ExportOutput> listed = exportOne(exporter, asset, options, context, dir / "listed");
    REQUIRE(listed);
    REQUIRE(listed->written.size() == 2);
    CHECK(file::toUtf8(listed->written[1].filename()) == "Beetle_lua_0.lst.txt");
    CHECK(textOf(listed->written[1]) == script::disassemble(*chunk));

    removeTree(dir);
}

TEST_CASE("the records of a map name their chunks and keep their stored source", "[script][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_script_map");
    const std::string storedOne = "-- opens the gate\nSetMetaBool(\"GATE\", true)";
    const std::string storedTwo = "Print(\"two\")";
    const Bytes codeOne = compile("SetMetaBool(\"GATE\", true)\n");
    const Bytes codeTwo = compile(storedTwo + "\n");
    const Bytes bytes = miniMap({{"c_open_gate", storedOne}, {"d_two", storedTwo}}, {codeOne, codeTwo});
    const std::filesystem::path mapFile = dir / "Mini.omp";
    REQUIRE(file::writeAll(mapFile, ByteSpan(bytes)));
    // the fixture is only worth anything if the reader of the game finds the
    // two records in it
    const Result<map::Map> parsed = map::loadMap(mapFile);
    REQUIRE(parsed);
    REQUIRE(parsed->scripts.size() == 2);
    CHECK(parsed->scripts[0].source == storedOne);

    ScriptExporter exporter;
    const ExportContext context;
    ExportOptions options;
    options.scriptListing = true;
    const std::filesystem::path out = dir / "out";
    const Result<ExportOutput> written = exportOne(exporter, makeAsset(AssetKind::Map, mapFile), options, context, out);
    REQUIRE(written);
    CHECK(written->warnings.empty());
    // two chunks share a folder named after the asset, and each carries the
    // three files of a record that stored its source
    CHECK(namesUnder(out) == std::vector<std::string>{"c_open_gate.lst.txt", "c_open_gate.lua",
                                                      "c_open_gate.stored.lua", "d_two.lst.txt", "d_two.lua",
                                                      "d_two.stored.lua"});
    // several chunks of one asset share a folder named after it
    const std::filesystem::path folder = written->written.front().parent_path();
    CHECK(file::toUtf8(folder.filename()) == "Mini");
    CHECK(textOf(folder / "c_open_gate.stored.lua") == storedOne + "\n");
    CHECK(textOf(folder / "d_two.stored.lua") == storedTwo + "\n");
    const Result<script::LuaChunk> chunk = script::parseChunk(ByteSpan(codeOne));
    REQUIRE(chunk);
    const Result<std::string> decompiled = script::decompile(*chunk);
    REQUIRE(decompiled);
    CHECK(textOf(folder / "c_open_gate.lua") == *decompiled);
    CHECK(textOf(folder / "c_open_gate.lst.txt") == script::disassemble(*chunk));

    removeTree(dir);
}

TEST_CASE("two records of one name land on two files", "[script][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_script_twice");
    const Bytes code = compile("Print(\"one\")\n");
    const Bytes other = compile("Print(\"two\")\n");
    const Bytes bytes = miniMap({{"same", "Print(\"one\")"}, {"same", "Print(\"two\")"}}, {code, other});
    const std::filesystem::path mapFile = dir / "Twice.omp";
    REQUIRE(file::writeAll(mapFile, ByteSpan(bytes)));

    ScriptExporter exporter;
    const ExportContext context;
    const ExportOptions options;
    const std::filesystem::path out = dir / "out";
    const Result<ExportOutput> written = exportOne(exporter, makeAsset(AssetKind::Map, mapFile), options, context, out);
    REQUIRE(written);
    // the second one keeps the number it was found under, and says so
    CHECK(namesUnder(out) ==
          std::vector<std::string>{"same.lua", "same.stored.lua", "same_chunk1.lua", "same_chunk1.stored.lua"});
    REQUIRE(written->warnings.size() == 1);
    CHECK(written->warnings[0].find("same_chunk1") != std::string::npos);
    // each file holds the source of its own record, not one of them twice
    const std::filesystem::path folder = written->written.front().parent_path();
    CHECK(textOf(folder / "same.stored.lua") == "Print(\"one\")\n");
    CHECK(textOf(folder / "same_chunk1.stored.lua") == "Print(\"two\")\n");

    removeTree(dir);
}

TEST_CASE("a chunk the decompiler refuses goes out as a listing under its reason", "[script][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_script_refused");
    const Bytes code = withUnusedOpcode(compile("Print(\"hello\")\n"));
    const std::filesystem::path loose = dir / "broken.luac";
    REQUIRE(file::writeAll(loose, ByteSpan(code)));

    const Result<script::LuaChunk> chunk = script::parseChunk(ByteSpan(code));
    REQUIRE(chunk); // the chunk itself is sound, only its code is not
    const Result<std::string> decompiled = script::decompile(*chunk);
    REQUIRE_FALSE(decompiled);

    ScriptExporter exporter;
    const ExportContext context;
    const ExportOptions options; // no listing asked for: a refusal writes one anyway
    const std::filesystem::path out = dir / "out";
    const Result<ExportOutput> written =
        exportOne(exporter, makeAsset(AssetKind::Script, loose), options, context, out);
    REQUIRE(written);
    REQUIRE(written->written.size() == 1);
    CHECK(file::toUtf8(written->written[0].filename()) == "broken.lst.txt");
    const std::string text = textOf(written->written[0]);
    // the file says why it is a listing, and the listing itself follows whole
    CHECK(text.starts_with("-- the decompiler refused this chunk: "));
    CHECK(text.find(decompiled.error().message) != std::string::npos);
    CHECK(text.find("-- what follows is the byte code listing, not source") != std::string::npos);
    CHECK(text.ends_with(script::disassemble(*chunk)));
    // and the run hears about it as a warning, not as a failure
    REQUIRE(written->warnings.size() == 1);
    CHECK(written->warnings[0].find("byte code listing instead of source") != std::string::npos);

    removeTree(dir);
}

TEST_CASE("a file without byte code says so instead of writing nothing quietly", "[script][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_script_empty");
    const std::filesystem::path loose = dir / "empty.luac";
    REQUIRE(file::writeText(loose, "not a chunk"));

    ScriptExporter exporter;
    const ExportContext context;
    const ExportOptions options;
    const Result<ExportOutput> written =
        exportOne(exporter, makeAsset(AssetKind::Script, loose), options, context, dir / "out");
    REQUIRE(written);
    CHECK(written->written.empty());
    REQUIRE(written->warnings.size() == 1);
    CHECK(written->warnings[0].starts_with("no Lua byte code in "));

    removeTree(dir);
}

TEST_CASE("every script of one map goes out under the name its record carries", "[script][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path mapFile = root / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "SlaveCamp.omp";
    if (!std::filesystem::exists(mapFile)) {
        SKIP("SlaveCamp.omp is not in this installation");
    }
    const Result<map::Map> parsed = map::loadMap(mapFile);
    REQUIRE(parsed);
    REQUIRE(parsed->scripts.size() == 117); // the records of item 25 that carry byte code

    const std::filesystem::path out = makeOutputDir("th_script_slavecamp");
    ScriptExporter exporter;
    ExportContext context;
    context.gameRoot = root;
    ExportOptions options;
    const AssetRef asset = AssetRef::makeRef(AssetKind::Map, mapFile, {}, "SlaveCamp", root);
    const Result<ExportOutput> written = exportOne(exporter, asset, options, context, out);
    REQUIRE(written);
    CHECK(written->warnings.empty());

    // 117 records, all of them with a stored source, and twelve chunks that
    // are no records: the scripts of the map itself and the bodies of its
    // cutscenes, which keep the number they were found under
    size_t sources = 0;
    size_t numbered = 0;
    for (const std::filesystem::path& file : written->written) {
        const std::string name = file::toUtf8(file.filename());
        sources += name.ends_with(".stored.lua") ? 1 : 0;
        numbered += name.starts_with("chunk") ? 1 : 0;
    }
    CHECK(written->written.size() == 117 + 117 + 12);
    CHECK(sources == 117);
    CHECK(numbered == 12);

    // every record of the map is there under its own name, with the source it
    // stores byte for byte
    const std::filesystem::path folder = out / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "map" / "SlaveCamp";
    for (const map::ScriptEntry& entry : parsed->scripts) {
        INFO(entry.name);
        const std::filesystem::path stored = folder / file::fromUtf8(entry.name + ".stored.lua");
        REQUIRE(std::filesystem::exists(stored));
        CHECK(textOf(stored) == entry.source + "\n");
        const Result<script::LuaChunk> chunk = script::parseChunk(ByteSpan(entry.bytecode));
        REQUIRE(chunk);
        const Result<std::string> decompiled = script::decompile(*chunk);
        REQUIRE(decompiled);
        CHECK(textOf(folder / file::fromUtf8(entry.name + ".lua")) == *decompiled);
    }

    removeTree(out);
}

TEST_CASE("the scripts of the quest file go out under the quests that carry them", "[script][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path questFile = root / "Resources" / "System_Quests.spf";
    if (!std::filesystem::exists(questFile)) {
        SKIP("System_Quests.spf is not in this installation");
    }

    const std::filesystem::path out = makeOutputDir("th_script_quests");
    ScriptExporter exporter;
    ExportContext context;
    context.gameRoot = root;
    const ExportOptions options;
    const AssetRef asset = AssetRef::makeRef(AssetKind::Text, questFile, {}, "System_Quests.spf", root);
    const Result<ExportOutput> written = exportOne(exporter, asset, options, context, out);
    REQUIRE(written);
    // the 28 quests of the 82 that carry an OnCompleted script, each with the
    // source the editor stored beside the byte code
    CHECK(written->written.size() == 56);
    const std::vector<std::string> names = namesUnder(out);
    CHECK(names.size() == 56);
    // named after their quests, not numbered: the record is the only thing
    // that names a chunk of this file
    CHECK(std::find(names.begin(), names.end(), "PEASANT_KILLS_20.lua") != names.end());
    CHECK(std::find(names.begin(), names.end(), "D1_MELVIN.lua") != names.end());
    for (const std::string& name : names) {
        INFO(name);
        CHECK_FALSE(name.starts_with("chunk"));
    }

    removeTree(out);
}

TEST_CASE("the loose byte code files go out as source", "[script][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // the catalog leaves these out on purpose - they are the output of an
    // extraction tool lying beside the packs, not files of the game - so they
    // are named here the way a key on a command line names one
    std::vector<AssetRef> assets;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && file::extension(entry.path()) == "luac") {
            assets.push_back(
                AssetRef::makeRef(AssetKind::Script, entry.path(), {}, file::toUtf8(entry.path().filename()), root));
        }
    }
    REQUIRE(assets.size() == 20);

    const std::filesystem::path out = makeOutputDir("th_script_loose");
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    ExporterRegistry registry;
    registry.add(std::make_unique<ScriptExporter>());
    ExportContext context;
    context.gameRoot = root;

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.ok == 20);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);
    // one chunk apiece, so one file apiece, and none of them stores a source
    CHECK(report->totals.files == 20);
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.files.size() == 1);
        CHECK(entry.files[0].ends_with(".lua"));
        CHECK(entry.warnings.empty());
    }

    removeTree(out);
}

TEST_CASE("every chunk of the installation goes out as source", "[.sweep][script][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        const AssetRef ref = catalog->refOf(entry);
        if (entry.kind == AssetKind::Map || entry.kind == AssetKind::Template || entry.kind == AssetKind::Script ||
            (entry.kind == AssetKind::Text && file::extension(ref.file) == "spf")) {
            assets.push_back(ref);
        }
    }
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && file::extension(entry.path()) == "luac") {
            assets.push_back(
                AssetRef::makeRef(AssetKind::Script, entry.path(), {}, file::toUtf8(entry.path().filename()), root));
        }
    }

    const std::filesystem::path out = makeOutputDir("th_script_sweep");
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    ExporterRegistry registry;
    registry.add(std::make_unique<ScriptExporter>());
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);

    size_t sources = 0;
    size_t listings = 0;
    size_t stored = 0;
    size_t refused = 0;
    size_t inSystemPack = 0;
    for (const ExportEntry& entry : report->entries) {
        const bool systemPack = file::toUtf8(entry.asset.file).ends_with("System.psp");
        for (const std::string& written : entry.files) {
            if (written.ends_with(".stored.lua")) {
                ++stored;
            } else if (written.ends_with(".lua")) {
                ++sources;
                inSystemPack += systemPack ? 1 : 0;
            } else if (written.ends_with(".lst.txt")) {
                ++listings;
                inSystemPack += systemPack ? 1 : 0;
            }
        }
        for (const std::string& warning : entry.warnings) {
            refused += warning.find("byte code listing instead of source") != std::string::npos ? 1 : 0;
        }
    }
    // every chunk of the installation: 6 196 on the maps, 1 101 in the entity
    // templates of the packs, 180 in the campaign records of the system pack,
    // 28 in the quest file and the 20 loose files
    CHECK(sources + listings == 7525);
    // one chunk of the game is refused: EVIL_MINIONS_05_B on HalflingMain
    // calls a global whose name had a letter zeroed by hand, which no source
    // spells. It goes out as a listing under its reason, as a warning of the
    // run rather than a failure. The other chunk task 9.3 names, DEBUG on
    // Citadel, decompiles like any other - what it cannot do is come back
    // byte for byte, one of its calls carrying a garbage line number
    CHECK(listings == 1);
    CHECK(refused == 1);
    CHECK(sources == 7524);
    // the source the editor stored, which every chunk but the ones of a map
    // that are no records carries: 4 890 on the maps, 1 101 in the entity
    // templates, 180 in the campaign records and 28 in the quest file
    CHECK(stored == 4890 + 1101 + 180 + 28);

    // the system pack keeps 207 chunks: 27 inside the entity templates the
    // catalog indexes, and 180 in the campaign item, which the catalog now
    // reaches as 135 records of kind script. Nothing of the installation is
    // left without a key
    const Result<Bytes> systemPack = file::readAll(root / "Resources" / "System.psp");
    REQUIRE(systemPack);
    CHECK(script::findChunks(ByteSpan(*systemPack)).size() == 207);
    CHECK(inSystemPack == 207);

    removeTree(out);
}
