#include "media_part.hpp"

#include <th/core/file.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>

#include <filesystem>
#include <system_error>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// What a document of a loose file or a record is called: the name of the
/// record, else the name of the file.
std::string documentTitle(const AssetRef& ref, const std::filesystem::path& path)
{
    return ref.name.empty() ? file::toUtf8(path.filename()) : ref.name;
}

} // namespace

MediaPart::MediaPart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &MediaPart::onJobFinished);
}

bool MediaPart::namesSoundFile(const std::filesystem::path& file)
{
    const std::string extension = file::extension(file);
    return extension == "mp3" || extension == "wav";
}

bool MediaPart::namesVideoFile(const std::filesystem::path& file)
{
    return file::extension(file) == "bik";
}

void MediaPart::onJobFinished(quint64 id)
{
    if (id == m_textureJob) {
        adoptTexture(id);
    } else if (id == m_videoJob) {
        adoptVideo(id);
    } else if (id == m_soundJob) {
        adoptSound(id);
    } else if (id == m_actionJob) {
        adoptAction(id);
    }
}

void MediaPart::openTexture(const AssetRef& ref)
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
    const std::filesystem::path shown = m_project.file()->gameRoot / ref.file;
    if (entry == nullptr && !ref.chunk.empty() && m_project.packs().shows(shown)) {
        // a texture added by an edit session: the catalog lists the pack as
        // installed, the pack cache shows it with the pictures of its session
        auto slot = std::make_shared<TextureSlot>();
        slot->ref = ref;
        startTextureJob(slot, shown);
        return;
    }
    if (entry == nullptr) {
        emit textureFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Texture) {
        emit textureFailed(
            QStringLiteral("%1 is a %2, not a picture")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    auto slot = std::make_shared<TextureSlot>();
    slot->ref = catalog->refOf(*entry);
    startTextureJob(slot, entry->file);
}

void MediaPart::followFile(const std::string& file)
{
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!m_texture || !m_textureRef || m_textureRef->chunk.empty() || !catalog ||
        m_project.editKey(m_textureRef->file) != file) {
        return;
    }
    if (m_textureJob != 0 && m_textureSlot && !m_textureSlot->reread) {
        return; // another picture is on its way and replaces this one
    }
    const project::AssetEntry* entry = catalog->find(*m_textureRef);
    const std::filesystem::path shown = m_project.file()->gameRoot / m_textureRef->file;
    if (entry == nullptr && !m_project.packs().shows(shown)) {
        return;
    }
    auto slot = std::make_shared<TextureSlot>();
    slot->ref = *m_textureRef;
    slot->reread = true;
    startTextureJob(slot, entry != nullptr ? entry->file : shown);
}

void MediaPart::startTextureJob(const std::shared_ptr<TextureSlot>& slot, const std::filesystem::path& path)
{
    m_jobs.cancel(m_textureJob);
    m_textureSlot = slot;
    m_textureJob = m_jobs.runTracked(
        QStringLiteral("%1 %2").arg(slot->reread ? QStringLiteral("Reading again") : QStringLiteral("Opening"),
                                    QString::fromStdString(slot->ref.name)),
        [this, path, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            return readTexture(path, *slot, progress, cancel);
        });
}

Status MediaPart::readTexture(const std::filesystem::path& path, TextureSlot& slot,
                              const JobsPart::JobProgress& progress, const CancelToken& cancel)
{
    auto texture = std::make_shared<OpenTexture>();
    if (slot.ref.chunk.empty()) {
        // no chunk: a loose .dds beside the packs, the only place the
        // installation keeps a real DDS file
        progress(0.2f, "reading the file");
        Result<Bytes> data = file::readAll(path);
        if (!data) {
            return Status(data.error());
        }
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        progress(0.6f, "decoding the levels");
        Result<image::Image> decoded = image::decodeDds(*data, file::toUtf8(path.filename()));
        if (!decoded) {
            return Status(decoded.error());
        }
        texture->image = std::move(*decoded);
    } else {
        progress(0.2f, "reading the pack");
        const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(path);
        if (!pack) {
            return Status(pack.error());
        }
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        const container::AssetRecord* record = (*pack)->findRecord(slot.ref.chunk);
        if (record == nullptr) {
            return Status(Error("no record " + slot.ref.chunk + " in " + file::toUtf8(path)));
        }
        progress(0.6f, "decoding the levels");
        Result<image::Image> decoded = image::loadTexture(*record, (*pack)->bytes());
        if (!decoded) {
            return Status(decoded.error());
        }
        texture->image = std::move(*decoded);
        texture->recordClass = record->record.flagText();
        texture->edited = m_project.packs().shows(path);
    }
    slot.texture = std::move(texture);
    progress(1.0f, "done");
    return Status::success();
}

