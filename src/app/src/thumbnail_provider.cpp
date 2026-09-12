#include "thumbnail_provider.hpp"

#include "app_context.hpp"

#include <th/core/log.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/render/offscreen.hpp>
#include <th/render/renderer.hpp>
#include <th/render/thumbnail.hpp>

#include <QColor>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QScreen>

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kLogCategory = "thumbs";

/// The scale a pixmap of a fixed logical size has to be drawn at to stay
/// crisp on this screen; QT_SCALE_FACTOR moves it the same way a real 150%
/// display would.
qreal currentDevicePixelRatio()
{
    const QScreen* screen = QGuiApplication::primaryScreen();
    return screen ? screen->devicePixelRatio() : 1.0;
}

/// Frame drawn in place of a thumbnail that is not there yet, at `size`
/// logical pixels; the pixmap itself is `size * dpr` physical pixels so it
/// reads as crisp lines rather than a scaled-up blur above 100% scale.
QPixmap makePlaceholder(int size, qreal dpr)
{
    const int physical = std::max(1, static_cast<int>(std::lround(size * dpr)));
    QPixmap pixmap(physical, physical);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(255, 255, 255, 40)));
    painter.setBrush(QColor(255, 255, 255, 12));
    const qreal inset = 3.5;
    painter.drawRoundedRect(QRectF(inset, inset, size - 2 * inset, size - 2 * inset), 3.0, 3.0);
    return pixmap;
}

} // namespace

ThumbnailProvider::ThumbnailProvider(AppContext& context, QObject* parent)
    : QObject(parent), m_context(context), m_placeholder(makePlaceholder(kIconSize, currentDevicePixelRatio())),
      m_cancel(std::make_shared<CancelToken>())
{
    connect(&m_context, &AppContext::catalogReady, this, [this]() {
        auto session = std::make_shared<Session>();
        session->catalog = m_context.sharedCatalog();
        if (const std::optional<project::ProjectFile>& project = m_context.project()) {
            session->gameRoot = project->gameRoot;
            session->thumbnailDir = project->thumbnailCacheDir();
        }
        setSession(std::move(session));
    });
    connect(&m_context, &AppContext::projectClosed, this, [this]() { setSession(nullptr); });
}

ThumbnailProvider::~ThumbnailProvider()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
        m_queue.clear();
        m_cancel->cancel();
    }
    m_wake.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

QPixmap ThumbnailProvider::icon(const AssetRef& ref)
{
    std::string key = ref.toString();
    if (const auto known = m_icons.find(key); known != m_icons.end()) {
        return known->second; // a null pixmap means: tried, nothing to show
    }
    if (!m_requested.insert(key).second) {
        return {};
    }
    {
        const std::lock_guard lock(m_mutex);
        if (!m_session) {
            m_requested.erase(key);
            return {};
        }
        m_queue.push_back(Request{ref, QString::fromStdString(std::move(key)), currentDevicePixelRatio()});
        if (!m_worker.joinable()) {
            m_worker = std::thread([this]() { workerLoop(); });
        }
    }
    m_wake.notify_one();
    return {};
}

void ThumbnailProvider::dropPending()
{
    {
        const std::lock_guard lock(m_mutex);
        m_queue.clear();
        // the request the worker is busy with still finishes and is still
        // stored: the model behind it did not change, only the interest in it
        m_cancel->cancel();
        m_cancel = std::make_shared<CancelToken>();
    }
    m_requested.clear();
}

void ThumbnailProvider::setSession(std::shared_ptr<Session> session)
{
    {
        const std::lock_guard lock(m_mutex);
        m_queue.clear();
        m_cancel->cancel();
        m_cancel = std::make_shared<CancelToken>();
        m_session = std::move(session);
    }
    m_requested.clear();
    m_icons.clear();
    m_iconOrder.clear();
}

