#pragma once

#include <th/core/asset.hpp>
#include <th/core/job_system.hpp>
#include <th/project/catalog.hpp>

#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QString>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace th::app {

class AppContext;

/// Thumbnails of model assets for the asset browser.
///
/// One dedicated thread does all of the work: an OpenGL context belongs to the
/// thread that created it, and the viewport owns the only other one, so no GL
/// call of this path ever runs on the UI thread. A row asks for its icon while
/// it paints; a row that has none queues the asset and shows the placeholder
/// until the finished image arrives over a queued connection. Rendered images
/// are kept in the project cache on disk and, scaled to icon size, in memory.
class ThumbnailProvider : public QObject
{
    Q_OBJECT
public:
    /// Side of the icons handed to the browser. The stored image is
    /// render::kThumbnailSize, which is what a tile view would want; a table
    /// row of a list of tens of thousands of assets can afford this much
    /// without turning into a ladder.
    static constexpr int kIconSize = 32;
    /// Icons kept in memory. Enough for a long scroll, small enough to stay
    /// under a few tens of megabytes.
    static constexpr size_t kIconLimit = 1024;

    explicit ThumbnailProvider(AppContext& context, QObject* parent = nullptr);
    ~ThumbnailProvider() override;

    /// Icon of `ref`, or a null pixmap when there is none: the first ask queues
    /// the work and thumbnailReady() reports the answer. An asset whose
    /// thumbnail failed keeps answering null and is not queued again.
    [[nodiscard]] QPixmap icon(const AssetRef& ref);

    /// Shown while a thumbnail is not there.
    [[nodiscard]] const QPixmap& placeholder() const { return m_placeholder; }

    /// Drops what was queued but not started yet: the rows that asked for it
    /// are gone (the filter changed, the list was rebuilt). Rows that are still
    /// on screen ask again on their next paint.
    void dropPending();

signals:
    /// The thumbnail of the asset with this key (AssetRef::toString) is
    /// settled - rendered, read back, or failed for good.
    void thumbnailReady(const QString& key);

private:
    /// What the worker needs to know about the open project. Replaced as a
    /// whole, so the worker always sees one consistent set.
    struct Session
    {
        std::shared_ptr<const project::Catalog> catalog;
        std::filesystem::path gameRoot;
        std::filesystem::path thumbnailDir;
    };

    struct Request
    {
        AssetRef ref;
        QString key;
        // the screen's scale when the row asked for its icon, so the worker
        // renders a physical-pixel bitmap instead of one that reads as a
        // blurry upscale above 100%
        qreal dpr = 1.0;
    };

    void setSession(std::shared_ptr<Session> session);
    void workerLoop();
    void deliver(const QString& key, const QImage& image);

    AppContext& m_context;
    QPixmap m_placeholder;

    // UI thread only
    std::unordered_map<std::string, QPixmap> m_icons;
    std::deque<std::string> m_iconOrder;
    std::unordered_set<std::string> m_requested;

    // shared with the worker
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::vector<Request> m_queue; // taken from the back: newest first
    std::shared_ptr<Session> m_session;
    std::shared_ptr<CancelToken> m_cancel;
    bool m_stop = false;
    std::thread m_worker;
};

} // namespace th::app