void MediaPart::cancelTexture()
{
    m_jobs.cancel(m_textureJob);
    m_textureJob = 0;
    m_textureSlot.reset();
}

void MediaPart::closeTexture()
{
    cancelTexture();
    if (!m_texture) {
        return;
    }
    emit textureLeaving();
    m_texture.reset();
    m_textureRef.reset();
    emit textureClosed();
}

void MediaPart::adoptTexture(quint64 id)
{
    m_textureJob = 0;
    const std::shared_ptr<TextureSlot> slot = std::move(m_textureSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->texture) {
        emit textureFailed(info->message.empty() ? QStringLiteral("the picture produced nothing")
                                                 : QString::fromStdString(info->message));
        return;
    }
    if (slot->reread) {
        // the record read again: published only while it is still the open one
        if (m_texture && m_textureRef == slot->ref) {
            m_texture = slot->texture;
            emit textureReread();
        }
        return;
    }
    if (m_texture) {
        emit textureLeaving();
    }
    m_texture = slot->texture;
    m_textureRef = slot->ref;
    emit textureOpened(QString::fromStdString(m_textureRef->name));
}

void MediaPart::openSound(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr && !(ref.chunk.empty() && namesSoundFile(ref.file))) {
        if (!catalog) {
            m_project.holdForCatalog(ref); // opened as soon as the catalog arrives
            return;
        }
        emit soundFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry != nullptr && entry->kind != AssetKind::Sound && entry->kind != AssetKind::Voice &&
        entry->kind != AssetKind::Speech) {
        emit soundFailed(
            QStringLiteral("%1 is a %2, not a sound")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    m_jobs.cancel(m_soundJob);
    auto slot = std::make_shared<SoundSlot>();
    slot->ref = entry != nullptr ? catalog->refOf(*entry) : ref;
    m_soundSlot = slot;
    // the catalog stores absolute paths; a key handed in on the command line
    // may spell either one, so a relative path is resolved against the root
    std::filesystem::path path = entry != nullptr ? entry->file : ref.file;
    if (path.is_relative()) {
        path = m_project.file()->gameRoot / path;
    }
    m_soundJob =
        m_jobs.runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(documentTitle(slot->ref, path))),
                          [this, path, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              return readSound(path, *slot, progress, cancel);
                          });
}

Status MediaPart::readSound(const std::filesystem::path& path, SoundSlot& slot, const JobsPart::JobProgress& progress,
                            const CancelToken& cancel)
{
    const std::string title = documentTitle(slot.ref, path);
    auto open = std::make_shared<OpenSound>();
    if (slot.ref.chunk.empty()) {
        progress(0.2f, "reading the file");
        Result<Bytes> data = file::readAll(path);
        if (!data) {
            return Status(data.error());
        }
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        open->byteSize = data->size();
        open->container = audio::containerOf(ByteSpan(*data));
        progress(0.5f, "decoding the samples");
        Result<audio::AudioClip> decoded = audio::decode(ByteSpan(*data), title);
        if (!decoded) {
            return Status(decoded.error());
        }
        open->clip = std::move(*decoded);
    } else {
        progress(0.2f, "reading the pack");
        const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(path);
        if (!pack) {
            return Status(pack.error());
        }
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        const container::AssetRecord* record = (*pack)->findRecord(slot.ref.chunk);
        if (record == nullptr) {
            return Status(Error("no record " + slot.ref.chunk + " in " + file::toUtf8(path)));
        }
        const Result<audio::SoundEffect> effect = audio::soundEffectData(**pack, *record);
        if (!effect) {
            return Status(effect.error());
        }
        open->sourceName = effect->sourceName;
        open->format = effect->format;
        open->extra = effect->extra;
        open->container = effect->container;
        open->recordClass = record->record.flagText();
        open->byteSize = effect->data.size();
        progress(0.5f, "decoding the samples");
        // the span views the pack buffer, which the cache keeps alive
        // for the length of this call; the clip owns its samples
        Result<audio::AudioClip> decoded = audio::decode(effect->data, effect->name.empty() ? title : effect->name);
        if (!decoded) {
            return Status(decoded.error());
        }
        open->clip = std::move(*decoded);
    }
    slot.sound = std::move(open);
    progress(1.0f, "done");
    return Status::success();
}

