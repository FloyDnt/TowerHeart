#pragma once

#include <th/core/asset.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/project/animation_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/pack_cache.hpp>
#include <th/text/localisation.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace th::exporter {

using th::AssetKind;
using th::AssetRef;

struct ExportOptions
{
    std::filesystem::path outputDir;
    bool overwrite = true;
    bool flipTextures = false;  // first row at the bottom
    bool embedTextures = false; // glTF: textures inside the .glb
    /// Clips a model goes out with: "own" (the ones its record names), "all"
    /// (those plus every shared clip its skeleton plays, matched by bone
    /// names the way the viewer of the application lists them) or "none".
    std::string animations = "own";
    std::string textureFormat = "png";        // png | dds | tga
    u32 textureMip = 0;                       // level a png or a tga is written from, 0 being the base
    std::string modelFormat = "gltf";         // gltf | glb | obj
    std::string audioFormat = "wav";          // wav (decoded PCM) | stored (the payload as it lies)
    std::string videoFormat = "png-sequence"; // png-sequence | mp4
    /// Scripts: a byte code listing beside the source. A chunk the
    /// decompiler refuses goes out as a listing whatever this says.
    bool scriptListing = false;
    /// Maps: side of the square picture the albedo of the landscape is baked
    /// into. glTF holds no per cell atlas with side weights, so the paint of
    /// the terrain is baked on the CPU instead; zero leaves the bake out and
    /// the terrain material without a colour map.
    u32 mapTerrainTexture = 4096;
    /// Maps: an entity that stands somewhere but draws no model becomes an
    /// empty node named after it, beside its row in the entity report.
    bool mapEmptyNodes = false;
    /// Maps: the scripts of a stage of the story (map::stageStates), applied in
    /// order over kExportedState; empty for none. A map that lacks one, or
    /// holds one that is no stage, fails.
    std::vector<std::string> mapStage;
    /// Maps: the meta ints the scripts of mapStage read (map::stageStates).
    map::MetaInts mapInts;
    /// Models and maps: keep the helper boxes of the models (a unit cube about
    /// the origin of a model or a bone, geometry::isHelperBox); left out of a
    /// model that has another mesh when false.
    bool helperBoxes = false;
    /// Maps: the state the structure pieces whose template lists states go
    /// out in where no stage gives them one (0 to 7, the Structure state of
    /// the Map panel).
    int mapStructureState = 0;
    /// Name of the preset applyPreset() last set these fields from, "Custom"
    /// when none ever ran; report.json carries a run's choice under this name.
    std::string preset = "Custom";
};

/// How the written files are spread over the output folder.
enum class ExportLayout
{
    Mirror, // <out>/<pack>/<kind>/<name>
    Flat    // <out>/<name>
};

[[nodiscard]] const char* exportLayoutName(ExportLayout layout);
/// Reads back what exportLayoutName() writes; anything else stays Mirror.
[[nodiscard]] ExportLayout exportLayoutFromName(std::string_view name);

/// Where one asset goes: the folder the layout picked and the base file name
/// without an extension, already safe for any filesystem. An exporter appends
/// its own extension and may write several files side by side.
struct ExportTarget
{
    std::filesystem::path directory;
    std::string baseName;

    /// `directory/baseName` plus `extension`, which may be spelled with or
    /// without the leading dot; an empty extension leaves the name bare.
    [[nodiscard]] std::filesystem::path file(std::string_view extension) const;
};

/// Everything an exporter needs beside the asset itself: where the
/// installation lives, the packs that are already open and the catalog the
/// keys were taken from.
struct ExportContext
{
    std::filesystem::path gameRoot;
    project::PackCache* packs = nullptr; // shared with the caller; may be null
    const project::Catalog* catalog = nullptr;
    /// The template index of the installation, when the caller already holds
    /// one; templateIndex() then hands it over instead of building its own.
    std::shared_ptr<const map::TemplateIndex> templates;

    /// Absolute path of the file an asset key names.
    [[nodiscard]] std::filesystem::path resolve(const AssetRef& asset) const;

    /// Opens a pack through the shared cache when there is one, otherwise
    /// reads it on its own.
    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> openPack(const std::filesystem::path& path) const;

