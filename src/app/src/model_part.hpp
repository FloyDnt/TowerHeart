#pragma once

#include "document_state.hpp"
#include "material_view.hpp"
#include "project_part.hpp"

#include <th/core/asset.hpp>
#include <th/geometry/model.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/playback.hpp>

#include <QObject>
#include <QString>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace th::app {

/// The model document: the open model and its scene, the shared clips matched
/// to its skeleton, the playback the viewport draws, the part picked, and the
/// material the inspector shows with the thumbnails of its slots. A part of
/// AppContext.
class ModelPart : public QObject
{
    Q_OBJECT
public:
    /// The material the inspector shows: the record with its texture slots
    /// resolved, plus the key of every slot a pack of the installation holds.
    struct OpenMaterial
    {
        geometry::Material material;
        AssetRef ref; // the material record itself
        /// Aligned with `material.textures`; an empty file means the slot
        /// names no asset of the catalog, which the game itself does.
        std::vector<AssetRef> slotRefs;
    };

    ModelPart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    /// Reads the model asset into a scene on the worker pool (a row in Jobs)
    /// and publishes it with modelOpened(); whoever owns an OpenGL context
    /// uploads it from there. A second call replaces the model that is open.
    void open(const AssetRef& ref);
    void close();
    /// The same, the open model kept with its scene while its tab is out of
    /// sight (SceneKeeper): another document takes the viewport. Its clock
    /// stands until it is back.
    void park();
    /// What the open model was built from stands now: what a read would be
    /// built from is the same.
    [[nodiscard]] bool sourcesStandNow() const;
    /// The record of the open model: what it was built from.
    [[nodiscard]] const KeptSources& sources() const { return m_sources; }
    /// Whether `record` stands against what a read of the open model would be
    /// built from now.
    [[nodiscard]] bool standsNow(const KeptSources& record) const;
    /// Reads the open model again where it stands: the clip, its time and the
    /// part stay, and modelReread() replaces the scene (the viewport keeps its
    /// camera). The pictures of a pack it drew may have changed.
    void readAgain();
    /// Draws the helper boxes of the model, or takes them out of a model that
    /// draws anything else (the default); read again.
    void setHelperBoxes(bool shown);
    /// The open model drew a picture of `file` (a path below the game root),
    /// out of its own pack or another one.
    [[nodiscard]] bool drewPicturesOf(const std::string& file) const;
    /// The open model was built from `file` (an edit key): a picture it drew,
    /// or any pack of its record (its own, its meshes, its shared clips).
    [[nodiscard]] bool readsPack(const std::string& file) const;
    /// The packs the build of the open model opened itself, before the packs
    /// of its shared clips joined its record (edit keys).
    [[nodiscard]] std::vector<std::string> builtPackFiles() const;
    /// A model is being read.
    [[nodiscard]] bool reading() const { return m_modelJob != 0; }
    /// Drops the model on its way, if one is: the open model stays.
    void cancelOpen();

    /// The open model, or null. Shared: the panels read its parts, the
    /// viewport keeps the items it uploaded from them.
    [[nodiscard]] const std::shared_ptr<render::ModelScene>& scene() const { return m_modelScene; }
    [[nodiscard]] const std::optional<AssetRef>& ref() const { return m_modelRef; }
    /// How long the open model took to read and to build.
    [[nodiscard]] const ReadTimes& readTimes() const { return m_readTimes; }

    /// Switches one part of the open model on or off.
    void setPartVisible(int index, bool visible);
    /// Highlights one part of the open model; -1 clears the highlight.
    void selectPart(int index);
    [[nodiscard]] int selectedPart() const { return m_selectedPart; }
    /// Selects part `index` as soon as a model is open, the way
    /// playAnimationWhenOpened() waits for one. Entry point of --part.
    void selectPartWhenOpened(int index);
    /// The next model opened is shown so: the part, the clip at that time,
    /// playing or paused. --play, --part and a tab that comes back land here.
    void viewWhenOpened(const ModelState& state);
    /// The clip, its time and the part of the open model.
    [[nodiscard]] ModelState view() const;

