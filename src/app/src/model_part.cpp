#include "model_part.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>
#include <th/project/installation_packs.hpp>

#include <QElapsedTimer>

#include <algorithm>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// A model that lands past what it was built from is read again at most this
/// many times in a row: a source whose stamp cannot be read never stands.
constexpr int kReadsAgain = 2;

/// The key of every texture slot of the material a pack of the installation
/// holds, aligned with its slots; an empty key where a slot names no asset of
/// the catalog.
std::vector<AssetRef> slotRefsOf(const geometry::Material& material, const project::ChunkIndex& index,
                                 const project::Catalog& catalog, const std::filesystem::path& root)
{
    std::vector<AssetRef> refs(material.textures.size());
    for (size_t i = 0; i < material.textures.size(); ++i) {
        const geometry::TextureSlot& texture = material.textures[i];
        if (!texture.resolved) {
            continue;
        }
        const std::filesystem::path* held = index.file(texture.chunk);
        if (held == nullptr) {
            continue;
        }
        const AssetRef key = AssetRef::makeRef(AssetKind::Texture, *held, texture.chunk, texture.name, root);
        if (const project::AssetEntry* entry = catalog.find(key); entry != nullptr) {
            refs[i] = catalog.refOf(*entry);
        }
    }
    return refs;
}

/// The top level of the picture a slot names, scaled for a row of the
/// Material section; none when the slot names nothing that reads.
std::optional<TextureFrame> slotThumbnail(project::PackCache& packs, const project::Catalog& catalog,
                                          const AssetRef& ref)
{
    if (ref.file.empty()) {
        return std::nullopt;
    }
    const project::AssetEntry* entry = catalog.find(ref);
    if (entry == nullptr) {
        return std::nullopt;
    }
    const Result<std::shared_ptr<const container::Pack>> pack = packs.open(entry->file);
    if (!pack) {
        return std::nullopt;
    }
    const container::AssetRecord* record = (*pack)->findRecord(ref.chunk);
    if (record == nullptr) {
        return std::nullopt;
    }
    Result<image::Image> picture = image::loadTexture(*record, (*pack)->bytes());
    if (!picture) {
        log::warning("app", "slot {}: {}", ref.chunk, picture.error().message);
        return std::nullopt;
    }
    // the same composer the texture document draws with,
    // so a cut out map shows its board here as well
    Result<TextureFrame> frame = composeTextureFrame(*picture, 0, 0, TextureChannels::Rgb);
    if (!frame) {
        return std::nullopt;
    }
    return scaleFrame(*frame, kMaterialThumbnailSize);
}

/// Reads the shared clips the match names: one loader per pack the candidates
/// come from; the pack pointer a loader keeps has to stay alive alongside it.
/// Each pack is stamped into `stamps` as the cache hands it out.
class SharedClipReader
{
public:
    SharedClipReader(project::PackCache& packs, const project::AnimationIndex& index, project::SourceStamps& stamps)
        : m_packs(packs), m_index(index), m_stamps(stamps)
    {}

    /// The clip of that signature, or null when its pack or its record does
    /// not read (logged).
    std::shared_ptr<const geometry::Animation> read(const project::AnimationSignature& sig)
    {
        auto opened = m_loaders.find(sig.file);
        if (opened == m_loaders.end()) {
            OpenPack entry;
            const std::filesystem::path& file = m_index.files()[sig.file];
            Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(file, &m_stamps);
            if (pack) {
                entry.pack = *pack;
                entry.loader = std::make_unique<geometry::GeometryLoader>(*entry.pack);
            } else {
                log::warning("animations", "{}: {}", file.string(), pack.error().message);
            }
            opened = m_loaders.emplace(sig.file, std::move(entry)).first;
        }
        if (!opened->second.loader) {
            return nullptr;
        }
        Result<geometry::Animation> clip = opened->second.loader->loadAnimation(sig.chunk);
        if (!clip) {
            log::warning("animations", "{}: {}", sig.chunk, clip.error().message);
            return nullptr;
        }
        return std::make_shared<const geometry::Animation>(std::move(*clip));
    }

private:
    struct OpenPack
    {
        std::shared_ptr<const container::Pack> pack;
        std::unique_ptr<geometry::GeometryLoader> loader;
    };

    project::PackCache& m_packs;
    const project::AnimationIndex& m_index;
    project::SourceStamps& m_stamps;
    std::unordered_map<u32, OpenPack> m_loaders;
};

} // namespace