    /// Which pack holds which chunk, built out of the catalog on first use and
    /// kept for the rest of the run. A model names meshes, materials and
    /// pictures that live in other packs, and indexing the whole installation
    /// again for every one of them would cost more than the export. Null
    /// without a catalog.
    [[nodiscard]] const project::ChunkIndex* chunkIndex() const;

    /// The clips of the installation reduced to the bone names they drive,
    /// built out of the catalog on first use and kept for the rest of the run;
    /// what an export of a model with every clip its skeleton plays needs.
    /// Fails without a catalog, or when the packs cannot be read.
    [[nodiscard]] Result<std::shared_ptr<const project::AnimationIndex>> animationIndex() const;

    /// Every object template of the installation and which pack holds which
    /// drawable record: what a map export resolves its entities through. The
    /// one the caller shared, or else built out of the packs of the catalog on
    /// first use and kept for the rest of the run, with a cache file beside
    /// the other caches of the machine, because a cold pass reads every pack
    /// of the installation.
    [[nodiscard]] Result<std::shared_ptr<const map::TemplateIndex>> templateIndex() const;

    /// Every string table of the installation, read out of the packs and the
    /// Language files on first use and kept for the rest of the run. Listing
    /// the text an installation carries and writing it are two passes over
    /// the same tables, and reading all 192 packs twice for them would cost
    /// more than the writing. Needs the game root, not the catalog: the
    /// tables are fields of the packs, not records of them.
    [[nodiscard]] Result<std::shared_ptr<const text::LocalizationIndex>> localizationIndex() const;

private:
    /// Held behind a pointer so that a context stays a plain value the callers
    /// fill member by member; several exporters may reach for the index at
    /// once, and the first one there builds it.
    struct SharedIndex
    {
        std::mutex mutex;
        std::shared_ptr<const project::ChunkIndex> index;
        const project::Catalog* builtFrom = nullptr;
        std::shared_ptr<const project::AnimationIndex> animations;
        const project::Catalog* animationsFrom = nullptr;
        std::shared_ptr<const text::LocalizationIndex> strings;
        std::filesystem::path stringsFrom;
        std::shared_ptr<const map::TemplateIndex> templates;
        const project::Catalog* templatesFrom = nullptr;
        std::unique_ptr<project::PackCache> ownPacks; // when the caller shares none
    };

    mutable std::shared_ptr<SharedIndex> m_index = std::make_shared<SharedIndex>();
};

/// What one exporter produced for one asset.
struct ExportOutput
{
    std::vector<std::filesystem::path> written;
    std::vector<std::string> warnings;
    u64 bytes = 0; // total size of the written files
};

/// One exporter per output family. Exporters are registered at start-up and
/// looked up by the asset kind they accept.
class IExporter
{
public:
    virtual ~IExporter() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    [[nodiscard]] virtual bool accepts(AssetKind kind) const = 0;

    /// Whether this exporter takes that one asset. A kind is the whole answer
    /// for most of them, but `text` covers both the quest file, whose records
    /// carry byte code, and the tables of the installation, which carry none,
    /// so an exporter of one of the two says no to the other rather than
    /// producing a file with nothing in it.
    [[nodiscard]] virtual bool accepts(const AssetRef& asset) const { return accepts(asset.kind); }

    [[nodiscard]] virtual Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                                   const ExportOptions& options, const ExportContext& context,
                                                   const ProgressCallback& progress, const CancelToken& cancel) = 0;
};

class ExporterRegistry
{
public:
    ExporterRegistry() = default;
    ExporterRegistry(ExporterRegistry&&) = default;
    ExporterRegistry& operator=(ExporterRegistry&&) = default;

    void add(std::unique_ptr<IExporter> exporter);
    [[nodiscard]] std::vector<IExporter*> exportersFor(AssetKind kind) const;
    /// The ones that take that asset, which is what a run asks: an exporter
    /// may take only some of the assets of a kind it accepts.
    [[nodiscard]] std::vector<IExporter*> exportersFor(const AssetRef& asset) const;
    [[nodiscard]] const std::vector<std::unique_ptr<IExporter>>& all() const { return m_exporters; }

    /// Exporter of that name, or null. Names are compared as spelled.
    [[nodiscard]] IExporter* find(std::string_view name) const;

private:
    std::vector<std::unique_ptr<IExporter>> m_exporters;
};

/// Every exporter this build carries, in the order they are tried.
[[nodiscard]] ExporterRegistry defaultExporters();

} // namespace th::exporter
