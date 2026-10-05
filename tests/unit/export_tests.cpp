// The export pipeline: the registry that maps an asset kind to exporters, the
// output layout with its safe file names, the report and its side-car file,
// progress and cancellation. The [game] cases run the raw exporter over the
// installation and are skipped unless TH_GAME_ROOT is set.

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/raw_exporter.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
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
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

AssetRef makeAsset(AssetKind kind, std::string file, std::string chunk, std::string name = {})
{
    AssetRef ref;
    ref.kind = kind;
    ref.file = file::fromUtf8(file);
    ref.chunk = std::move(chunk);
    ref.name = name.empty() ? ref.chunk : std::move(name);
    return ref;
}

/// Writes one text file per asset and counts the calls, so a test can tell
/// which assets an interrupted run got to and which it never started.
class CountingExporter : public IExporter
{
public:
    CountingExporter(std::string name, std::vector<AssetKind> kinds, std::string extension)
        : m_name(std::move(name)), m_kinds(std::move(kinds)), m_extension(std::move(extension))
    {}

    /// Flags this token when the run reaches asset number `at` (counting from
    /// one), the way a user pressing the cancel button would.
    void cancelAt(size_t at, std::shared_ptr<CancelToken> token)
    {
        m_cancelAt = at;
        m_token = std::move(token);
    }

    /// Fails on every asset whose chunk is this one.
    void failOn(std::string chunk) { m_failOn = std::move(chunk); }

    [[nodiscard]] std::string name() const override { return m_name; }

    [[nodiscard]] bool accepts(AssetKind kind) const override
    {
        for (const AssetKind accepted : m_kinds) {
            if (accepted == kind) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override
    {
        (void)options;
        (void)context;
        (void)cancel;
        ++calls;
        seen.push_back(asset.chunk);
        if (progress) {
            progress({0.5f, "halfway"});
        }
        if (!m_failOn.empty() && asset.chunk == m_failOn) {
            return Error("no way to write " + asset.chunk);
        }
        if (m_token && calls == m_cancelAt) {
            m_token->cancel();
        }
        const std::filesystem::path out = target.file(m_extension);
        if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
            return status.error();
        }
        const std::string text = m_name + ":" + asset.chunk;
        if (const Status status = file::writeText(out, text); !status) {
            return status.error();
        }
        ExportOutput output;
        output.written.push_back(out);
        output.bytes = text.size();
        return output;
    }

    size_t calls = 0;
    std::vector<std::string> seen;

private:
    std::string m_name;
    std::vector<AssetKind> m_kinds;
    std::string m_extension;
    size_t m_cancelAt = 0;
    std::shared_ptr<CancelToken> m_token;
    std::string m_failOn;
};

/// The registry owns its exporters, so a test keeps the raw pointer it needs
/// to read the counters back.
CountingExporter* addCounting(ExporterRegistry& registry, std::string name, std::vector<AssetKind> kinds,
                              std::string extension)
{
    auto exporter = std::make_unique<CountingExporter>(std::move(name), std::move(kinds), std::move(extension));
    CountingExporter* raw = exporter.get();
    registry.add(std::move(exporter));
    return raw;
}

ExportRequest makeRequest(std::vector<AssetRef> assets, const std::filesystem::path& outputDir, ExportLayout layout)
{
    ExportRequest request;
    request.assets = std::move(assets);
    request.options.outputDir = outputDir;
    request.layout = layout;
    return request;
}

} // namespace

