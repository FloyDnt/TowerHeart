#pragma once

#include "edits_part.hpp"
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
/// published with windowOpened(). A part of AppContext. Rule: the window
/// follows the sessions of the two interface packs: a pack with a session is
/// read from its bytes, and every step of either reads the open window again
/// (windowReread()).
class WindowPart : public QObject
{
    Q_OBJECT
public:
    WindowPart(JobsPart& jobs, ProjectPart& project, EditsPart& edits, QObject* parent = nullptr);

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
    /// The open window was read again after a step of the session of a pack
    /// it is read from: the same window, its bytes new.
    void windowReread(const QString& name);
    void windowClosed();
    void windowFailed(const QString& message);

private:
    struct WindowSlot
    {
        std::shared_ptr<OpenWindow> window;
        AssetRef ref;
        bool again = false; // read again after a step, not opened
    };

    void onJobFinished(quint64 id);
    void adoptWindow(quint64 id);
    void readWindowOf(const AssetRef& ref, bool again);
    void onEditsChanged(const QString& file);
    /// Where the window `chunk` of the pack `file` is read from: the bytes of
    /// the session of an interface pack that has one, else the pack.
    [[nodiscard]] WindowSource sourceOf(const std::filesystem::path& file, const std::string& chunk) const;

    JobsPart& m_jobs;
    ProjectPart& m_project;
    EditsPart& m_edits;
    std::shared_ptr<const OpenWindow> m_window;
    std::optional<AssetRef> m_windowRef;
    std::shared_ptr<WindowSlot> m_slot;
    u64 m_job = 0;
};

} // namespace th::app