ModelPart::ModelPart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &ModelPart::onJobFinished);
}

void ModelPart::onJobFinished(quint64 id)
{
    if (id == m_modelJob) {
        adoptModel(id);
    } else if (id == m_matchJob) {
        adoptSharedAnimations(id);
    } else if (id == m_materialJob) {
        adoptMaterial(id);
    } else if (id == m_materialThumbnailJob) {
        adoptMaterialThumbnails(id);
    }
}

void ModelPart::open(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!catalog) {
        m_project.holdForCatalog(ref); // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr) {
        emit modelFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Model) {
        emit modelFailed(
            QStringLiteral("%1 is a %2, not a model")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    if (openKept(*entry)) {
        return;
    }
    emit viewportWanted(); // one viewport, one document: the map that was open lets go
    // the model in view goes now, kept, rather than when the new one lands:
    // nothing of it is shown, picked or edited under the line of the read
    if (m_modelScene) {
        emit modelLeaving();
        keepOpenModel();
        letGo();
    }
    startModelJob(catalog, *entry);
}

void ModelPart::startModelJob(const std::shared_ptr<const project::Catalog>& catalog, const project::AssetEntry& entry,
                              bool again)
{
    m_jobs.cancel(m_modelJob);
    m_jobs.cancel(m_matchJob); // the shared clips of the previous model are stale
    auto slot = std::make_shared<ModelSlot>();
    slot->ref = catalog->refOf(entry);
    slot->again = again;
    slot->helperBoxes = m_helperBoxes;
    m_modelSlot = slot;
    const std::filesystem::path packFile = entry.file;
    m_modelJob = m_jobs.runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(entry.name)),
        [this, catalog, packFile, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            const auto started = std::chrono::steady_clock::now();
            const auto msSince = [](std::chrono::steady_clock::time_point from) {
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            };
            progress(0.05f, "reading the pack");
            // every pack the scene is built from, stamped as it is opened
            project::SourceStamps stamps;
            const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(packFile, &stamps);
            if (!pack) {
                return Status(pack.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            progress(0.25f, "locating the chunks of the installation");
            const std::shared_ptr<const project::ChunkIndex> index = m_project.chunkIndexFor(catalog);
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            slot->times.readMs = msSince(started);
            progress(0.5f, "reading meshes, materials, textures and clips");
            // built per job, so the packs it opens fall back to the cache and
            // its eviction as soon as the model is read
            const project::InstallationPacks source(*index, m_project.packs(), &stamps);
            // through a cache of its own, which keeps the packs the model drew a picture of
            render::PictureCache pictures;
            render::ModelSceneOptions options;
            options.pictures = &pictures;
            Result<render::ModelScene> built = render::loadModelScene(**pack, slot->ref.chunk, &source, options);
            if (!built) {
                return Status(built.error());
            }
            if (!slot->helperBoxes) {
                render::hideHelperBoxes(*built);
            }
            slot->scene = std::make_shared<render::ModelScene>(std::move(*built));
            slot->pictureFiles = pictures.files();
            slot->sources.packs = stamps.take();
            slot->times.buildMs = msSince(started) - slot->times.readMs;
            progress(1.0f, "done");
            return Status::success();
        });
}

void ModelPart::cancelOpen()
{
    m_jobs.cancel(m_modelJob);
    m_modelJob = 0;
    m_modelSlot.reset();
    m_pending = {};
}

void ModelPart::close()
{
    cancelOpen();
    m_jobs.cancel(m_matchJob);
    m_matchJob = 0;
    m_matchSlot.reset();
    m_project.dropHeldAsset();
    if (!m_modelScene) {
        m_animationMatch.clear();
        m_selectedPart = -1;
        return;
    }
    emit modelLeaving();
    letGo();
}

void ModelPart::park()
{
    cancelOpen();
    m_jobs.cancel(m_matchJob);
    m_matchJob = 0;
    m_matchSlot.reset();
    m_project.dropHeldAsset();
    if (!m_modelScene) {
        m_animationMatch.clear();
        m_selectedPart = -1;
        return;
    }
    emit modelLeaving();
    keepOpenModel();
    letGo();
}

void ModelPart::letGo()
{
    m_animationMatch.clear();
    m_selectedPart = -1;
    m_player.setModel(nullptr);
    m_modelScene.reset();
    m_modelRef.reset();
    emit modelClosed();
    emit playbackChanged(); // the frame timer of the viewport stops with it
    refreshMaterial();
}

namespace {

std::string shapeOf(bool helperBoxes)
{
    return helperBoxes ? "helper boxes shown" : "helper boxes hidden";
}

} // namespace

KeptSources ModelPart::sourcesNow(const KeptSources& kept) const
{
    // a model reads its pack as the pack cache hands it out, the pack of its
    // session in place of the file: the document is its own pack
    return restamped(kept, m_project.packs(), Restamp{nullptr, true, shapeOf(m_helperBoxes)});
}

bool ModelPart::sourcesStandNow() const
{
    return m_modelScene && standsNow(m_sources);
}

bool ModelPart::standsNow(const KeptSources& record) const
{
    return m_modelScene && sourcesStand(record, sourcesNow(record));
}

void ModelPart::keepOpenModel()
{
    if (!m_modelScene || !m_modelRef) {
        return;
    }
    // a scene already past what it was built from (a read again was on its
    // way, or the switch of the helper boxes moved) is let go here
    if (!sourcesStandNow()) {
        log::info("model", "{} is not kept: what it was built from changed", m_modelRef->name);
        return;
    }
    KeptSources sources = m_sources;
    auto kept = std::make_unique<KeptModel>();
    kept->scene = m_modelScene;
    kept->ref = *m_modelRef;
    kept->pictureFiles = m_pictureFiles;
    kept->animationMatch = m_animationMatch;
    kept->matched = m_matched;
    kept->sources = sources;
    kept->builtPacks = m_builtPacks;
    const KeptOffer offer{m_modelRef->toString(), std::move(sources), m_modelScene.get(),
                          render::privateBytesOf(*m_modelScene)};
    m_project.kept().keep(offer, std::move(kept));
}

bool ModelPart::openKept(const project::AssetEntry& entry)
{
    const AssetRef ref = m_project.sharedCatalog()->refOf(entry);
    QElapsedTimer compared;
    compared.start();
    const std::unique_ptr<KeptDocument> taken =
        m_project.kept().take(ref.toString(), [this](const KeptSources& kept) { return sourcesNow(kept); });
    auto* kept = dynamic_cast<KeptModel*>(taken.get());
    if (kept == nullptr) {
        return false;
    }
    emit viewportWanted(); // the map that was open lets go
    // the wishes of the tab (m_pending) stay: the model takes them below
    m_jobs.cancel(m_modelJob);
    m_modelJob = 0;
    m_modelSlot.reset();
    if (m_modelScene) {
        emit modelLeaving();
        keepOpenModel();
    }
    m_jobs.cancel(m_matchJob);
    m_matchJob = 0;
    m_modelScene = kept->scene;
    m_modelRef = kept->ref;
    m_pictureFiles = std::move(kept->pictureFiles);
    m_animationMatch = std::move(kept->animationMatch);
    m_matched = kept->matched;
    m_sources = std::move(kept->sources);
    m_builtPacks = kept->builtPacks;
    m_readTimes = ReadTimes{0.0, 0.0, true}; // nothing was read
    log::info("model", "{} back as it was left, without a read; {} sources compared in {} us", ref.name,
              m_sources.packs.size() + 1, compared.nsecsElapsed() / 1000);
    beginShowing();
    emit modelOpened(QString::fromStdString(m_modelRef->name));
    finishShowing();
    return true;
}

void ModelPart::adoptModel(quint64 id)
{
    m_modelJob = 0;
    const std::shared_ptr<ModelSlot> slot = std::move(m_modelSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        if (slot && !slot->again) {
            emit modelCancelled(QString::fromStdString(slot->ref.name)); // its tab waits for nothing now
        }
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->scene) {
        emit modelFailed(info->message.empty() ? QStringLiteral("the model produced nothing")
                                               : QString::fromStdString(info->message));
        return;
    }
    if (readAgainIfPast(slot)) {
        return;
    }
    if (slot->again) {
        // published only while it is still the open model
        if (m_modelScene && m_modelRef == slot->ref) {
            takeScene(slot);
        }
        return;
    }
    if (m_modelScene) {
        // a model that makes way for a model read is offered as a map is
        emit modelLeaving();
        keepOpenModel();
    }
    takeScene(slot);
}

KeptSources ModelPart::recordOf(const ModelSlot& slot) const
{
    KeptSources sources = slot.sources;
    sources.file = m_project.editKey(slot.ref.file);
    if (!sources.packs.empty()) {
        sources.document = sources.packs.front(); // the pack of the model, opened first
    }
    sources.shape = shapeOf(slot.helperBoxes);
    sources.packFiles.clear();
    for (const project::SourceStamp& pack : sources.packs) {
        sources.packFiles.push_back(m_project.editKey(file::fromUtf8(pack.path)));
    }
    return sources;
}

bool ModelPart::readAgainIfPast(const std::shared_ptr<ModelSlot>& slot)
{
    if (slot->again && !(m_modelScene && m_modelRef == slot->ref)) {
        return false; // a read again of a model no longer open is not published
    }
    const KeptSources record = recordOf(*slot);
    if (slot->rereads >= kReadsAgain || sourcesStand(record, sourcesNow(record))) {
        return false;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const project::AssetEntry* entry = catalog ? catalog->find(slot->ref) : nullptr;
    if (entry == nullptr) {
        return false;
    }
    log::info("model", "{} landed past what it was built from: read again", slot->ref.name);
    startModelJob(catalog, *entry, slot->again);
    if (m_modelSlot) {
        m_modelSlot->rereads = slot->rereads + 1;
    }
    return true;
}

void ModelPart::takeScene(const std::shared_ptr<ModelSlot>& slot)
{
    m_modelScene = slot->scene;
    m_modelRef = slot->ref;
    m_pictureFiles = slot->pictureFiles;
    m_readTimes = slot->times;
    m_sources = recordOf(*slot);
    m_builtPacks = m_sources.packs.size();
    m_matched = false;
    // the record's own clips; the shared ones the match job appends carry a share
    m_animationMatch.assign(m_modelScene->animations.size(), -1.0f);
    beginShowing();
    if (slot->again) {
        emit modelReread();
    } else {
        emit modelOpened(QString::fromStdString(m_modelRef->name));
    }
    finishShowing();
}

void ModelPart::beginShowing()
{
    m_selectedPart = -1;
    m_player.setModel(m_modelScene);
}

void ModelPart::finishShowing()
{
    emit playbackChanged();
    if (!m_matched) {
        matchSharedAnimations();
    }
    if (m_pending.part) {
        selectPart(*std::exchange(m_pending.part, std::nullopt));
    } else {
        refreshMaterial(); // the parts of the previous model are gone
    }
    // the panels have rebuilt their lists by now, so the clip lands on a row
    takePendingClip();
}

void ModelPart::takePendingClip()
{
    if (m_pending.clip.empty()) {
        m_pending = {};
        return;
    }
    const int index = m_player.findClip(m_pending.clip);
    if (index < 0 && m_matchJob != 0) {
        return; // the name may be a shared clip; adoptSharedAnimations() retries
    }
    const ModelState pending = std::exchange(m_pending, ModelState{});
    if (index < 0) {
        emit modelFailed(QStringLiteral("no animation %1 in %2")
                             .arg(QString::fromStdString(pending.clip),
                                  QString::fromStdString(m_modelRef ? m_modelRef->name : std::string())));
        return;
    }
    selectAnimation(index);
    if (pending.time && m_player.seek(*pending.time)) {
        emit playbackTimeChanged();
    }
    setPlaying(pending.play);
}

void ModelPart::selectAnimation(int index)
{
    if (m_player.selectedClip() == index) {
        return;
    }
    m_player.selectClip(index);
    emit animationSelected(m_player.selectedClip());
    emit playbackChanged();
    emit playbackTimeChanged();
}

void ModelPart::setPlaying(bool playing)
{
    if (m_player.playing() == playing) {
        return;
    }
    const u64 before = m_player.timeUs();
    m_player.setPlaying(playing);
    emit playbackChanged();
    if (m_player.timeUs() != before) {
        // pressing play at the end of a clip that does not loop rewinds it
        emit playbackTimeChanged();
    }
}

void ModelPart::setLooping(bool looping)
{
    if (m_player.looping() == looping) {
        return;
    }
    m_player.setLooping(looping);
    emit playbackChanged();
}

void ModelPart::setPlaybackSpeed(float speed)
{
    if (m_player.speed() == speed) {
        return;
    }
    m_player.setSpeed(speed);
    emit playbackChanged();
}

void ModelPart::seekFrame(int frame)
{
    if (m_player.seekFrame(static_cast<u32>(std::max(frame, 0)))) {
        emit playbackTimeChanged();
    }
}

void ModelPart::advancePlayback(u64 dtUs)
{
    const bool wasPlaying = m_player.playing();
    if (m_player.advance(dtUs)) {
        emit playbackTimeChanged();
    }
    if (m_player.playing() != wasPlaying) {
        // the end of a clip that does not loop stops the clock by itself
        emit playbackChanged();
    }
}

void ModelPart::playAnimationWhenOpened(const QString& name)
{
    m_pending.clip = name.toStdString();
    m_pending.play = true;
}

void ModelPart::viewWhenOpened(const ModelState& state)
{
    m_pending = state;
}

ModelState ModelPart::view() const
{
    ModelState state;
    if (const geometry::Animation* clip = m_player.current(); clip != nullptr) {
        state.clip = clip->name;
        state.time = m_player.timeUs();
        state.play = m_player.playing();
    }
    if (m_selectedPart >= 0) {
        state.part = m_selectedPart;
    }
    return state;
}

void ModelPart::setPartVisible(int index, bool visible)
{
    if (!m_modelScene || index < 0 || index >= static_cast<int>(m_modelScene->parts.size())) {
        return;
    }
    render::ModelPart& part = m_modelScene->parts[static_cast<size_t>(index)];
    if (part.visible == visible) {
        return;
    }
    part.visible = visible;
    emit modelPartVisibilityChanged(index, visible);
}

void ModelPart::selectPart(int index)
{
    if (!m_modelScene || index < 0 || index >= static_cast<int>(m_modelScene->parts.size())) {
        index = -1;
    }
    if (m_selectedPart == index) {
        return;
    }
    m_selectedPart = index;
    emit modelPartSelected(index);
    refreshMaterial();
}

void ModelPart::selectPartWhenOpened(int index)
{
    if (m_modelScene) {
        selectPart(index);
        return;
    }
    m_pending.part = index;
}

void ModelPart::refreshMaterial()
{
    // a material picked in the browser is the more explicit ask, so it wins
    // over the part the viewport or the part list highlights
    if (const project::AssetEntry* asset = m_project.selected();
        asset != nullptr && asset->kind == AssetKind::Material) {
        openMaterial(asset->chunk, asset->file);
        return;
    }
    if (m_modelScene && m_selectedPart >= 0 && m_selectedPart < static_cast<int>(m_modelScene->parts.size())) {
        const std::string& chunk = m_modelScene->parts[m_selectedPart].materialChunk;
        if (!chunk.empty()) {
            openMaterial(chunk, {});
            return;
        }
    }
    closeMaterial();
}

void ModelPart::openMaterial(const std::string& chunk, const std::filesystem::path& packFile)
{
    if (m_materialChunk == chunk && (m_material || m_materialJob != 0)) {
        return; // the same record is already shown, or already on its way
    }
    closeMaterial();
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!catalog || !m_project.file()) {
        return;
    }
    m_materialChunk = chunk;
    const std::filesystem::path root = m_project.file()->gameRoot;
    auto slot = std::make_shared<MaterialSlot>();
    m_materialSlot = slot;
    m_materialJob = m_jobs.runTracked(
        QStringLiteral("Reading material %1").arg(QString::fromStdString(chunk)),
        [this, catalog, chunk, packFile, root, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            progress(0.1f, "locating the chunks of the installation");
            const std::shared_ptr<const project::ChunkIndex> index = m_project.chunkIndexFor(catalog);
            std::filesystem::path file = packFile;
            if (file.empty()) {
                const std::filesystem::path* found = index->file(chunk);
                if (found == nullptr) {
                    return Status(Error("no pack of the installation holds " + chunk));
                }
                file = *found;
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            progress(0.4f, "reading the pack");
            const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(file);
            if (!pack) {
                return Status(pack.error());
            }
            progress(0.7f, "resolving the texture slots");
            const project::InstallationPacks source(*index, m_project.packs());
            const geometry::GeometryLoader loader(**pack, &source);
            Result<geometry::Material> parsed = loader.loadMaterial(chunk);
            if (!parsed) {
                return Status(parsed.error());
            }

            auto open = std::make_shared<OpenMaterial>();
            open->ref = AssetRef::makeRef(AssetKind::Material, file, chunk, parsed->name, root);
            if (const project::AssetEntry* entry = catalog->find(open->ref); entry != nullptr) {
                open->ref = catalog->refOf(*entry);
            }
            open->slotRefs = slotRefsOf(*parsed, *index, *catalog, root);
            open->material = std::move(*parsed);
            slot->material = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void ModelPart::closeMaterial()
{
    m_jobs.cancel(m_materialJob);
    m_materialJob = 0;
    m_materialSlot.reset();
    m_jobs.cancel(m_materialThumbnailJob);
    m_materialThumbnailJob = 0;
    m_materialThumbnailSlot.reset();
    m_materialChunk.clear();
    m_materialThumbnails.clear();
    if (!m_material) {
        return;
    }
    m_material.reset();
    emit materialChanged();
}

void ModelPart::adoptMaterial(quint64 id)
{
    m_materialJob = 0;
    const std::shared_ptr<MaterialSlot> slot = std::move(m_materialSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->material) {
        // a material the packs do not hold is data, not a broken document
        log::warning("app", "material {}: {}", m_materialChunk, info->message);
        emit statusMessage(QString::fromStdString(info->message), 8000);
        m_materialChunk.clear();
        return;
    }
    m_material = slot->material;
    m_materialThumbnails.assign(m_material->material.textures.size(), TextureFrame{});
    emit materialChanged();
    readMaterialThumbnails();
}

void ModelPart::setHelperBoxes(bool shown)
{
    if (shown != m_helperBoxes) {
        m_helperBoxes = shown;
        readAgain();
    }
}

void ModelPart::readAgain()
{
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const project::AssetEntry* entry = catalog && m_modelRef ? catalog->find(*m_modelRef) : nullptr;
    if (!m_modelScene || entry == nullptr) {
        return;
    }
    m_pending = view();
    startModelJob(catalog, *entry, true);
}

bool ModelPart::drewPicturesOf(const std::string& file) const
{
    return m_modelScene &&
           std::any_of(m_pictureFiles.begin(), m_pictureFiles.end(),
                       [&](const std::filesystem::path& drawn) { return m_project.editKey(drawn) == file; });
}

std::vector<std::string> ModelPart::builtPackFiles() const
{
    const std::vector<std::string>& packs = m_sources.packFiles;
    return std::vector<std::string>(packs.begin(),
                                    packs.begin() + static_cast<std::ptrdiff_t>(std::min(m_builtPacks, packs.size())));
}

bool ModelPart::readsPack(const std::string& file) const
{
    const std::vector<std::string>& packs = m_sources.packFiles;
    return drewPicturesOf(file) || (m_modelScene && std::find(packs.begin(), packs.end(), file) != packs.end());
}

void ModelPart::followFile(const std::string& file)
{
    // a slot of the material set in a session: the record is read again
    if (m_material && !m_material->ref.file.empty() && m_project.editKey(m_material->ref.file) == file &&
        m_project.file()) {
        const std::string chunk = m_material->material.chunk;
        const std::filesystem::path pack = m_project.file()->gameRoot / m_material->ref.file;
        closeMaterial();
        openMaterial(chunk, pack);
        return;
    }
    const bool reads =
        m_material && std::any_of(m_material->slotRefs.begin(), m_material->slotRefs.end(), [&](const AssetRef& ref) {
            return !ref.file.empty() && m_project.editKey(ref.file) == file;
        });
    if (reads) {
        m_jobs.cancel(m_materialThumbnailJob);
        readMaterialThumbnails();
    }
}

void ModelPart::readMaterialThumbnails()
{
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!m_material || !catalog) {
        return;
    }
    const bool anything = std::any_of(m_material->slotRefs.begin(), m_material->slotRefs.end(),
                                      [](const AssetRef& ref) { return !ref.file.empty(); });
    if (!anything) {
        return;
    }
    auto slot = std::make_shared<MaterialThumbnailSlot>();
    slot->material = m_material;
    slot->frames.resize(m_material->material.textures.size());
    m_materialThumbnailSlot = slot;
    m_materialThumbnailJob = m_jobs.runTracked(
        QStringLiteral("Slot thumbnails of %1").arg(QString::fromStdString(m_material->material.name)),
        [this, catalog, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            const size_t count = slot->frames.size();
            for (size_t i = 0; i < count; ++i) {
                if (cancel.cancelled()) {
                    return Status(Error(kCancelledMessage));
                }
                progress(static_cast<float>(i) / static_cast<float>(count), "decoding the top level");
                if (std::optional<TextureFrame> frame =
                        slotThumbnail(m_project.packs(), *catalog, slot->material->slotRefs[i])) {
                    slot->frames[i] = std::move(*frame);
                }
            }
            progress(1.0f, "done");
            return Status::success();
        });
}

void ModelPart::adoptMaterialThumbnails(quint64 id)
{
    m_materialThumbnailJob = 0;
    const std::shared_ptr<MaterialThumbnailSlot> slot = std::move(m_materialThumbnailSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state != JobState::Finished || !slot || slot->material != m_material) {
        return;
    }
    m_materialThumbnails = std::move(slot->frames);
    emit materialThumbnailsChanged();
}

void ModelPart::matchSharedAnimations()
{
    if (!m_modelScene || m_modelScene->skeleton() == nullptr || !m_project.catalog() || !m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const std::filesystem::path cacheFile = m_project.file()->animationIndexCacheFile();
    auto slot = std::make_shared<MatchSlot>();
    slot->scene = m_modelScene;
    m_matchSlot = slot;
    m_matchJob = m_jobs.runTracked(
        QStringLiteral("Matching shared animations"),
        [this, catalog, cacheFile, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            // the index pass owns the first stretch of the bar, reading the
            // matched clips the rest
            const Result<std::shared_ptr<const project::AnimationIndex>> index = m_project.animationIndexFor(
                catalog, cacheFile,
                [&progress](float fraction, const std::string& message) { progress(fraction * 0.7f, message); },
                cancel);
            if (!index) {
                return Status(index.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }

            const geometry::Skeleton* skeleton = slot->scene->skeleton();
            const std::vector<project::AnimationMatch> matches = (*index)->match(*skeleton);
            std::unordered_set<std::string> own;
            for (const std::shared_ptr<const geometry::Animation>& clip : slot->scene->animations) {
                own.insert(clip->chunk);
            }
            project::SourceStamps stamps;
            SharedClipReader reader(m_project.packs(), **index, stamps);
            size_t done = 0;
            for (const project::AnimationMatch& matched : matches) {
                if (cancel.cancelled()) {
                    return Status(Error(kCancelledMessage));
                }
                ++done;
                const project::AnimationSignature& sig = (*index)->clips()[matched.clip];
                if (own.count(sig.chunk) != 0) {
                    continue; // the model names this clip itself
                }
                std::shared_ptr<const geometry::Animation> clip = reader.read(sig);
                if (!clip) {
                    continue;
                }
                slot->clips.push_back(std::move(clip));
                slot->share.push_back(matched.share);
                progress(0.7f + 0.3f * static_cast<float>(done) / static_cast<float>(matches.size()), sig.name);
            }
            slot->packs = stamps.take();
            progress(1.0f, "done");
            return Status::success();
        });
}

void ModelPart::recordClipPacks(const std::vector<project::SourceStamp>& packs)
{
    // the kept model comes back with these clips: a clip of a pack that
    // changed since ends it, as a picture of a pack it drew does
    for (const project::SourceStamp& pack : packs) {
        const bool known = std::any_of(m_sources.packs.begin(), m_sources.packs.end(),
                                       [&pack](const project::SourceStamp& held) { return held.path == pack.path; });
        if (!known) {
            m_sources.packs.push_back(pack);
            m_sources.packFiles.push_back(m_project.editKey(file::fromUtf8(pack.path)));
        }
    }
}

void ModelPart::adoptSharedAnimations(quint64 id)
{
    m_matchJob = 0;
    const std::shared_ptr<MatchSlot> slot = std::move(m_matchSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled || !slot || !m_modelScene || slot->scene != m_modelScene) {
        return; // the model this matching ran for is closed or replaced
    }
    if (info->state == JobState::Failed) {
        emit statusMessage(
            QStringLiteral("Matching shared animations failed: %1").arg(QString::fromStdString(info->message)), 8000);
    } else if (!slot->clips.empty()) {
        for (size_t i = 0; i < slot->clips.size(); ++i) {
            m_modelScene->animations.push_back(slot->clips[i]);
            m_animationMatch.push_back(slot->share[i]);
        }
        recordClipPacks(slot->packs);
        emit sharedAnimationsAdded();
    }
    m_matched = info->state != JobState::Failed;

    // a clip asked for waited for the shared list; the name either landed on
    // a row now or is in no clip this model can play
    takePendingClip();
}

} // namespace th::app