TEST_CASE("the registry looks exporters up by asset kind", "[export]")
{
    ExporterRegistry registry;
    CountingExporter* pictures = addCounting(registry, "png", {AssetKind::Texture}, "png");
    CountingExporter* both = addCounting(registry, "dds", {AssetKind::Texture, AssetKind::Material}, "dds");
    CountingExporter* models = addCounting(registry, "gltf", {AssetKind::Model}, "gltf");

    // several exporters may take one kind, and they come back in the order
    // they were registered
    const std::vector<IExporter*> forTexture = registry.exportersFor(AssetKind::Texture);
    REQUIRE(forTexture.size() == 2);
    CHECK(forTexture[0] == pictures);
    CHECK(forTexture[1] == both);

    REQUIRE(registry.exportersFor(AssetKind::Model).size() == 1);
    CHECK(registry.exportersFor(AssetKind::Model)[0] == models);
    CHECK(registry.exportersFor(AssetKind::Material).size() == 1);
    CHECK(registry.exportersFor(AssetKind::Sound).empty());
    CHECK(registry.all().size() == 3);

    CHECK(registry.find("dds") == both);
    CHECK(registry.find("obj") == nullptr);

    // the registry this build ships with writes the stored bytes of a record
    const ExporterRegistry shipped = defaultExporters();
    REQUIRE(shipped.find("raw") != nullptr);
    CHECK(shipped.exportersFor(AssetKind::Model).size() == 1);
    // two exporters take a map: its scene, and the byte code of its scripts
    CHECK(shipped.exportersFor(AssetKind::Map).size() == 2);
    // a font is a TrueType file: the raw exporter copies it as it lies
    REQUIRE(shipped.exportersFor(AssetKind::Font).size() == 1);
    CHECK(shipped.exportersFor(AssetKind::Font)[0]->name() == "raw");
    // a window layout goes out as a JSON tree of its controls
    REQUIRE(shipped.exportersFor(AssetKind::Layout).size() == 1);
    CHECK(shipped.exportersFor(AssetKind::Layout)[0]->name() == "layout");
    // two exporters take a template - the record as it lies, and the byte
    // code of the fields that carry any - and each says which assets of the
    // kind are its own
    CHECK(shipped.exportersFor(AssetKind::Template).size() == 2);
    AssetRef quests = makeAsset(AssetKind::Text, "Resources/System_Quests.spf", "");
    REQUIRE(shipped.exportersFor(quests).size() == 1);
    CHECK(shipped.exportersFor(quests)[0]->name() == "script");
    AssetRef table = makeAsset(AssetKind::Text, "Resources/System.psp", "text:82");
    REQUIRE(shipped.exportersFor(table).size() == 1);
    CHECK(shipped.exportersFor(table)[0]->name() == "text");
    // and the file that names the language of an installation is text no
    // exporter claims
    CHECK(shipped.exportersFor(makeAsset(AssetKind::Text, "Language.dat", "")).empty());
}

TEST_CASE("a chunk name becomes a file name every filesystem takes", "[export]")
{
    // the chunk names of the game carry back slashes, brackets and the odd
    // control byte; none of them may reach a path
    CHECK(file::safeFileName("[NS]OBJ\\10") == "[NS]OBJ_10");
    CHECK(file::safeFileName("[4884]0") == "[4884]0");
    CHECK(file::safeFileName("a:b*c?d\"e<f>g|h/i") == "a_b_c_d_e_f_g_h_i");
    CHECK(file::safeFileName(std::string("bell\x07"
                                         "end")) == "bell_end");
    CHECK(file::safeFileName("trailing dots...") == "trailing dots");
    CHECK(file::safeFileName("trailing spaces   ") == "trailing spaces");
    CHECK(file::safeFileName("") == "_");
    CHECK(file::safeFileName("...") == "_");
    // reserved device names stay unusable whatever the extension
    CHECK(file::safeFileName("NUL") == "_NUL");
    CHECK(file::safeFileName("com1.txt") == "_com1.txt");
    CHECK(file::safeFileName("concrete") == "concrete");
    // and a name no filesystem would take whole is cut, not dropped
    const std::string long_ = std::string(400, 'x');
    CHECK(file::safeFileName(long_).size() == 120);
    CHECK(file::safeFileName(long_, 8) == "xxxxxxxx");
}

