#pragma once

#include "jobs_part.hpp"
#include "project_part.hpp"
#include "window_view.hpp"

#include <th/core/asset.hpp>

#include <QObject>
#include <QString>

#include <memory>
#include <optional>

namespace th::app {

/// The document of a window of the interface: the layout record read on a
/// worker (a row in Jobs) with the copy of the other interface pack, the
/// pictures and the fonts, held while the window document shows it and
/// published with windowOpened(). A part of AppContext. Nothing is edited
/// from it.
class WindowPart : public QObject
{
    Q_OBJECT
public:
    WindowPart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    void openWindow(const AssetRef& ref);
    void closeWindow();
    /// Drops the window on its way, if one is: the open window stays.
    void cancelWindow();
    [[nodiscard]] const std::shared_ptr<const OpenWindow>& window() const { return m_window; }
    [[nodiscard]] const std::optional<AssetRef>& windowRef() const { return m_windowRef; }

signals:
    /// The open window is about to be closed or replaced, still the one shown.
    void windowLeaving();
    void windowOpened(const QString& name);
    void windowClosed();
    void windowFailed(const QString& message);

private:
    struct WindowSlot
    {
        std::shared_ptr<OpenWindow> window;
        AssetRef ref;
    };

    void onJobFinished(quint64 id);
    void adoptWindow(quint64 id);

    JobsPart& m_jobs;
    ProjectPart& m_project;
    std::shared_ptr<const OpenWindow> m_window;
    std::optional<AssetRef> m_windowRef;
    std::shared_ptr<WindowSlot> m_slot;
    u64 m_job = 0;
};

} // namespace th::app
