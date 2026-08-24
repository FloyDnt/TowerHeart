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
    m_selected = nullptr;
    m_catalog.reset();
    m_packs.clear();
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
}

void AppContext::select(const project::AssetEntry* asset)
{
    if (m_selected == asset) {
        return;
    }
    m_selected = asset;
    emit selectionChanged(asset);
}

} // namespace th::app
