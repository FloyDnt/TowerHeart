#include "app_context.hpp"
#include "drop_audit.hpp"
#include "kept_audit.hpp"
#include "launcher_window.hpp"
#include "layout_state.hpp"
#include "main_window.hpp"
#include "perf_audit.hpp"
#include "shortcut_layout.hpp"
#include "switches.hpp"
#include "theme.hpp"
#include "tooltip_audit.hpp"
#include "tree_access.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/version.hpp>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QIcon>
#include <QStringList>
#include <QSurfaceFormat>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

void setSurfaceFormat()
{
    QSurfaceFormat format;
    format.setVersion(4, 5);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    // no samples here: a multisampled widget framebuffer cannot be the target
    // of the renderer's MSAA resolve blit; the resolve target supplies the AA
    QSurfaceFormat::setDefaultFormat(format);
}

void setUpApplication(th::app::TimedApplication& app)
{
    QApplication::setOrganizationName(QStringLiteral("TowerHeart"));
    QApplication::setApplicationName(QString::fromLatin1(th::kProductName));
    QApplication::setApplicationVersion(QString::fromLatin1(th::kVersionString));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));
    th::app::applyDarkTheme(app);
    // letter shortcuts of the menus and the panels on a non-Latin layout; the
    // filter belongs to the application so the launcher window is covered too
    app.installEventFilter(new th::app::ShortcutLayoutFilter(&app));
    // every tree answers a client of the accessibility after a row is shut
    app.installEventFilter(new th::app::TreeAccessFilter(&app));

    (void)th::log::addFileSink(th::file::userDataDir() / "logs");

    th::log::info("app", "{} {} started", th::kProductName, th::kVersionString);
    th::log::info("app", "user data directory: {}", th::file::toUtf8(th::file::userDataDir()));
}

/// The arguments of the run as UTF-8, the program first.
std::vector<std::string> utf8Arguments()
{
    std::vector<std::string> arguments;
    for (const QString& argument : QCoreApplication::arguments()) {
        arguments.push_back(argument.toStdString());
    }
    return arguments;
}

/// The project of TowerHeart.exe <project.thproj>; none when the run names
/// none or it does not load (logged), and the launcher opens instead.
std::optional<th::project::ProjectFile> projectNamed(const std::string& path)
{
    if (path.empty()) {
        return std::nullopt;
    }
    th::Result<th::project::ProjectFile> project =
        th::project::ProjectFile::load(std::filesystem::path(QString::fromStdString(path).toStdWString()));
    if (!project) {
        th::log::error("app", "{}", project.error().message);
        return std::nullopt;
    }
    return std::move(*project);
}

/// The preset of --layout-preset, looked up ahead of the window, which
/// restores the saved panel layout only when no preset is going to replace it.
std::optional<th::app::LayoutPreset> takeLayoutPreset(th::app::Switches& switches)
{
    if (switches.layoutPreset.empty()) {
        return std::nullopt;
    }
    const std::string name = std::exchange(switches.layoutPreset, std::string());
    std::optional<th::app::LayoutPreset> preset = th::app::findLayoutPreset(name);
    if (!preset) {
        th::log::error("app", "unknown layout preset: {}", name);
    }
    return preset;
}

/// --audit drop=<template id> on the main window of a project named on the
/// command line; logged and left when there is none or the id is no number.
void startDropAudit(const QString& audit, th::app::AppContext& context, QWidget* window)
{
    bool numeric = false;
    const uint templateId = audit.section(QLatin1Char('='), 1).trimmed().toUInt(&numeric);
    if (window == nullptr || !numeric) {
        th::log::error("app", "--audit {}: expected drop=<template id> and a project to open", audit.toStdString());
        return;
    }
    new th::app::DropAudit(context, *window, templateId);
}

/// Run once every window the switches build is up: --audit tooltips is the
/// only way any of this reads a tooltip back, since neither a PrintWindow
/// screenshot nor a Qt-free test can see one; --audit drop hands the window
/// a template drag that no addressed input can make.
void runAudit(const QString& audit, bool perf, th::app::AppContext& context, QWidget* window)
{
    const QString name = audit.trimmed();
    if (name.compare(QStringLiteral("tooltips"), Qt::CaseInsensitive) == 0) {
        th::app::auditTooltips();
    } else if (name.startsWith(QStringLiteral("drop"), Qt::CaseInsensitive)) {
        startDropAudit(name, context, window);
    } else if (!audit.isEmpty() && !perf && name.compare(QStringLiteral("tabs"), Qt::CaseInsensitive) != 0 &&
               name.compare(QStringLiteral("kept"), Qt::CaseInsensitive) != 0) {
        th::log::error("app", "unknown audit: {}", audit.toStdString());
    }
}

} // namespace

int main(int argc, char** argv)
{
    // the clock --audit perf reports against: as close to the start of the
    // process as the program gets
    QElapsedTimer sinceStart;
    sinceStart.start();
    setSurfaceFormat();
    th::app::TimedApplication app(argc, argv);
    setUpApplication(app);

    th::app::ParsedSwitches parsed = th::app::parseSwitches(utf8Arguments());
    const QString audit = QString::fromStdString(parsed.switches.audit);
    th::app::AppContext context;
    std::unique_ptr<th::app::MainWindow> mainWindow;
    th::app::PerfAudit* perfAudit = nullptr;
    if (audit.trimmed().compare(QStringLiteral("perf"), Qt::CaseInsensitive) == 0) {
        // before the window: the catalog starts with the window, and the
        // audit has to be listening by then
        perfAudit = new th::app::PerfAudit(app, context, sinceStart, !parsed.switches.opens.empty());
    }
    // the switches belong to the window the run starts with, whichever way the
    // project reaches it: the launcher opens the same window, and a switch
    // dropped there is a switch the run silently ignores
    auto openMainWindow = [&](const th::project::ProjectFile& project) {
        const std::optional<th::app::LayoutPreset> preset = takeLayoutPreset(parsed.switches);
        mainWindow = std::make_unique<th::app::MainWindow>(context, preset);
        // the window holds the Console now, so the line reaches it as well as the file
        for (const th::Error& refused : std::exchange(parsed.refused, {})) {
            th::log::warning("app", "{}", refused.message);
        }
        if (perfAudit != nullptr) {
            perfAudit->attach(*mainWindow);
        }
        if (audit.trimmed().compare(QStringLiteral("tabs"), Qt::CaseInsensitive) == 0) {
            new th::app::TabsAudit(app, context, *mainWindow);
        }
        if (audit.trimmed().compare(QStringLiteral("kept"), Qt::CaseInsensitive) == 0) {
            new th::app::KeptAudit(app, context, *mainWindow);
        }
        mainWindow->show();
        mainWindow->openProject(project);
        mainWindow->applySwitches(std::exchange(parsed.switches, th::app::Switches{}), preset);
    };
    if (const std::optional<th::project::ProjectFile> project = projectNamed(parsed.switches.project)) {
        openMainWindow(*project);
        runAudit(audit, perfAudit != nullptr, context, mainWindow.get());
        return app.exec();
    }
    auto* launcher = new th::app::LauncherWindow;
    launcher->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(launcher, &th::app::LauncherWindow::projectChosen, &app, openMainWindow);
    launcher->show();
    runAudit(audit, perfAudit != nullptr, context, nullptr);
    return app.exec();
}
