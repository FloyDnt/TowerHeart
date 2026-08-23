#pragma once

#include <th/project/project.hpp>

#include <QWidget>

class QListWidget;
class QPushButton;
class QLabel;

namespace th::app {

/// First window of the application: pick a recent project, create one from
/// a game installation folder or open a .thproj file.
class LauncherWindow : public QWidget
{
    Q_OBJECT
public:
    explicit LauncherWindow(QWidget* parent = nullptr);

signals:
    void projectChosen(const th::project::ProjectFile& project);

private:
    void refreshRecent();
    void openSelected();
    void createProject();
    void browseProject();
    void finish(const project::ProjectFile& project);

    QListWidget* m_recent = nullptr;
    QPushButton* m_openButton = nullptr;
    QLabel* m_hint = nullptr;
    std::vector<project::RecentProject> m_recentProjects;
};

} // namespace th::app
