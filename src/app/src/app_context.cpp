#include "app_context.hpp"

#include <th/core/log.hpp>

#include <QMetaObject>
#include <QString>

#include <filesystem>

namespace th::app {

AppContext::AppContext(QObject* parent) : QObject(parent) {}

AppContext::~AppContext()
{
    if (m_cancel) {
        m_cancel->cancel();
    }
    m_jobs.waitIdle();
}

void AppContext::openProject(const project::ProjectFile& project)
{
    closeProject();
    m_project = project;
    project::touchRecentProject(project);
    emit projectOpened(QString::fromStdString(project.name));

    auto cancel = std::make_shared<CancelToken>();
    m_cancel = cancel;
    const ContentRoot root = project.contentRoot();
    const std::filesystem::path cacheFile = project.catalogCacheFile();
    m_jobs.submit([this, root, cacheFile, cancel]() {
        auto progress = [this, cancel](size_t done, size_t total, const std::string& current) {
            if (cancel->cancelled()) {
                return;
            }
            const int percent = total ? static_cast<int>(done * 100 / total) : 100;
            QMetaObject::invokeMethod(
                this,
                [this, percent, text = QString::fromStdString(current)]() { emit catalogProgress(percent, text); },
                Qt::QueuedConnection);
        };
        std::shared_ptr<project::Catalog> catalog;
        std::string failure;
        try {
            Result<project::Catalog> result = project::Catalog::buildCached(root, cacheFile, progress, cancel.get());
            if (result) {
                catalog = std::make_shared<project::Catalog>(std::move(*result));
            } else {
                failure = result.error().message;
            }
        } catch (const std::exception& e) {
            failure = e.what();
        }
        if (cancel->cancelled()) {
            return;
        }
        if (!catalog) {
            const QString message = QString::fromStdString(failure);
            QMetaObject::invokeMethod(this, [this, message]() { emit catalogFailed(message); }, Qt::QueuedConnection);
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, catalog, cancel]() {
                if (cancel->cancelled()) {
                    return;
                }
                m_catalog = catalog;
                emit catalogReady();
                if (m_selectedRef) {
                    // the same key still resolves after the rebuild, or the
                    // asset is gone and the selection drops
                    const project::AssetEntry* resolved = m_catalog->find(*m_selectedRef);
                    if (!resolved) {
                        m_selectedRef.reset();
                    }
                    emit selectionChanged(resolved);
                }
            },
            Qt::QueuedConnection);
    });
}

void AppContext::closeProject()
{
    if (m_cancel) {
        m_cancel->cancel();
        m_cancel.reset();
    }
    m_selectedRef.reset();
    m_catalog.reset();
    m_packs.clear();
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
}

const project::AssetEntry* AppContext::selected() const
{
    return m_catalog && m_selectedRef ? m_catalog->find(*m_selectedRef) : nullptr;
}

void AppContext::select(const project::AssetEntry* asset)
{
    std::optional<AssetRef> ref;
    if (asset && m_catalog) {
        ref = m_catalog->refOf(*asset);
    }
    if (m_selectedRef == ref) {
        return;
    }
    m_selectedRef = std::move(ref);
    emit selectionChanged(asset);
}

} // namespace th::app