TEST_CASE("the layout decides where an asset lands", "[export]")
{
    const std::filesystem::path out = file::fromUtf8("D:/out");
    const AssetRef record = makeAsset(AssetKind::Model, "Resources/Character Beetle.prp", "[NS]OBJ\\10", "Beetle");
    const AssetRef loose = makeAsset(AssetKind::Map, "Maps/HeavensPeak.omp", "");

    const ExportTarget mirrored = exportTargetFor(record, out, ExportLayout::Mirror);
    CHECK(file::toUtf8(mirrored.directory) == "D:/out/Character Beetle.prp/model");
    CHECK(mirrored.baseName == "[NS]OBJ_10");
    CHECK(file::toUtf8(mirrored.file("bin")) == "D:/out/Character Beetle.prp/model/[NS]OBJ_10.bin");
    // the dot may be spelled or left out
    CHECK(file::toUtf8(mirrored.file(".bin")) == file::toUtf8(mirrored.file("bin")));
    CHECK(file::toUtf8(mirrored.file("")) == "D:/out/Character Beetle.prp/model/[NS]OBJ_10");

    const ExportTarget flat = exportTargetFor(record, out, ExportLayout::Flat);
    CHECK(file::toUtf8(flat.directory) == "D:/out");
    CHECK(file::toUtf8(flat.file("bin")) == "D:/out/[NS]OBJ_10.bin");

    // an asset that is a file of its own keeps the folder it lies in and is
    // named after the file, there being no chunk to name it after
    const ExportTarget looseTarget = exportTargetFor(loose, out, ExportLayout::Mirror);
    CHECK(file::toUtf8(looseTarget.directory) == "D:/out/Maps/map");
    CHECK(looseTarget.baseName == "HeavensPeak");

    // a file lying in the root of the installation has no folder to mirror, so
    // it goes under one named after itself instead of into a single bucket per
    // kind with every other rootless file
    const AssetRef atRoot = makeAsset(AssetKind::Unknown, "textureset1.map", "");
    const ExportTarget rootTarget = exportTargetFor(atRoot, out, ExportLayout::Mirror);
    CHECK(file::toUtf8(rootTarget.directory) == "D:/out/textureset1.map/unknown");
    CHECK(rootTarget.baseName == "textureset1");

    // and a sound is named after its record, the chunk of a sound naming only
    // its number inside the namespace
    const AssetRef sound =
        makeAsset(AssetKind::Sound, "Resources/Character Beetle.prp", "[FIRE_BEETLE]SFX\0", "beet_hop01");
    const ExportTarget soundTarget = exportTargetFor(sound, out, ExportLayout::Mirror);
    CHECK(file::toUtf8(soundTarget.directory) == "D:/out/Character Beetle.prp/sound");
    CHECK(soundTarget.baseName == "beet_hop01");

    // a key is spelled relative to the installation, but a caller may name a
    // file outright; appending an absolute path to the output folder would
    // throw it away and write over the file the key names
    const AssetRef absolute = makeAsset(AssetKind::Map, "D:/Games/Overlord/Maps/HeavensPeak.omp", "");
    const ExportTarget absoluteTarget = exportTargetFor(absolute, out, ExportLayout::Mirror);
    CHECK(file::toUtf8(absoluteTarget.directory) == "D:/out/Games/Overlord/Maps/map");
    CHECK(absoluteTarget.baseName == "HeavensPeak");
}

TEST_CASE("the plan resolves collisions deterministically, first name kept", "[export]")
{
    const std::filesystem::path out = file::fromUtf8("D:/out");
    const std::vector<AssetRef> assets = {
        makeAsset(AssetKind::Mesh, "Resources/One.prp", "Attack01"),
        makeAsset(AssetKind::Mesh, "Resources/Two.prp", "Attack01"),
        // Windows tells no filesystem, and neither does the plan, that this
        // one differs from the two above
        makeAsset(AssetKind::Mesh, "Resources/Three.prp", "attack01"),
    };
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    request.layout = ExportLayout::Flat;
    const ExportContext context;

    const ExportPlan first = planExport(request, context);
    REQUIRE(first.entries.size() == 3);
    CHECK_FALSE(first.entries[0].renamed);
    CHECK(first.entries[0].target.baseName == "Attack01");
    CHECK(first.entries[1].renamed);
    CHECK(first.entries[2].renamed);
    // the two renamed entries still land on different names
    CHECK(first.entries[1].target.baseName != first.entries[2].target.baseName);
    CHECK(first.collisions == 2);

    // running the very same request again picks the very same suffixes
    const ExportPlan second = planExport(request, context);
    CHECK(second.entries[1].target.baseName == first.entries[1].target.baseName);
    CHECK(second.entries[2].target.baseName == first.entries[2].target.baseName);

    // and the suffix follows the asset, not its slot in the list: the pair
    // reversed still lands the same two names on the same two assets
    ExportRequest reversed = request;
    std::swap(reversed.assets[1], reversed.assets[2]);
    const ExportPlan third = planExport(reversed, context);
    CHECK(third.entries[1].target.baseName == first.entries[2].target.baseName);
    CHECK(third.entries[2].target.baseName == first.entries[1].target.baseName);
}

