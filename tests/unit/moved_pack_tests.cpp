// A pack the window shows with the pictures of an edit session may lay out
// otherwise than the file the catalogue read: every reader that takes the span
// of a catalogue entry finds the record again there. Proven on a copy of the
// system pack whose first texture a step makes four times longer, which moves
// the templates and the scripts of the campaign item behind it.

#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/export/export_job.hpp>
#include <th/export/raw_exporter.hpp>
#include <th/export/script_exporter.hpp>
#include <th/image/loader.hpp>
#include <th/lab/edit_session.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

using namespace th;
using namespace th::test;
using namespace th::exporter;

namespace {

const ProgressCallback kQuiet = [](const JobProgress&) {};
constexpr const char* kSystem = "Resources/System.psp";
constexpr const char* kTexture = "[SYSTEM]TX\\0";

/// The system pack copied into a scratch installation of its own.
std::filesystem::path systemInstallation()
{
    const std::filesystem::path game = gameRootOrSkip();
    const std::filesystem::path root = scratchInstallation("th_moved_pack");
    std::filesystem::copy_file(game / kSystem, root / kSystem, std::filesystem::copy_options::overwrite_existing);
    return root;
}

/// The pack with its first texture given a picture of twice its sides, and
/// the pictures of that session as the window shows them.
std::shared_ptr<const container::Pack> movedPack(const std::filesystem::path& root)
{
    Result<Bytes> bytes = file::readAll(root / kSystem);
    REQUIRE(bytes);
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*bytes), kSystem);
    REQUIRE(session);
    Result<lab::TextureTarget> target = lab::textureTarget(session->file(), kTexture);
    REQUIRE(target);
    auto image = std::make_shared<image::Image>();
    image->format = image::PixelFormat::Rgba8;
    image->width = target->width * 2;
    image->height = target->height * 2;
    image->levels.push_back(image::MipLevel{image->width, image->height,
                                            Bytes(static_cast<size_t>(image->width) * image->height * 4, 0x60)});
    auto picture = std::make_shared<lab::TexturePicture>();
    picture->origin = lab::TexturePicture::Origin::Texture;
    picture->pack = kSystem;
    picture->chunk = "[SYSTEM]TX\\1";
    picture->texture = image;
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(kTexture);
    request.picture = picture;
    REQUIRE(lab::addFormWord(request.form, "size=picture"));
    REQUIRE(session->apply(request));
    Result<Bytes> pictures = lab::sessionPictures(*session);
    REQUIRE(pictures);
    REQUIRE(pictures->size() > session->original().size());
    Result<container::Pack> pack = container::Pack::fromMemory(std::move(*pictures), root / kSystem);
    REQUIRE(pack);
    return std::make_shared<const container::Pack>(std::move(*pack));
}

/// The files one asset goes out as, by name.
std::map<std::string, Bytes> exported(IExporter& exporter, const AssetRef& asset, const ExportContext& context,
                                      const std::filesystem::path& out)
{
    ExportRequest request;
    request.assets = {asset};
    request.options.outputDir = out;
    const ExportPlan plan = planExport(request, context);
    REQUIRE(plan.entries.size() == 1);
    Result<ExportOutput> written =
        exporter.run(asset, plan.entries[0].target, request.options, context, kQuiet, CancelToken{});
    INFO(asset.toString());
    REQUIRE(written);
    std::map<std::string, Bytes> files;
    for (const std::filesystem::path& path : written->written) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        files[file::toUtf8(path.filename())] = std::move(*data);
    }
    return files;
}

} // namespace

TEST_CASE("every record of the catalogue is found again in a pack a step laid out otherwise", "[export][game]")
{
    const std::filesystem::path root = systemInstallation();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    Result<container::Pack> installed = container::Pack::open(root / kSystem);
    REQUIRE(installed);
    const std::shared_ptr<const container::Pack> moved = movedPack(root);
    size_t found = 0;
    size_t shifted = 0;
    size_t scripts = 0;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.file.filename() != "System.psp" || entry.chunk == kTexture) {
            continue;
        }
        INFO(entry.chunk);
        Result<Span> before = project::recordSpanIn(*installed, entry);
        Result<Span> after = project::recordSpanIn(*moved, entry);
        REQUIRE(before);
        REQUIRE(after);
        const ByteSpan a = installed->bytes().subspan(static_cast<size_t>(before->offset), before->size());
        const ByteSpan b = moved->bytes().subspan(static_cast<size_t>(after->offset), after->size());
        CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
        ++found;
        shifted += after->offset != before->offset ? 1 : 0;
        scripts += !project::scriptChunkPath(entry.chunk).empty() && after->offset != before->offset ? 1 : 0;
    }
    CHECK(found > 1000);
    CHECK(shifted > 500);
    CHECK(scripts == 135);
    project::AssetEntry nameless;
    nameless.name = "nameless";
    CHECK_FALSE(project::recordSpanIn(*moved, nameless));
    std::filesystem::remove_all(root);
}

TEST_CASE("a script of the campaign item and a template behind a texture made longer go out as before",
          "[export][game]")
{
    const std::filesystem::path root = systemInstallation();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const AssetRef script = AssetRef::makeRef(AssetKind::Script, root / kSystem, "script:70/92/1/0", "", root);
    const project::AssetEntry* entry = catalog->find(script);
    REQUIRE(entry != nullptr);
    const AssetRef scriptRef = catalog->refOf(*entry);
    const project::AssetEntry* templateEntry = nullptr;
    for (const project::AssetEntry* candidate : catalog->byKind(AssetKind::Template)) {
        templateEntry =
            templateEntry == nullptr || candidate->offset > templateEntry->offset ? candidate : templateEntry;
    }
    REQUIRE(templateEntry != nullptr);
    const AssetRef templateRef = catalog->refOf(*templateEntry);
    ScriptExporter scripts;
    RawExporter raw;
    const auto scriptBefore = exported(scripts, scriptRef, context, root / "before");
    const auto templateBefore = exported(raw, templateRef, context, root / "before");
    packs.show(root / kSystem, movedPack(root));
    CHECK(exported(scripts, scriptRef, context, root / "after") == scriptBefore);
    CHECK(exported(raw, templateRef, context, root / "after") == templateBefore);

    std::filesystem::remove_all(root);
}
