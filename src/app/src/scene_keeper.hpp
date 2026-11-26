#pragma once

#include <th/core/types.hpp>
#include <th/project/pack_cache.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace th::app {

/// What a document of the viewport holds in the memory of the process while
/// its tab is out of sight: the parsed file and the scene built from it. The
/// part that reads the document derives from it.
class KeptDocument
{
public:
    KeptDocument() = default;
    KeptDocument(const KeptDocument&) = delete;
    KeptDocument& operator=(const KeptDocument&) = delete;
    virtual ~KeptDocument() = default;
};

/// What the same document holds on the video card. The viewport derives from
/// it, and its destructor frees the objects with the context they were made
/// in current, whoever lets it go.
class KeptVideo
{
public:
    KeptVideo() = default;
    KeptVideo(const KeptVideo&) = delete;
    KeptVideo& operator=(const KeptVideo&) = delete;
    virtual ~KeptVideo() = default;
};

/// The record of what a scene was built from besides the state of its tab,
/// made where the scene is built and written again by a step that patches it
/// in place: the scene stands only while all of this stands.
struct KeptSources
{
    /// The edit key of the file of the document.
    std::string file;
    /// What the document was read from: the bytes of its session, by identity,
    /// or the file as installed, by its size and time (a map); a model reads
    /// its pack, which `packs` holds.
    project::SourceStamp document;
    /// Every pack the build opened (its models, its pictures, a model's own
    /// pack), as the pack cache handed it out: the pack of a session by
    /// identity, else the size and the time of the file.
    std::vector<project::SourceStamp> packs;
    /// The edit keys of those packs: a step or new pictures in one of them
    /// end the scene at once (dropFile), before any comparison.
    std::vector<std::string> packFiles;
    /// The switches that shaped the build (the helper boxes, the structure
    /// state, the stage and its ints of a map), as one text.
    std::string shape;
};

/// What a read would be built from now, for the files `kept` names: its
/// document and its packs stamped again, the shape of now.
using SourcesNow = std::function<KeptSources(const KeptSources& kept)>;

/// The driver of the card keeps a copy of what a scene holds on the card in
/// the memory of the process: 1.28 to 1.47 times the bytes allocated for it
/// on a GTX 1060 (HalflingMain and the Tower, kept_memory_tests), counted as
/// this many hundredths of them.
inline constexpr u64 kDriverCopyHundredths = 140;

/// What a kept scene holds in the process: its CPU side and the copy the
/// driver keeps of its video side.
[[nodiscard]] constexpr u64 processBytesOf(u64 cpuBytes, u64 videoBytes)
{
    return cpuBytes + videoBytes * kDriverCopyHundredths / 100;
}

/// A document offered to the keeper: the key of its tab, what its scene was
/// built from, the identity of its scene (what its video side is found by)
/// and the bytes its CPU side holds in the process.
struct KeptOffer
{
    std::string key;
    KeptSources sources;
    const void* scene = nullptr;
    u64 cpuBytes = 0;
};

/// The memory the kept scenes may hold, in the process (their CPU sides and
/// the copies the driver keeps of their video sides) and on the card; zero in
/// either keeps nothing.
struct KeptBudget
{
    u64 processBytes = 0;
    u64 videoBytes = 0;
};

/// One kept scene as the audit names it.
struct KeptSummary
{
    std::string key;
    u64 processBytes = 0;
    u64 videoBytes = 0;
};

/// The scenes of the documents of the viewport whose tabs are out of sight,
/// kept within a budget of memory so that a tab comes back without a read and
/// without an upload. A document is kept by the key of its tab, its CPU side
/// first (keep()) and its video side beside it once the viewport lets it go
/// (keepVideo(), found by the identity of its scene). The scene out of sight
/// longest goes first while the budget is passed; a scene whose sources no
/// longer stand is dropped, never handed back. Free of Qt and of OpenGL: what
/// a scene that goes frees is its own business (KeptVideo).
class SceneKeeper
{
public:
    SceneKeeper() = default;
    SceneKeeper(const SceneKeeper&) = delete;
    SceneKeeper& operator=(const SceneKeeper&) = delete;
    ~SceneKeeper();

    /// The budget; the scenes over it go at once, the oldest first.
    void setBudget(const KeptBudget& budget);
    [[nodiscard]] const KeptBudget& budget() const { return m_budget; }
    /// Which keys may be kept (the tabs of the window); every key when unset.
    void setWanted(std::function<bool(const std::string&)> wanted) { m_wanted = std::move(wanted); }
    /// Called when a scene that went waits to be freed and none waited
    /// before: the owner calls releaseOne() an event until none is left.
    void setRelease(std::function<void()> release) { m_release = std::move(release); }