TEST_CASE("a name too long for the path budget is cut, the collision suffix kept whole", "[export]")
{
    const std::filesystem::path out = file::fromUtf8("D:/" + std::string(200, 'd'));
    const std::string longChunk(400, 'x');
    ExportRequest request;
    request.assets = {makeAsset(AssetKind::Texture, "Resources/One.prp", longChunk),
                      makeAsset(AssetKind::Texture, "Resources/Two.prp", longChunk)};
    request.options.outputDir = out;
    request.layout = ExportLayout::Flat;
    const ExportContext context;

    const ExportPlan plan = planExport(request, context);
    REQUIRE(plan.entries.size() == 2);
    CHECK(plan.collisions == 1);
    for (const ExportPlanEntry& entry : plan.entries) {
        const std::string path = file::toUtf8(entry.target.file(""));
        INFO(path);
        CHECK(path.size() < 260);
        CHECK_FALSE(entry.target.baseName.empty());
    }
    // the renamed one still ends on its own seven character collision suffix
    // ("_" + six hex digits), not on whatever the truncation happened to
    // leave behind
    const std::string& renamedName = plan.entries[1].target.baseName;
    REQUIRE(renamedName.size() >= 7);
    const std::string suffix = renamedName.substr(renamedName.size() - 7);
    CHECK(suffix[0] == '_');
    CHECK(suffix.find_first_not_of("0123456789abcdef", 1) == std::string::npos);
    CHECK(plan.entries[0].target.baseName != plan.entries[1].target.baseName);
}

TEST_CASE("a reserved device name still collides and still renames", "[export]")
{
    const std::filesystem::path out = file::fromUtf8("D:/out");
    ExportRequest request;
    request.assets = {makeAsset(AssetKind::Mesh, "Resources/One.prp", "NUL"),
                      makeAsset(AssetKind::Mesh, "Resources/Two.prp", "NUL")};
    request.options.outputDir = out;
    request.layout = ExportLayout::Flat;
    const ExportContext context;

    const ExportPlan plan = planExport(request, context);
    CHECK(plan.entries[0].target.baseName == "_NUL");
    CHECK(plan.entries[1].renamed);
    CHECK(plan.entries[1].target.baseName != plan.entries[0].target.baseName);
}