    /// The material of the selected material asset, or of the selected model
    /// part; null when neither names one.
    [[nodiscard]] const std::shared_ptr<const OpenMaterial>& material() const { return m_material; }
    /// Top level of every texture slot, scaled to kMaterialThumbnailSize and
    /// aligned with material()->material.textures. Read in the background, so
    /// an entry stays empty until it arrives.
    [[nodiscard]] const std::vector<TextureFrame>& materialThumbnails() const { return m_materialThumbnails; }
    /// Points the Material section at whatever the UI selected: a material
    /// asset picked in the browser wins, otherwise the material of the
    /// selected model part, otherwise nothing.
    void refreshMaterial();
    /// Reads the slot thumbnails of the open material again after a step of
    /// a session: a texture of `file` may have new levels.
    void followFile(const std::string& file);
    void closeMaterial();

    /// Playback of the open model: the clip, the clock and the bone palettes
    /// the viewport copies into its draw items every frame.
    [[nodiscard]] const render::AnimationPlayer& player() const { return m_player; }
    /// Match of every clip of the open model against its skeleton, aligned
    /// with ModelScene::animations: the share of tracks that found a bone for
    /// a shared clip, -1 for a clip the model names itself.
    [[nodiscard]] const std::vector<float>& animationMatches() const { return m_animationMatch; }
    /// Shared clips are still being matched and the timeline list may grow.
    [[nodiscard]] bool matchingAnimations() const { return m_matchJob != 0; }

    /// Binds clip `index` of the open model to its skeleton and rewinds;
    /// -1 goes back to the rest pose.
    void selectAnimation(int index);
    void setPlaying(bool playing);
    void setLooping(bool looping);
    void setPlaybackSpeed(float speed);
    void seekFrame(int frame);
    /// Moves the clock by that much wall time. The frame timer lives in the
    /// viewport, which owns the paint loop; this only turns time into a pose.
    void advancePlayback(u64 dtUs);
    /// Plays the clip of that name as soon as a model is open, the way
    /// openAssetsWhenReady() waits for the catalog. Entry point of --play.
    void playAnimationWhenOpened(const QString& name);

signals:
    void modelOpened(const QString& name);
    /// The open model read again by readAgain(): the same model, a new scene.
    void modelReread();
    /// The open model is about to be closed or replaced by another one: the
    /// clip, its time and the part are still the ones it had.
    void modelLeaving();
    void modelClosed();
    void modelFailed(const QString& message);
    /// The read of a model that was to be opened was cancelled.
    void modelCancelled(const QString& name);
    void modelPartVisibilityChanged(int index, bool visible);
    void modelPartSelected(int index);
    void materialChanged();
    void materialThumbnailsChanged();
    void sharedAnimationsAdded();
    void animationSelected(int index);
    void playbackChanged();
    void playbackTimeChanged();
    void statusMessage(const QString& message, int timeoutMs);
    /// A model is about to take the viewport, which shows one document: the
    /// map that is open lets go.
    void viewportWanted();

private:
    /// Result slot of the model job, written by the worker and read on the UI
    /// thread after the job reports itself finished.
    struct ModelSlot
    {
        bool helperBoxes = false;
        std::shared_ptr<render::ModelScene> scene;
        AssetRef ref;
        bool again = false; // the open model read again (readAgain())
        std::vector<std::filesystem::path> pictureFiles;
        ReadTimes times;
        /// What the scene was built from, stamped by the job as it read.
        KeptSources sources;
        /// How many reads in a row this one follows that landed past what
        /// they were built from (readAgainIfPast).
        int rereads = 0;
    };

    /// Result slot of the material job, and of the second job that decodes the
    /// pictures its slots name. They are two jobs because a class 36 material
    /// names five maps of up to 1024 squared: the rows are worth showing
    /// before the block decoding of the last of them is done.
    struct MaterialSlot
    {
        std::shared_ptr<OpenMaterial> material;
    };

    struct MaterialThumbnailSlot
    {
        std::shared_ptr<const OpenMaterial> material;
        std::vector<TextureFrame> frames; // aligned with material->material.textures
    };

    /// Result slot of the shared animation match job: the clips that fit the
    /// skeleton, read and sorted by match, with the model they were matched
    /// for so a result of a replaced model is dropped.
    struct MatchSlot
    {
        std::shared_ptr<render::ModelScene> scene;
        std::vector<std::shared_ptr<const geometry::Animation>> clips;
        std::vector<float> share; // aligned with clips
        /// The packs the clips were read from, as the pack cache handed them
        /// out: the record of the model takes them.
        std::vector<project::SourceStamp> packs;
    };

