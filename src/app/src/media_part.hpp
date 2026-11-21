#pragma once

#include "project_part.hpp"

#include <th/audio/audio.hpp>
#include <th/container/pack.hpp>
#include <th/core/asset.hpp>
#include <th/export/action_playback.hpp>
#include <th/image/image.hpp>
#include <th/video/video.hpp>

#include <QObject>
#include <QString>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace th::app {

/// The documents of a picture, a sound, a sound action and a video: each read
/// on a worker (a row in Jobs) from a record of a pack or a loose file, held
/// while the document shows it, and published with its opened() signal. A part
/// of AppContext.
class MediaPart : public QObject
{
    Q_OBJECT
public:
    /// The picture the texture document holds, plus what only the record
    /// around it knows.
    struct OpenTexture
    {
        image::Image image;
        std::string recordClass; // "(61,0,65,0)"; empty for a loose .dds
        /// The picture is the one the edit session of its pack holds, not the
        /// one installed.
        bool edited = false;
    };

    /// The decoded clip the sound document holds, plus what the record around
    /// it says. The record fields stay empty for a loose file, which carries
    /// nothing but the audio.
    struct OpenSound
    {
        audio::AudioClip clip;
        std::string sourceName; // field 100, the file the sound was imported from
        std::optional<i32> format;
        std::optional<i32> extra;
        audio::Container container = audio::Container::Unknown;
        std::string recordClass; // "(0,0,161,0)"; empty for a loose file
        u64 byteSize = 0;        // the stored audio file, before decoding
    };

    /// A sound action and the rows the player lists for it. A sound lies in
    /// the pack of the action for about half of the events of the game and in
    /// another pack for the rest, so each is looked up in the pack first and
    /// then in the chunk index of the installation.
    struct OpenAction
    {
        effect::Action action;
        std::vector<exporter::ActionEventRow> rows;
        /// The catalog key of the sound of each row; empty where the sound is
        /// not in the installation.
        std::vector<std::optional<AssetRef>> sounds;
    };

    /// The decoder of the open video and what the file says about itself.
    /// Unlike a clip this is not read again and again: the player takes the
    /// decoder onto its own thread and is the only thing that touches it.
    struct OpenVideo
    {
        std::shared_ptr<video::VideoDecoder> decoder;
        video::VideoInfo info;
        u64 byteSize = 0;
    };

    MediaPart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    /// Reads the picture into an Image on the worker pool and publishes it
    /// with textureOpened(). Both a record of a picture class and a loose
    /// .dds file next to the packs land here.
    void openTexture(const AssetRef& ref);
    /// Reads the open picture again when it lies in `file` (a path below the
    /// game root), and publishes it with textureReread(): a step of the
    /// session of its pack may have given it new levels.
    void followFile(const std::string& file);
    void closeTexture();
    /// Drops the picture on its way, if one is: the open picture stays.
    void cancelTexture();
    /// The open picture, or null. Shared: the document reads it while the
    /// next one is already being read on a worker.
    [[nodiscard]] const std::shared_ptr<const OpenTexture>& texture() const { return m_texture; }
    [[nodiscard]] const std::optional<AssetRef>& textureRef() const { return m_textureRef; }

    /// Decodes the sound into PCM on the worker pool (a row in Jobs) and
    /// publishes it with soundOpened(). A record of a pack and a loose
    /// .mp3 / .wav both land here; the longest clip of the installation runs
    /// 189 seconds, which is why the UI thread never does this.
    void openSound(const AssetRef& ref);
    void closeSound();
    void cancelSound();
    /// The open sound, or null. Shared: the player reads its samples on the
    /// audio thread while the next one is already being decoded.
    [[nodiscard]] const std::shared_ptr<const OpenSound>& sound() const { return m_sound; }
    [[nodiscard]] const std::optional<AssetRef>& soundRef() const { return m_soundRef; }

    /// Reads the action record on the worker pool (a row in Jobs) and
    /// publishes it with actionOpened(); the sound document lists it.
    void openAction(const AssetRef& ref);
    void closeAction();
    void cancelAction();
    [[nodiscard]] const std::shared_ptr<const OpenAction>& action() const { return m_action; }
    [[nodiscard]] const std::optional<AssetRef>& actionRef() const { return m_actionRef; }