TEST_CASE("planning a request touches no file", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_dry_run");
    std::filesystem::remove_all(out); // planExport must not even recreate this
    ExportRequest request;
    request.assets = {makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[1]0")};
    request.options.outputDir = out;
    const ExportContext context;

    const ExportPlan plan = planExport(request, context);
    CHECK(plan.entries.size() == 1);
    CHECK_FALSE(std::filesystem::exists(out));

    const json::Value asJson = planToJson(plan);
    CHECK(asJson.get("collisions").asInt() == 0);
    CHECK(asJson.get("entries").asArray().size() == 1);
}

TEST_CASE("a run writes report.json and reads it back", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_report");
    ExporterRegistry registry;
    CountingExporter* text = addCounting(registry, "text", {AssetKind::Model, AssetKind::Texture}, "txt");
    text->failOn("[3]0");

    const std::vector<AssetRef> assets = {
        makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[1]0", "Beetle"),
        makeAsset(AssetKind::Texture, "Resources/Beetle.prp", "[2]0", "Beetle skin"),
        makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[3]0", "Broken"),
        makeAsset(AssetKind::Sound, "Resources/Beetle.prp", "[4]0", "Chirp"),
    };
    const ExportContext context;
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, ExportLayout::Mirror), registry, context);
    REQUIRE(report);
    CHECK(text->calls == 3); // the sound has no exporter, so none was called

    CHECK(report->totals.assets == 4);
    CHECK(report->totals.ok == 2);
    CHECK(report->totals.failed == 1);
    CHECK(report->totals.skipped == 1);
    CHECK(report->totals.notRun == 0);
    CHECK(report->totals.files == 2);
    CHECK_FALSE(report->cancelled);
    REQUIRE(report->entries.size() == 4);
    CHECK(report->entries[0].status == ExportStatus::Ok);
    CHECK(report->entries[0].files.size() == 1);
    CHECK(report->entries[0].files[0] == "Beetle.prp/model/[1]0.txt");
    CHECK(report->entries[0].exporters == std::vector<std::string>{"text"});
    CHECK(report->entries[2].status == ExportStatus::Failed);
    CHECK(report->entries[2].message == "no way to write [3]0");
    CHECK(report->entries[2].files.empty());
    // an asset of a kind nothing takes yet is named, with the task that will
    CHECK(report->entries[3].status == ExportStatus::Skipped);
    CHECK(report->entries[3].message == "no exporter for sound (planned: 10.7)");

    // the file itself, parsed back by our own reader
    const std::filesystem::path reportFile = report->reportFile();
    CHECK(file::toUtf8(reportFile) == file::toUtf8(out / "report.json"));
    REQUIRE(std::filesystem::exists(reportFile));
    const Result<Bytes> raw = file::readAll(reportFile);
    REQUIRE(raw);
    const Result<json::Value> parsed = json::parse(std::string(raw->begin(), raw->end()));
    REQUIRE(parsed);
    CHECK(parsed->get("tool").asString() == "TowerHeart");
    CHECK(parsed->get("layout").asString() == "mirror");
    CHECK(parsed->get("options").get("textureFormat").asString() == "png");
    CHECK(parsed->get("options").get("animations").asString() == "own");
    CHECK_FALSE(parsed->get("startedAt").asString().empty());
    CHECK_FALSE(parsed->get("finishedAt").asString().empty());

    const Result<ExportReport> readBack = reportFromJson(*parsed);
    REQUIRE(readBack);
    CHECK(file::toUtf8(readBack->outputDir) == file::toUtf8(report->outputDir));
    CHECK(readBack->layout == report->layout);
    CHECK(readBack->cancelled == report->cancelled);
    CHECK(readBack->startedAt == report->startedAt);
    CHECK(readBack->totals.assets == report->totals.assets);
    CHECK(readBack->totals.ok == report->totals.ok);
    CHECK(readBack->totals.failed == report->totals.failed);
    CHECK(readBack->totals.skipped == report->totals.skipped);
    CHECK(readBack->totals.bytes == report->totals.bytes);
    REQUIRE(readBack->entries.size() == report->entries.size());
    for (size_t i = 0; i < readBack->entries.size(); ++i) {
        const ExportEntry& before = report->entries[i];
        const ExportEntry& after = readBack->entries[i];
        CHECK(after.asset == before.asset);
        CHECK(after.asset.name == before.asset.name);
        CHECK(after.kind == before.kind);
        CHECK(after.status == before.status);
        CHECK(after.files == before.files);
        CHECK(after.bytes == before.bytes);
        CHECK(after.message == before.message);
    }

    // something the reader must not take for a report
    CHECK_FALSE(reportFromJson(json::Value("nonsense")));
    std::filesystem::remove_all(out);
}

TEST_CASE("every exporter of a kind writes, and the flat layout drops the folders", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_flat");
    ExporterRegistry registry;
    CountingExporter* first = addCounting(registry, "one", {AssetKind::Model}, "one");
    CountingExporter* second = addCounting(registry, "two", {AssetKind::Model}, "two");

    const std::vector<AssetRef> assets = {makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[1]0"),
                                          makeAsset(AssetKind::Model, "Resources/Tower.prp", "[2]0")};
    const ExportContext context;
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, ExportLayout::Flat), registry, context);
    REQUIRE(report);
    CHECK(first->calls == 2);
    CHECK(second->calls == 2);
    CHECK(report->totals.ok == 2);
    CHECK(report->totals.files == 4);
    REQUIRE(report->entries.size() == 2);
    CHECK(report->entries[0].exporters == std::vector<std::string>{"one", "two"});
    CHECK(report->entries[0].files == std::vector<std::string>{"[1]0.one", "[1]0.two"});
    // flat means flat: two packs, one folder
    CHECK(std::filesystem::exists(out / "[1]0.one"));
    CHECK(std::filesystem::exists(out / "[2]0.two"));
    std::filesystem::remove_all(out);
}