void MediaPart::cancelSound()
{
    m_jobs.cancel(m_soundJob);
    m_soundJob = 0;
    m_soundSlot.reset();
}

void MediaPart::closeSound()
{
    cancelSound();
    if (!m_sound) {
        return;
    }
    emit soundLeaving();
    m_sound.reset();
    m_soundRef.reset();
    emit soundClosed();
}

void MediaPart::adoptSound(quint64 id)
{
    m_soundJob = 0;
    const std::shared_ptr<SoundSlot> slot = std::move(m_soundSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->sound) {
        emit soundFailed(info->message.empty() ? QStringLiteral("the sound produced no samples")
                                               : QString::fromStdString(info->message));
        return;
    }
    if (m_sound) {
        emit soundLeaving();
    }
    m_sound = slot->sound;
    m_soundRef = slot->ref;
    emit soundOpened(QString::fromStdString(m_sound->clip.name));
}

void MediaPart::openAction(const AssetRef& ref)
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
        emit actionFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Action) {
        emit actionFailed(
            QStringLiteral("%1 is a %2, not a sound action")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    m_jobs.cancel(m_actionJob);
    auto slot = std::make_shared<ActionSlot>();
    slot->ref = catalog->refOf(*entry);
    m_actionSlot = slot;
    ActionRead read;
    read.path = entry->file;
    read.root = m_project.file()->gameRoot;
    read.catalog = catalog;
    // an action is a record of a namespace item, not of the main list: the
    // catalog entry finds it again in the pack as the window shows it
    read.record.chunk = entry->chunk;
    read.record.name = entry->name;
    read.entry = *entry;
    m_actionJob =
        m_jobs.runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(entry->name)),
                          [this, read, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              return readAction(read, *slot, progress, cancel);
                          });
}

Status MediaPart::readAction(ActionRead read, ActionSlot& slot, const JobsPart::JobProgress& progress,
                             const CancelToken& cancel)
{
    progress(0.1f, "reading the pack");
    const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(read.path);
    if (!pack) {
        return Status(pack.error());
    }
    // the pack may be shown with the pictures of an edit session, laid out
    // otherwise than the file the catalog read
    const Result<Span> span = project::recordSpanIn(**pack, read.entry);
    const std::optional<container::Record> parsed =
        span ? container::parseRecord((*pack)->bytes(), *span) : std::nullopt;
    if (!parsed) {
        return Status(
            Error(span ? "no record " + slot.ref.chunk + " in " + file::toUtf8(read.path) : span.error().message));
    }
    read.record.record = *parsed;
    read.record.span = *span;
    Result<effect::Action> action = effect::parseAction((*pack)->bytes(), read.record);
    if (!action) {
        return Status(action.error());
    }
    if (cancel.cancelled()) {
        return Status(Error(kCancelledMessage));
    }
    progress(0.4f, "looking up the sounds");
    exporter::ActionResolver resolver;
    resolver.pack = pack->get();
    // built once per catalog; the sounds of half of the events lie in other packs
    const std::shared_ptr<const project::ChunkIndex> chunks = m_project.chunkIndexFor(read.catalog);
    resolver.chunks = chunks.get();
    resolver.gameRoot = read.root;
    auto open = std::make_shared<OpenAction>();
    open->rows = exporter::actionRows(*action, resolver);
    open->sounds.reserve(open->rows.size());
    for (exporter::ActionEventRow& row : open->rows) {
        std::optional<AssetRef> sound;
        if (row.sound.resolved) {
            const AssetRef key =
                AssetRef::makeRef(AssetKind::Sound, row.sound.path, row.soundChunk, row.soundName, read.root);
            if (const project::AssetEntry* found = read.catalog->find(key)) {
                sound = read.catalog->refOf(*found);
            }
        }
        // a record the index names but the catalog does not list cannot be opened
        row.sound.resolved = sound.has_value();
        open->sounds.push_back(std::move(sound));
    }
    open->action = std::move(*action);
    slot.action = std::move(open);
    progress(1.0f, "done");
    return Status::success();
}

