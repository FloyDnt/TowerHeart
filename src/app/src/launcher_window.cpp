#include "launcher_window.hpp"

#include "icons.hpp"

#include <th/core/content_root.hpp>
#include <th/core/version.hpp>

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace th::app {

namespace {

QString pathText(const std::filesystem::path& path)
{
    return QString::fromStdWString(path.wstring());
}

std::filesystem::path pathFrom(const QString& text)
{
    return std::filesystem::path(text.toStdWString());
}

} // namespace

LauncherWindow::LauncherWindow(QWidget* parent) : QWidget(parent)
{
    setWindowTitle(QStringLiteral("%1 %2").arg(kProductName, kVersionString));
    setMinimumSize(720, 460);

    auto* title = new QLabel(
        QStringLiteral("<h2>%1</h2><p>Browse, view and export the content of the game.</p>").arg(kProductName));
    title->setTextFormat(Qt::RichText);

    m_recent = new QListWidget;
    m_recent->setAlternatingRowColors(true);
    connect(m_recent, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { openSelected(); });
    connect(m_recent, &QListWidget::currentRowChanged, this, [this](int row) { m_openButton->setEnabled(row >= 0); });

    m_openButton = new QPushButton(actionIcon("open_project"), QStringLiteral("Open"));
    m_openButton->setIconSize(smallIconSize(*this));
    m_openButton->setEnabled(false);
    m_openButton->setToolTip(QStringLiteral("Open the selected project"));
    connect(m_openButton, &QPushButton::clicked, this, &LauncherWindow::openSelected);

    auto* newButton = new QPushButton(QStringLiteral("New project..."));
    newButton->setToolTip(QStringLiteral("Create a project pointing at a game installation folder"));
    connect(newButton, &QPushButton::clicked, this, &LauncherWindow::createProject);

    auto* browseButton = new QPushButton(actionIcon("open_project"), QStringLiteral("Open project file..."));
    browseButton->setIconSize(smallIconSize(*this));
    browseButton->setToolTip(QStringLiteral("Open a .thproj file from disk"));
    connect(browseButton, &QPushButton::clicked, this, &LauncherWindow::browseProject);

    m_hint =
        new QLabel(QStringLiteral("A project points at a game installation folder (the one with Resources and Maps)."));
    m_hint->setWordWrap(true);
    m_hint->setObjectName(QStringLiteral("hint"));

    auto* buttons = new QVBoxLayout;
    buttons->addWidget(newButton);
    buttons->addWidget(browseButton);
    buttons->addStretch(1);
    buttons->addWidget(m_openButton);

    auto* middle = new QHBoxLayout;
    middle->addWidget(m_recent, 1);
    middle->addLayout(buttons);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(title);
    layout->addWidget(new QLabel(QStringLiteral("Recent projects")));
    layout->addLayout(middle, 1);
    layout->addWidget(m_hint);

    refreshRecent();
}

void LauncherWindow::refreshRecent()
{
    m_recent->clear();
    m_recentProjects = project::loadRecentProjects();
    for (const project::RecentProject& r : m_recentProjects) {
        auto* item =
            new QListWidgetItem(QStringLiteral("%1\n%2").arg(QString::fromStdString(r.name), pathText(r.path)));
        item->setToolTip(QStringLiteral("last opened %1").arg(QString::fromStdString(r.lastOpened)));
        m_recent->addItem(item);
    }
}

void LauncherWindow::openSelected()
{
    const int row = m_recent->currentRow();
    if (row < 0 || row >= static_cast<int>(m_recentProjects.size())) {
        return;
    }
    Result<project::ProjectFile> loaded = project::ProjectFile::load(m_recentProjects[static_cast<size_t>(row)].path);
    if (!loaded) {
        QMessageBox::warning(this, QStringLiteral("Open project"), QString::fromStdString(loaded.error().message));
        return;
    }
    finish(*loaded);
}

void LauncherWindow::createProject()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("New project"));
    auto* name = new QLineEdit(QStringLiteral("Overlord"));
    name->setToolTip(QStringLiteral("Name shown in the recent projects list"));
    auto* gameRoot = new QLineEdit;
    gameRoot->setToolTip(QStringLiteral("Folder of the game installation (the one with Resources and Maps)"));
    auto* gameBrowse = new QPushButton(QStringLiteral("..."));
    gameBrowse->setToolTip(QStringLiteral("Pick a folder"));
    auto* location = new QLineEdit(pathText(project::userDataDir() / "projects"));
    location->setToolTip(QStringLiteral("Folder the project file and its cache are written to"));
    auto* locationBrowse = new QPushButton(QStringLiteral("..."));
    locationBrowse->setToolTip(QStringLiteral("Pick a folder"));

    connect(gameBrowse, &QPushButton::clicked, &dialog, [&]() {
        const QString dir = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Game installation folder"));
        if (!dir.isEmpty()) {
            gameRoot->setText(dir);
        }
    });
    connect(locationBrowse, &QPushButton::clicked, &dialog, [&]() {
        const QString dir = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Project folder"));
        if (!dir.isEmpty()) {
            location->setText(dir);
        }
    });

    auto rowWith = [](QLineEdit* edit, QPushButton* button) {
        auto* row = new QHBoxLayout;
        row->addWidget(edit, 1);
        row->addWidget(button);
        return row;
    };

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Name"), name);
    form->addRow(QStringLiteral("Game folder"), rowWith(gameRoot, gameBrowse));
    form->addRow(QStringLiteral("Project folder"), rowWith(location, locationBrowse));

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Create the project"));
    box->button(QDialogButtonBox::Cancel)->setToolTip(QStringLiteral("Close without creating anything"));
    connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(box);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::filesystem::path root = pathFrom(gameRoot->text());
    if (!ContentRoot::looksLikeGameRoot(root)) {
        QMessageBox::warning(
            this, QStringLiteral("New project"),
            QStringLiteral("The folder does not look like a game installation (Resources and Maps expected)."));
        return;
    }
    const std::string projectName = name->text().trimmed().toStdString();
    const std::filesystem::path folder = pathFrom(location->text()) / projectName;
    project::ProjectFile project = project::ProjectFile::create(projectName, folder / (projectName + ".thproj"), root);
    if (Status s = project.save(); !s) {
        QMessageBox::warning(this, QStringLiteral("New project"), QString::fromStdString(s.error().message));
        return;
    }
    finish(project);
}

void LauncherWindow::browseProject()
{
    const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Open project"), QString(),
                                                      QStringLiteral("TowerHeart project (*.thproj)"));
    if (file.isEmpty()) {
        return;
    }
    Result<project::ProjectFile> loaded = project::ProjectFile::load(pathFrom(file));
    if (!loaded) {
        QMessageBox::warning(this, QStringLiteral("Open project"), QString::fromStdString(loaded.error().message));
        return;
    }
    finish(*loaded);
}

void LauncherWindow::finish(const project::ProjectFile& project)
{
    if (!ContentRoot::looksLikeGameRoot(project.gameRoot)) {
        QMessageBox::warning(
            this, QStringLiteral("Open project"),
            QStringLiteral("The game folder of this project is missing:\n%1").arg(pathText(project.gameRoot)));
        return;
    }
    emit projectChosen(project);
    close();
}

} // namespace th::app