TEST_CASE("a stopped run starts no further asset and says it was stopped", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_cancel");
    ExporterRegistry registry;
    CountingExporter* text = addCounting(registry, "text", {AssetKind::Model}, "txt");
    auto cancel = std::make_shared<CancelToken>();
    text->cancelAt(3, cancel);

    std::vector<AssetRef> assets;
    for (int i = 0; i < 10; ++i) {
        assets.push_back(makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[" + std::to_string(i) + "]0"));
    }
    const ExportContext context;
    const Result<ExportReport> report =
        exportAssets(makeRequest(assets, out, ExportLayout::Mirror), registry, context, {}, cancel.get());
    REQUIRE(report);

    // the third asset finished, the fourth never started
    CHECK(text->calls == 3);
    CHECK(text->seen.back() == "[2]0");
    CHECK(report->cancelled);
    CHECK(report->entries.size() == 3);
    CHECK(report->totals.assets == 10);
    CHECK(report->totals.ok == 3);
    CHECK(report->totals.notRun == 7);
    // and the file on disk says the same
    const Result<Bytes> raw = file::readAll(report->reportFile());
    REQUIRE(raw);
    const Result<json::Value> parsed = json::parse(std::string(raw->begin(), raw->end()));
    REQUIRE(parsed);
    CHECK(parsed->get("cancelled").asBool());
    CHECK(parsed->get("totals").get("notRun").asInt() == 7);

    // a token already flagged when the run starts writes a report and no file
    const std::filesystem::path second = makeOutputDir("th_export_cancel2");
    auto flagged = std::make_shared<CancelToken>();
    flagged->cancel();
    const Result<ExportReport> none =
        exportAssets(makeRequest(assets, second, ExportLayout::Mirror), registry, context, {}, flagged.get());
    REQUIRE(none);
    CHECK(none->cancelled);
    CHECK(none->entries.empty());
    CHECK(none->totals.notRun == 10);
    CHECK(text->calls == 3);
    std::filesystem::remove_all(out);
    std::filesystem::remove_all(second);
}

TEST_CASE("progress never goes backwards and ends at the top", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_progress");
    ExporterRegistry registry;
    addCounting(registry, "one", {AssetKind::Model}, "one");
    addCounting(registry, "two", {AssetKind::Model}, "two");

    std::vector<AssetRef> assets;
    for (int i = 0; i < 12; ++i) {
        // a kind with no exporter every fourth asset: a skipped one still moves the bar
        const AssetKind kind = i % 4 == 3 ? AssetKind::Map : AssetKind::Model;
        assets.push_back(makeAsset(kind, "Resources/Beetle.prp", "[" + std::to_string(i) + "]0"));
    }
    std::vector<float> fractions;
    std::vector<std::string> messages;
    const ProgressCallback progress = [&fractions, &messages](const JobProgress& step) {
        fractions.push_back(step.fraction);
        messages.push_back(step.message);
    };
    const ExportContext context;
    const Result<ExportReport> report =
        exportAssets(makeRequest(assets, out, ExportLayout::Mirror), registry, context, progress);
    REQUIRE(report);
    REQUIRE(fractions.size() >= assets.size());
    for (size_t i = 1; i < fractions.size(); ++i) {
        INFO("step " << i << " of " << fractions.size());
        CHECK(fractions[i] >= fractions[i - 1]);
    }
    CHECK(fractions.front() == 0.0f);
    CHECK(fractions.back() == 1.0f);
    // and the message names the asset being written
    CHECK(messages.front() == "[0]0");
    CHECK(messages.back() == "[11]0");
    std::filesystem::remove_all(out);
}

TEST_CASE("a run on the job system reports the same as one on the caller's thread", "[export]")
{
    const std::filesystem::path out = makeOutputDir("th_export_job");
    ExporterRegistry registry;
    addCounting(registry, "text", {AssetKind::Model}, "txt");
    std::vector<AssetRef> assets;
    for (int i = 0; i < 20; ++i) {
        assets.push_back(makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[" + std::to_string(i) + "]0"));
    }
    std::atomic<int> steps{0};
    const ProgressCallback progress = [&steps](const JobProgress&) { ++steps; };

    JobSystem jobs(1);
    const ExportContext context;
    auto cancel = std::make_shared<CancelToken>();
    std::future<Result<ExportReport>> pending =
        submitExport(jobs, makeRequest(assets, out, ExportLayout::Mirror), registry, context, progress, cancel);
    const Result<ExportReport> report = pending.get();
    REQUIRE(report);
    CHECK(report->totals.ok == 20);
    CHECK(report->totals.files == 20);
    CHECK(steps.load() > 0);
    CHECK(std::filesystem::exists(report->reportFile()));
    std::filesystem::remove_all(out);
}

TEST_CASE("an export without an output folder refuses instead of guessing", "[export]")
{
    const ExporterRegistry registry = defaultExporters();
    const ExportContext context;
    ExportRequest request;
    request.assets.push_back(makeAsset(AssetKind::Model, "Resources/Beetle.prp", "[1]0"));
    const Result<ExportReport> report = exportAssets(request, registry, context);
    CHECK_FALSE(report);
}

TEST_CASE("a context given a template index hands it back instead of building one of its own", "[export]")
{
    // no packs and no catalog: a cold build would need both (templateIndex()
    // without a shared index errors out on a null catalog), so getting the
    // very index back proves nothing was built from scratch for it
    const Result<map::TemplateIndex> empty = map::TemplateIndex::build({});
    REQUIRE(empty);
    const auto shared = std::make_shared<const map::TemplateIndex>(std::move(*empty));

    ExportContext context;
    context.templates = shared;
    const Result<std::shared_ptr<const map::TemplateIndex>> got = context.templateIndex();
    REQUIRE(got);
    CHECK(got->get() == shared.get());

    // asked twice, still the same object - no per-call rebuild either
    const Result<std::shared_ptr<const map::TemplateIndex>> second = context.templateIndex();
    REQUIRE(second);
    CHECK(second->get() == shared.get());
}

TEST_CASE("the raw exporter writes the stored bytes of a hundred assets", "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // a hundred assets spread over as many kinds as the installation offers,
    // taken round robin so no single pack carries them all; pictures, models,
    // sounds, byte code, window layouts and sound actions are left out, they
    // have exporters of their own now
    std::map<AssetKind, std::vector<const project::AssetEntry*>> byKind;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Texture || asset.kind == AssetKind::Model || asset.kind == AssetKind::Sound ||
            asset.kind == AssetKind::Voice || asset.kind == AssetKind::Script || asset.kind == AssetKind::Layout ||
            asset.kind == AssetKind::Action || asset.chunk.empty()) {
            continue;
        }
        if (byKind[asset.kind].size() < 20) {
            byKind[asset.kind].push_back(&asset);
        }
    }
    std::vector<AssetRef> assets;
    std::map<std::string, u64> expectedSize; // asset key -> bytes of the record
    for (size_t round = 0; assets.size() < 100; ++round) {
        bool any = false;
        for (const auto& [kind, entries] : byKind) {
            if (round >= entries.size() || assets.size() >= 100) {
                continue;
            }
            any = true;
            const project::AssetEntry& entry = *entries[round];
            assets.push_back(catalog->refOf(entry));
            expectedSize[assets.back().toString()] = entry.size;
        }
        if (!any) {
            break;
        }
    }
    REQUIRE(assets.size() == 100);

    const std::filesystem::path out = makeOutputDir("th_export_game_raw");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    // the raw exporter alone: a picture would otherwise go out as an image
    // file, whose length has nothing to do with the record it came from
    ExporterRegistry registry;
    registry.add(std::make_unique<RawExporter>());
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, ExportLayout::Mirror), registry, context);
    REQUIRE(report);
    CHECK(report->totals.assets == 100);
    CHECK(report->totals.ok == 100);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);
    CHECK(report->totals.files == 100);
    REQUIRE(report->entries.size() == 100);

    size_t files = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(out)) {
        if (entry.is_regular_file() && entry.path().filename() != file::fromUtf8(kReportFileName)) {
            ++files;
        }
    }
    CHECK(files == 100);

    // every file is exactly as long as the record the catalog indexed
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        REQUIRE(entry.files.size() == 1);
        const std::filesystem::path written = out / file::fromUtf8(entry.files[0]);
        REQUIRE(std::filesystem::exists(written));
        CHECK(std::filesystem::file_size(written) == expectedSize[entry.asset.toString()]);
        CHECK(entry.bytes == expectedSize[entry.asset.toString()]);
    }

    // and the same numbers come back out of the file
    const Result<Bytes> raw = file::readAll(report->reportFile());
    REQUIRE(raw);
    const Result<json::Value> parsed = json::parse(std::string(raw->begin(), raw->end()));
    REQUIRE(parsed);
    const Result<ExportReport> readBack = reportFromJson(*parsed);
    REQUIRE(readBack);
    CHECK(readBack->entries.size() == 100);
    size_t ok = 0;
    for (const ExportEntry& entry : readBack->entries) {
        ok += entry.status == ExportStatus::Ok ? 1 : 0;
    }
    CHECK(ok == 100);
    std::filesystem::remove_all(out);
}