void MediaPart::cancelAction()
{
    m_jobs.cancel(m_actionJob);
    m_actionJob = 0;
    m_actionSlot.reset();
}

void MediaPart::closeAction()
{
    cancelAction();
    if (!m_action) {
        return;
    }
    emit actionLeaving();
    m_action.reset();
    m_actionRef.reset();
    emit actionClosed();
}

void MediaPart::adoptAction(quint64 id)
{
    m_actionJob = 0;
    const std::shared_ptr<ActionSlot> slot = std::move(m_actionSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->action) {
        emit actionFailed(info->message.empty() ? QStringLiteral("the action could not be read")
                                                : QString::fromStdString(info->message));
        return;
    }
    if (m_action) {
        emit actionLeaving();
    }
    m_action = slot->action;
    m_actionRef = slot->ref;
    emit actionOpened(QString::fromStdString(m_action->action.name));
}

void MediaPart::openVideo(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr && !(ref.chunk.empty() && namesVideoFile(ref.file))) {
        if (!catalog) {
            m_project.holdForCatalog(ref); // opened as soon as the catalog arrives
            return;
        }
        emit videoFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry != nullptr && entry->kind != AssetKind::Video) {
        emit videoFailed(
            QStringLiteral("%1 is a %2, not a video")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    m_jobs.cancel(m_videoJob);
    auto slot = std::make_shared<VideoSlot>();
    slot->ref = entry != nullptr ? catalog->refOf(*entry) : ref;
    m_videoSlot = slot;
    std::filesystem::path path = entry != nullptr ? entry->file : ref.file;
    if (path.is_relative()) {
        path = m_project.file()->gameRoot / path;
    }
    m_videoJob =
        m_jobs.runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(documentTitle(slot->ref, path))),
                          [path, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              progress(0.3f, "reading the streams");
                              Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
                              if (!decoder) {
                                  return Status(decoder.error());
                              }
                              if (cancel.cancelled()) {
                                  return Status(Error(kCancelledMessage));
                              }
                              auto open = std::make_shared<OpenVideo>();
                              open->info = (*decoder)->info();
                              open->decoder = std::shared_ptr<video::VideoDecoder>(std::move(*decoder));
                              std::error_code code;
                              const std::uintmax_t size = std::filesystem::file_size(path, code);
                              open->byteSize = code ? 0 : static_cast<u64>(size);
                              slot->video = std::move(open);
                              progress(1.0f, "done");
                              return Status::success();
                          });
}

void MediaPart::cancelVideo()
{
    m_jobs.cancel(m_videoJob);
    m_videoJob = 0;
    m_videoSlot.reset();
}

void MediaPart::closeVideo()
{
    cancelVideo();
    if (!m_video) {
        return;
    }
    emit videoLeaving();
    m_video.reset();
    m_videoRef.reset();
    emit videoClosed();
}

void MediaPart::adoptVideo(quint64 id)
{
    m_videoJob = 0;
    const std::shared_ptr<VideoSlot> slot = std::move(m_videoSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->video) {
        emit videoFailed(info->message.empty() ? QStringLiteral("the video did not open")
                                               : QString::fromStdString(info->message));
        return;
    }
    if (m_video) {
        emit videoLeaving();
    }
    m_video = slot->video;
    m_videoRef = slot->ref;
    emit videoOpened(QString::fromStdString(m_videoRef->name.empty() ? file::toUtf8(m_videoRef->file.filename())
                                                                     : m_videoRef->name));
}

} // namespace th::app