    /// Opens the video on the worker pool (a row in Jobs) and publishes it
    /// with videoOpened(); opening reads the streams of the container, which
    /// is why the UI thread does not do it. Only a loose .bik lands here, the
    /// packs of the game carry no video.
    void openVideo(const AssetRef& ref);
    void closeVideo();
    void cancelVideo();
    [[nodiscard]] const std::shared_ptr<const OpenVideo>& video() const { return m_video; }
    [[nodiscard]] const std::optional<AssetRef>& videoRef() const { return m_videoRef; }

    /// A key with no chunk that names an audio file, or a video file. A loose
    /// .wav is no content kind of the catalog, so such a key is opened from
    /// the path it carries rather than looked up.
    [[nodiscard]] static bool namesSoundFile(const std::filesystem::path& file);
    [[nodiscard]] static bool namesVideoFile(const std::filesystem::path& file);

signals:
    /// Each document of the part is about to be closed or replaced by another
    /// one, its document still the one it showed.
    void textureLeaving();
    void soundLeaving();
    void actionLeaving();
    void videoLeaving();
    void textureOpened(const QString& name);
    /// The open picture was read again, the same record: the document keeps
    /// how it shows it.
    void textureReread();
    void textureClosed();
    void textureFailed(const QString& message);
    void soundOpened(const QString& name);
    void soundClosed();
    void soundFailed(const QString& message);
    void actionOpened(const QString& name);
    void actionClosed();
    void actionFailed(const QString& message);
    void videoOpened(const QString& name);
    void videoClosed();
    void videoFailed(const QString& message);

private:
    /// Result slots of the jobs, read on the UI thread after the job reports
    /// itself finished.
    struct TextureSlot
    {
        std::shared_ptr<OpenTexture> texture;
        AssetRef ref;
        bool reread = false; // the open picture read again
    };

    struct SoundSlot
    {
        std::shared_ptr<OpenSound> sound;
        AssetRef ref;
    };

    struct ActionSlot
    {
        std::shared_ptr<OpenAction> action;
        AssetRef ref;
    };

    struct VideoSlot
    {
        std::shared_ptr<OpenVideo> video;
        AssetRef ref;
    };

    /// What the action job reads: the record where the catalog found it, in
    /// its pack, and the catalog the sounds of its events are looked up in.
    struct ActionRead
    {
        std::filesystem::path path;
        std::filesystem::path root;
        std::shared_ptr<const project::Catalog> catalog;
        project::AssetEntry entry; // found again in the pack as the window shows it
        container::AssetRecord record;
    };

    void onJobFinished(quint64 id);
    /// The job that reads the picture of `ref` at `path` into `slot`.
    void startTextureJob(const std::shared_ptr<TextureSlot>& slot, const std::filesystem::path& path);
    /// The work of the jobs on the worker, each into its slot.
    Status readTexture(const std::filesystem::path& path, TextureSlot& slot, const JobsPart::JobProgress& progress,
                       const CancelToken& cancel);
    Status readSound(const std::filesystem::path& path, SoundSlot& slot, const JobsPart::JobProgress& progress,
                     const CancelToken& cancel);
    Status readAction(ActionRead read, ActionSlot& slot, const JobsPart::JobProgress& progress,
                      const CancelToken& cancel);
    void adoptTexture(quint64 id);
    void adoptSound(quint64 id);
    void adoptAction(quint64 id);
    void adoptVideo(quint64 id);

    JobsPart& m_jobs;
    ProjectPart& m_project;
    std::shared_ptr<const OpenTexture> m_texture;
    std::optional<AssetRef> m_textureRef;
    std::shared_ptr<TextureSlot> m_textureSlot;
    u64 m_textureJob = 0;
    std::shared_ptr<const OpenSound> m_sound;
    std::optional<AssetRef> m_soundRef;
    std::shared_ptr<SoundSlot> m_soundSlot;
    u64 m_soundJob = 0;
    std::shared_ptr<const OpenAction> m_action;
    std::optional<AssetRef> m_actionRef;
    std::shared_ptr<ActionSlot> m_actionSlot;
    u64 m_actionJob = 0;
    std::shared_ptr<const OpenVideo> m_video;
    std::optional<AssetRef> m_videoRef;
    std::shared_ptr<VideoSlot> m_videoSlot;
    u64 m_videoJob = 0;
};

} // namespace th::app