TEST_CASE("kinds without an exporter are reported, not raised", "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // the file that names the language of an installation - a `text` asset
    // the exporters of the text leave alone, since it carries neither a
    // table nor byte code
    std::vector<AssetRef> assets;
    for (const AssetKind kind : {AssetKind::Text}) {
        size_t taken = 0;
        for (const project::AssetEntry& asset : catalog->assets()) {
            const AssetRef ref = catalog->refOf(asset);
            if (asset.kind == kind && taken < 3 && file::extension(ref.file) != "spf") {
                assets.push_back(ref);
                ++taken;
            }
        }
        INFO(assetKindName(kind));
        CHECK(taken > 0);
    }
    REQUIRE(assets.size() == 3);

    const std::filesystem::path out = makeOutputDir("th_export_game_skipped");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = defaultExporters();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, ExportLayout::Mirror), registry, context);
    REQUIRE(report);
    CHECK(report->totals.skipped == assets.size());
    CHECK(report->totals.ok == 0);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.files == 0);
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        CHECK(entry.status == ExportStatus::Skipped);
        CHECK(entry.message.starts_with("no exporter for "));
        // and no task of the plan is promised for either of them
        CHECK(entry.message.find("planned: 10.") == std::string::npos);
    }
    // nothing but the report was written
    CHECK(std::filesystem::exists(report->reportFile()));
    size_t files = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(out)) {
        files += entry.is_regular_file() ? 1 : 0;
    }
    CHECK(files == 1);
    std::filesystem::remove_all(out);
}