    /// The open model while its tab is out of sight: its scene with the shared
    /// clips matched to it, the packs it drew pictures of.
    struct KeptModel final : KeptDocument
    {
        std::shared_ptr<render::ModelScene> scene;
        AssetRef ref;
        std::vector<std::filesystem::path> pictureFiles;
        std::vector<float> animationMatch;
        bool matched = false;
        KeptSources sources;
        size_t builtPacks = 0;
    };

    /// The model of `entry` as it was left, when the keeper holds it and what
    /// it was built from stands; false when it is to be read.
    bool openKept(const project::AssetEntry& entry);
    /// Offers the open model to the keeper as it leaves.
    void keepOpenModel();
    /// What a read of the files the record `kept` names would be built from now.
    [[nodiscard]] KeptSources sourcesNow(const KeptSources& kept) const;
    /// The open model goes; modelClosed().
    void letGo();
    /// Around the signal that names a model taken: the part and the player
    /// before it, the clips, the part and the clip asked for after it.
    void beginShowing();
    void finishShowing();
    void onJobFinished(quint64 id);
    /// The job that reads the model of that entry of the catalog.
    void startModelJob(const std::shared_ptr<const project::Catalog>& catalog, const project::AssetEntry& entry,
                       bool again = false);
    /// The scene of a model job taken as the open one, with the clip and the
    /// part the pending view names.
    void takeScene(const std::shared_ptr<ModelSlot>& slot);
    void adoptModel(quint64 id);
    /// The packs of the shared clips matched to the open model join its
    /// record (those it holds already aside).
    void recordClipPacks(const std::vector<project::SourceStamp>& packs);
    /// The record of the scene of `slot`.
    [[nodiscard]] KeptSources recordOf(const ModelSlot& slot) const;
    /// A model that lands already past what it was built from (the helper
    /// boxes switched, new pictures of its pack while it was read) is read
    /// again in place of being shown; true when it is.
    bool readAgainIfPast(const std::shared_ptr<ModelSlot>& slot);
    /// Reads that material record in the background. `packFile` may be empty,
    /// and the chunk index then says which pack holds the chunk.
    void openMaterial(const std::string& chunk, const std::filesystem::path& packFile);
    void adoptMaterial(quint64 id);
    /// Second stage: the top level of every resolved slot, scaled for a row.
    void readMaterialThumbnails();
    void adoptMaterialThumbnails(quint64 id);
    /// Starts the background job that scores the skeleton of the open model
    /// against the animation index and reads the clips that fit.
    void matchSharedAnimations();
    void adoptSharedAnimations(quint64 id);
    /// Selects the clip the view waiting for the model names, puts its clock
    /// on the time asked and plays or pauses it; while shared clips are still
    /// being matched a name not listed yet waits for them.
    void takePendingClip();

    JobsPart& m_jobs;
    ProjectPart& m_project;
    std::shared_ptr<render::ModelScene> m_modelScene;
    std::optional<AssetRef> m_modelRef;
    std::shared_ptr<ModelSlot> m_modelSlot;
    u64 m_modelJob = 0;
    std::shared_ptr<MatchSlot> m_matchSlot;
    u64 m_matchJob = 0;
    std::vector<float> m_animationMatch;
    std::shared_ptr<const OpenMaterial> m_material;
    /// The packs the open model drew a picture of (render::PictureCache::files()).
    std::vector<std::filesystem::path> m_pictureFiles;
    std::string m_materialChunk; // chunk of m_material, or the one being read
    std::shared_ptr<MaterialSlot> m_materialSlot;
    u64 m_materialJob = 0;
    std::vector<TextureFrame> m_materialThumbnails;
    std::shared_ptr<MaterialThumbnailSlot> m_materialThumbnailSlot;
    u64 m_materialThumbnailJob = 0;
    int m_selectedPart = -1;
    /// View > Helper Boxes: drawn, or taken out of a model that draws anything else.
    bool m_helperBoxes = false;
    render::AnimationPlayer m_player;
    /// What the next model opened is shown with.
    ModelState m_pending;
    ReadTimes m_readTimes;
    /// The shared clips of the open model are matched; the open model may be
    /// kept when it leaves.
    bool m_matched = false;
    /// What the open model was built from.
    /// How many packs of m_sources the build of the open model stamped itself.
    size_t m_builtPacks = 0;
    KeptSources m_sources;
};

} // namespace th::app