void ThumbnailProvider::deliver(const QString& key, const QImage& image)
{
    const std::string plain = key.toStdString();
    m_requested.erase(plain);
    if (m_icons.find(plain) == m_icons.end()) {
        m_iconOrder.push_back(plain);
    }
    m_icons[plain] = image.isNull() ? QPixmap() : QPixmap::fromImage(image);
    while (m_iconOrder.size() > kIconLimit) {
        // dropped in the order they arrived, not by last use: a scroll walks
        // forward and leaves the oldest icons behind it
        m_icons.erase(m_iconOrder.front());
        m_iconOrder.pop_front();
    }
    emit thumbnailReady(key);
}

void ThumbnailProvider::workerLoop()
{
    // declared before the renderer, so the renderer gives its GPU objects back
    // while this context is still current
    std::unique_ptr<render::OffscreenContext> context;
    render::Renderer renderer;
    bool contextFailed = false;

    std::shared_ptr<Session> current;
    std::unique_ptr<project::ChunkIndex> index;
    std::unique_ptr<render::ThumbnailStore> store;

    // only a thumbnail that has to be drawn pays for a context: a session that
    // finds everything in the project cache never creates one
    const auto ensureContext = [&]() {
        if (context || contextFailed) {
            return !contextFailed;
        }
        Result<std::unique_ptr<render::OffscreenContext>> created = render::OffscreenContext::create(4, 5);
        if (!created) {
            contextFailed = true;
            log::warning(kLogCategory, "no offscreen context, thumbnails stay off: {}", created.error().message);
            return false;
        }
        context = std::move(*created);
        if (Status status = renderer.initialize(context->procLoader()); !status) {
            contextFailed = true;
            context.reset();
            log::warning(kLogCategory, "the renderer did not start: {}", status.error().message);
            return false;
        }
        return true;
    };

    for (;;) {
        Request request;
        std::shared_ptr<Session> session;
        std::shared_ptr<CancelToken> cancel;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this]() { return m_stop || !m_queue.empty(); });
            if (m_stop) {
                break;
            }
            // newest first: those are the rows the user is looking at
            request = std::move(m_queue.back());
            m_queue.pop_back();
            session = m_session;
            cancel = m_cancel;
        }
        if (!session || !session->catalog || cancel->cancelled()) {
            continue;
        }

        if (current != session) {
            index = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*session->catalog));
            store = std::make_unique<render::ThumbnailStore>(session->thumbnailDir);
            current = session;
        }

        // a stored thumbnail answers on its own; the pack is only read when one
        // has to be rendered
        Result<Bytes> pixels = store->read(request.ref, render::kThumbnailSize);
        if (!pixels && !ensureContext()) {
            pixels = Error("no renderer for thumbnails");
        } else if (!pixels) {
            const Result<std::shared_ptr<const container::Pack>> pack =
                m_context.packs().open(session->gameRoot / request.ref.file);
            if (pack) {
                // built per request, so the packs it opens go back to the cache
                // and its eviction as soon as the thumbnail is done
                const project::InstallationPacks source(*index, m_context.packs());
                pixels = store->load(renderer, request.ref, **pack, &source);
            } else {
                pixels = pack.error();
            }
            if (!pixels) {
                log::debug(kLogCategory, "no thumbnail for {}: {}", request.ref.chunk, pixels.error().message);
            }
        }

        QImage icon;
        if (pixels) {
            // premultiplied: that is what the resolve of an opaque model over a
            // transparent clear produces, and what a smooth scale needs
            const QImage full(pixels->data(), static_cast<int>(render::kThumbnailSize),
                              static_cast<int>(render::kThumbnailSize), QImage::Format_RGBA8888_Premultiplied);
            // render::kThumbnailSize (256) is a raw render resolution with no
            // notion of screen scale, and stays that way on disk; only this
            // in-memory icon has to carry the display's scale, so it is scaled
            // to physical pixels and marked with it rather than left at
            // kIconSize logical pixels the way a 100% screen would want
            const int physical = std::max(1, static_cast<int>(std::lround(kIconSize * request.dpr)));
            icon = full.scaled(physical, physical, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            icon.setDevicePixelRatio(request.dpr);
        }
        QMetaObject::invokeMethod(
            this, [this, key = request.key, icon]() { deliver(key, icon); }, Qt::QueuedConnection);
    }

    renderer.shutdown();
}

} // namespace th::app