TEST_CASE("planning every asset of the installation names no invalid path and resolves every collision",
          "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        assets.push_back(catalog->refOf(entry));
    }
    REQUIRE(assets.size() == 67404); // the installation this was measured against; a game update moves this

    const std::filesystem::path out = file::fromUtf8("D:/out");
    ExportContext context;
    context.gameRoot = root;
    context.catalog = &*catalog;

    for (const ExportLayout layout : {ExportLayout::Mirror, ExportLayout::Flat}) {
        ExportRequest request;
        request.assets = assets;
        request.options.outputDir = out;
        request.layout = layout;

        const ExportPlan plan = planExport(request, context);
        REQUIRE(plan.entries.size() == assets.size());

        // every path the plan hands out is unique once compared the way
        // Windows compares them, short enough for MAX_PATH, and carries no
        // empty component
        std::unordered_map<std::string, size_t> seen;
        size_t longest = 0;
        for (const ExportPlanEntry& entry : plan.entries) {
            const std::string path = file::toUtf8(entry.target.file(""));
            INFO(path);
            CHECK_FALSE(entry.target.baseName.empty());
            CHECK(path.size() < 260);
            longest = std::max(longest, path.size());
            const std::string key = str::toLower(path);
            const auto [it, inserted] = seen.emplace(key, seen.size());
            CHECK(inserted);
            (void)it;
        }
        // Mirror's longest path measured 104 characters, Flat's 56, both
        // against an output folder far shorter than most real ones
        CHECK(longest < 260);
    }

    // the two layouts land on very different numbers of collisions - Mirror
    // keeps every pack in its own folder, so next to nothing collides there;
    // Flat throws every namespace into one folder, where the same chunk name
    // recurs constantly
    ExportRequest mirrorRequest;
    mirrorRequest.assets = assets;
    mirrorRequest.options.outputDir = out;
    mirrorRequest.layout = ExportLayout::Mirror;
    // the 117 sound records that share the display name of another record of
    // their own pack, and the window layout the patch pack holds twice under
    // one name (P2MultiPlayerScore)
    CHECK(planExport(mirrorRequest, context).collisions == 118);

    ExportRequest flatRequest;
    flatRequest.assets = assets;
    flatRequest.options.outputDir = out;
    flatRequest.layout = ExportLayout::Flat;
    // 72 of them are window layouts: the 69 windows the patch redefines under
    // the names of the base pack, the doubled one, and two names met elsewhere
    CHECK(planExport(flatRequest, context).collisions == 19934);
}