    /// Keeps the document offered. A key not wanted, or a document that alone
    /// passes the budget, is let go at once; false then.
    bool keep(KeptOffer offer, std::unique_ptr<KeptDocument> document);
    /// The kept document of `scene` waits for its video side.
    [[nodiscard]] bool waitsForVideo(const void* scene) const;
    /// Puts the video side beside the kept document of `scene`, weighing
    /// `bytes`; let go at once (false) when no document waits for it or the
    /// budget cannot hold it.
    bool keepVideo(const void* scene, std::unique_ptr<KeptVideo> video, u64 bytes);

    /// The document of `key` when it is kept and its record stands against
    /// what `now` stamps for it; a stale one is dropped. Its video side waits
    /// for takeVideo().
    [[nodiscard]] std::unique_ptr<KeptDocument> take(const std::string& key, const SourcesNow& now);
    /// The video side of the document take() gave last, when its scene is
    /// `scene`; null otherwise. A side left untaken goes with the next take().
    [[nodiscard]] std::unique_ptr<KeptVideo> takeVideo(const void* scene);

    /// Drops the scenes of `file` and those that drew a picture of it; how
    /// many went.
    size_t dropFile(const std::string& file);
    /// Drops the scene of `key`; whether there was one.
    bool drop(const std::string& key);
    /// Drops the scenes whose keys are no longer wanted (a tab that went
    /// without its document closed: a preview taken over); how many went.
    size_t dropUnwanted();
    /// Drops every scene and frees it now, those waiting to be freed too; the
    /// video sides go first, then the documents. The viewport calls it as its
    /// context goes.
    void clear();
    /// Drops every scene, to be freed by releaseOne().
    void dropAllLater();
    /// Frees one side of the scene that went first, its video side, then its
    /// document; whether anything is left after it. Every scene that goes (a budget passed,
    /// a file that changed, a tab closed, a stale record, dropAllLater())
    /// waits for it: no single event frees several.
    bool releaseOne();
    /// The scenes that went and wait to be freed.
    [[nodiscard]] size_t leaving() const { return m_leaving.size(); }

    [[nodiscard]] bool holds(const std::string& key) const;
    [[nodiscard]] size_t count() const { return m_entries.size(); }
    /// What the kept scenes hold in the process, by processBytesOf().
    [[nodiscard]] u64 processBytes() const;
    [[nodiscard]] u64 videoBytes() const;
    /// The kept scenes, the one out of sight longest first.
    [[nodiscard]] std::vector<KeptSummary> summary() const;

private:
    struct Entry
    {
        std::string key;
        KeptSources sources;
        const void* scene = nullptr;
        u64 cpuBytes = 0;
        u64 videoBytes = 0;
        std::unique_ptr<KeptDocument> document;
        std::unique_ptr<KeptVideo> video;
    };

    /// Drops the oldest scenes while the budget is passed.
    void fit();
    [[nodiscard]] bool over() const;
    /// Takes entry `index` out, to be freed by releaseOne().
    void erase(size_t index);

    KeptBudget m_budget;
    std::function<bool(const std::string&)> m_wanted;
    std::function<void()> m_release;
    /// The oldest out of sight first.
    std::vector<Entry> m_entries;
    /// The video side take() handed over, until takeVideo(). Outside the
    /// budget: the viewport takes it in the call that took the document (the
    /// signal that names the document uploads it, and a video side exists only
    /// once the viewport has uploaded, its renderer ready).
    std::unique_ptr<KeptVideo> m_handover;
    const void* m_handoverScene = nullptr;
    /// Gone, not freed yet, the first that went first.
    std::vector<Entry> m_leaving;
};

/// Whether the record `kept` still describes what a document would be built
/// from now, `current`: the same file, the same document and packs stamp for
/// stamp, the same shape.
[[nodiscard]] bool sourcesStand(const KeptSources& kept, const KeptSources& current);

/// The record `kept` stamped again for now: the document by the bytes of its
/// session now (`session`; null: the file as installed), or as `packs` hands
/// it out when the document is a pack (a model), every pack as `packs` hands
/// it out now, the shape of now.
struct Restamp
{
    std::shared_ptr<const void> session;
    bool documentIsPack = false;
    std::string shape;
};
[[nodiscard]] KeptSources restamped(const KeptSources& kept, const project::PackCache& packs, Restamp now);

} // namespace th::app
