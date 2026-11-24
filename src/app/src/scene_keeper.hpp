#pragma once

#include <th/core/types.hpp>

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

/// What a kept scene was built from besides the state of its tab: it stands
/// only while all of this stands.
struct KeptSources
{
    /// The edit key of the file of the document.
    std::string file;
    /// The bytes of the edit session the document was read from; null when it
    /// was read from the file as installed. Compared by identity: a step of
    /// the session makes new bytes.
    std::shared_ptr<const void> sessionBytes;
    /// The edit keys of the packs whose pictures the scene drew.
    std::vector<std::string> pictureFiles;
    /// The switches that shaped the build (the helper boxes, the structure
    /// state, the stage and its ints of a map), as one text.
    std::string shape;
};

/// A document offered to the keeper: the key of its tab, what its scene was
/// built from, the identity of its scene (what its video side is found by)
/// and the bytes it holds in the process.
struct KeptOffer
{
    std::string key;
    KeptSources sources;
    const void* scene = nullptr;
    u64 privateBytes = 0;
};

/// The memory the kept scenes may hold, in the process and on the card; zero
/// in either keeps nothing.
struct KeptBudget
{
    u64 privateBytes = 0;
    u64 videoBytes = 0;
};

/// One kept scene as the audit names it.
struct KeptSummary
{
    std::string key;
    u64 privateBytes = 0;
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

    /// Keeps the document offered. A key not wanted, or a document that alone
    /// passes the budget, is let go at once; false then.
    bool keep(KeptOffer offer, std::unique_ptr<KeptDocument> document);
    /// The kept document of `scene` waits for its video side.
    [[nodiscard]] bool waitsForVideo(const void* scene) const;
    /// Puts the video side beside the kept document of `scene`, weighing
    /// `bytes`; let go at once (false) when no document waits for it or the
    /// budget cannot hold it.
    bool keepVideo(const void* scene, std::unique_ptr<KeptVideo> video, u64 bytes);

    /// The document of `key` when it is kept and its sources are `current`;
    /// a stale one is dropped. Its video side waits for takeVideo().
    [[nodiscard]] std::unique_ptr<KeptDocument> take(const std::string& key, const KeptSources& current);
    /// The video side of the document take() gave last, when its scene is
    /// `scene`; null otherwise. A side left untaken goes with the next take().
    [[nodiscard]] std::unique_ptr<KeptVideo> takeVideo(const void* scene);

    /// Drops the scenes of `file` and those that drew a picture of it; how
    /// many went.
    size_t dropFile(const std::string& file);
    /// Drops the scene of `key`; whether there was one.
    bool drop(const std::string& key);
    /// Drops every scene; the video sides go first, then the documents.
    void clear();
    /// Drops every scene as clear() does, but frees none yet: releaseOne()
    /// frees them one at a time, so that no single event frees them all (a
    /// map takes 10 to 50 ms).
    void dropAllLater();
    /// Frees one scene dropAllLater() left; whether any is left after it.
    bool releaseOne();

    [[nodiscard]] bool holds(const std::string& key) const;
    [[nodiscard]] size_t count() const { return m_entries.size(); }
    [[nodiscard]] u64 privateBytes() const;
    [[nodiscard]] u64 videoBytes() const;
    /// The kept scenes, the one out of sight longest first.
    [[nodiscard]] std::vector<KeptSummary> summary() const;

private:
    struct Entry
    {
        std::string key;
        KeptSources sources;
        const void* scene = nullptr;
        u64 privateBytes = 0;
        u64 videoBytes = 0;
        std::unique_ptr<KeptDocument> document;
        std::unique_ptr<KeptVideo> video;
    };

    /// Drops the oldest scenes while the budget is passed.
    void fit();
    [[nodiscard]] bool over() const;
    /// Erases entry `index`, the video side before the document.
    void erase(size_t index);

    KeptBudget m_budget;
    std::function<bool(const std::string&)> m_wanted;
    /// The oldest out of sight first.
    std::vector<Entry> m_entries;
    std::unique_ptr<KeptVideo> m_handover;
    const void* m_handoverScene = nullptr;
    /// Dropped by dropAllLater(), not freed yet.
    std::vector<Entry> m_leaving;
};

/// Whether `kept` still describes what a document would be built from now,
/// `current`: the same session bytes, the same shape. The pictures are
/// followed by dropFile(), as they change.
[[nodiscard]] bool sourcesStand(const KeptSources& kept, const KeptSources& current);

} // namespace th::app
