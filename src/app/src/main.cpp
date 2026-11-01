#include "app_context.hpp"
#include "launcher_window.hpp"
#include "layout_state.hpp"
#include "main_window.hpp"
#include "perf_audit.hpp"
#include "shortcut_layout.hpp"
#include "theme.hpp"
#include "toast_queue.hpp"
#include "tooltip_audit.hpp"

#include <th/core/asset.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/version.hpp>
#include <th/export/export_preset.hpp>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QIcon>
#include <QStringList>
#include <QSurfaceFormat>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

int main(int argc, char** argv)
{
    // the clock --audit perf reports against: as close to the start of the
    // process as the program gets
    QElapsedTimer sinceStart;
    sinceStart.start();

    QSurfaceFormat format;
    format.setVersion(4, 5);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    // no samples here: a multisampled widget framebuffer cannot be the target
    // of the renderer's MSAA resolve blit; the resolve target supplies the AA
    QSurfaceFormat::setDefaultFormat(format);

    th::app::TimedApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("TowerHeart"));
    QApplication::setApplicationName(QString::fromLatin1(th::kProductName));
    QApplication::setApplicationVersion(QString::fromLatin1(th::kVersionString));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));
    th::app::applyDarkTheme(app);
    // letter shortcuts of the menus and the panels on a non-Latin layout; the
    // filter belongs to the application so the launcher window is covered too
    app.installEventFilter(new th::app::ShortcutLayoutFilter(&app));

    (void)th::log::addFileSink(th::file::userDataDir() / "logs");

    th::log::info("app", "{} {} started", th::kProductName, th::kVersionString);
    th::log::info("app", "user data directory: {}", th::file::toUtf8(th::file::userDataDir()));

    // TowerHeart.exe <project.thproj> skips the launcher; --open "<file>|<chunk>"
    // opens the document that fits that asset as soon as the catalog can resolve
    // the key, and a chunk spelled "script:<name>" opens one Lua chunk of that
    // file instead (a record name on a map, a record chunk or name in a pack,
    // the field path of a campaign record of the system pack, or
    // the number of the chunk in the file; an .omp file also raises the map,
    // so Mentions and the Map panel have it to show against), a chunk spelled "xml" (or
    // "xml:<item>" for one of System.psp's extra text items) opens the editor
    // XML block of that pack instead, --xml "view=formatted|stored,find=<text>"
    // says how to show it, --play "<name>" starts one of its animations as soon as it is
    // open, --part N highlights one part of it (the Material section of the
    // inspector follows that highlight), --overlays "skeleton,bounds" switches
    // viewer overlays on beforehand, --texture "channel=a,face=3" says how the
    // picture is to be shown, --view front|side|top points the camera at a
    // preset once the model of --open finishes loading ("top,selected" then
    // frames the entity --map-select names), --map-show
    // "no-helpers,no-spawners,no-cameras" moves the switches of the Map panel
    // once a map is open, families by their labels plus helpers, spawns,
    // cameras, links, calls, lights and zones, --map-env "<name part>" picks the environment variant of the
    // map by preset name, --map-select "<name|id>" selects one entity of it,
    // --outliner "search=<text>,select=<id>,ctrl=<id>,hide=<group>,..." runs
    // steps of the Outliner panel on the open map in order (see
    // OutlinerPanel::applySwitch),
    // --script "<record>[,view=source|listing|stored][,find=<text>]
    // [,mention=<name>]" opens one script of the open map and says how to show
    // it, --lab "<file>|<chunk>[,view=hex|tree|stats|find][,select=<field
    // path>][,find=f32:lo:hi|i32:N|bytes:<hex>|text:<string>][,offset=N]"
    // opens the Format Lab on those bytes (a switch of its own: it reads the
    // pack itself and needs no catalog, so a run naming --lab and --open both
    // ends on the document of --open), --document localization|quests opens a
    // document of the text of the
    // game the way its View menu entry does and searches it for the text
    // behind a colon, --document "cutscene:<map>|<body>|<event>" raises the
    // Cutscenes panel of the open map and picks that scene (and, behind a
    // second bar, one event of it by label or as "#N"; --play "<seconds>"
    // beside it sets the clock of that scene and shows the frame, paused),
    // --sound "play,loop=off,volume=40,seek=1.5" moves the
    // transport of the sound document ("variant" or "all" presses that button
    // of a sound action --open names, once its events are listed) and --video "play,seek=20,volume=40,
    // step=2" that of the video document, --layout-preset
    // "default|models|map|text" applies a Window > Layout preset in place of
    // the saved panel layout (the saved window geometry stays),
    // case-insensitively, before the switches above (an unknown name is logged
    // and the saved layout is restored), --console
    // "show,level=warning,category=app,find=layout" raises the Console dock
    // ("show") and sets its filter from the rest (see parseConsoleFilter; a
    // bad field is logged and the filter is left as it was), --settings
    // "show,grid=off,msaa=8,background=#404040,fly-speed=30,volume=40,
    // export-preset=Unity,export-layout=flat,export-overwrite=on,
    // log-level=debug" opens the Settings dialog ("show") and applies the
    // rest for this run alone, without writing the store (a bad field is
    // logged and nothing changes), --export "folder=<folder>[,preset=<name>]
    // [,layout=mirror|flat]" exports the asset --open names as soon as the
    // catalog can resolve it, with the settings' own export preset, layout and
    // overwrite unless the switch overrides the preset or the layout (needs
    // --open; without it the switch is only logged), --audit tooltips walks
    // every top level window once the switches above have run and logs every
    // QAction, button, combo box, line edit, slider and spin box that carries
    // no real tooltip, plus a final count, --audit perf times the run to the
    // catalog, to the open map and to its first frame, logs every stall of the
    // UI thread over 100 ms with its receiver, the peak memory, and quits once
    // the scene has settled (all of them
    // stand in for the addressed keyboard and mouse input the GUI automation
    // rules keep off the owner's desktop); --edit "<locator> <field> <value>"
    // edits the file of the asset --open names once it is open (repeatable,
    // applied in order: "entity=<id> position 1,2,3" on a map,
    // "record=<chunk> 36 1.8" on a record of a pack, "walk=<path> <value>",
    // "copy entity=<id> position=<x,y,z>", "remove entity=<id>"),
    // --add "template=<global id> position=<x,y,z> [group=<name>]" adds an
    // entity from a template the same way (the --edit line "add ..."),
    // --select "<id>,<id>,..." selects those entities of the map (the first
    // the current one) and --box "x0,y0,x1,y1" the ones whose position a box
    // of the viewport holds (logical pixels), --drag "<id> dx,dz" drags that
    // entity of the map by dx, dz units over the ground, --nudge "<id>
    // dx,dy,dz" moves it the way the arrow keys do, --rotate "<id> x|y|z
    // degrees" turns it by a ring of the gizmo and --move-axis "<id> x|y|z
    // units" moves it along an arrow, all through the code of the mouse and
    // the keys and with the whole selection when the entity is in it
    // (repeatable, in the order given, after the --edit lines),
    // --undo presses Edit > Undo once the edits have landed (repeatable),
    // --hover "<id> move-x|...|rotate-z|centre" then puts the pointer over a
    // handle of the gizmo of that entity and logs where each handle is taken,
    // and --save-mod "<folder>" then writes the edited files into that folder
    // the way File > Save as mod folder does; --edit "text=<key> <language>
    // <text>" sets a string of a table and needs no --open (with --document
    // text the Localization document shows the cell)
    const QStringList arguments = QCoreApplication::arguments();
    QString openKey;
    QString playName;
    QString overlays;
    QString textureView;
    QString cameraView;
    QString mapShow;
    QString mapEnvironment;
    QString soundPlayback;
    QString videoPlayback;
    QString document;
    QString mapSelect;
    QString outliner;
    QString scriptView;
    QString xmlView;
    QString labSwitch;
    QString layoutPreset;
    QString consoleSettings;
    QString appSettings;
    QString exportSwitch;
    QString audit;
    QStringList edits;
    QList<th::app::EntitySwitch> moves;
    QString hover;
    int undo = 0;
    QString saveMod;
    int part = -1;
    for (int i = 1; i < arguments.size(); ++i) {
        if (arguments.at(i) == QStringLiteral("--undo")) {
            ++undo; // takes no value, so the loop below that pairs them would miss a last one
        }
    }
    for (int i = 1; i + 1 < arguments.size(); ++i) {
        if (arguments.at(i) == QStringLiteral("--open")) {
            openKey = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--play")) {
            playName = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--part")) {
            part = arguments.at(i + 1).toInt();
        } else if (arguments.at(i) == QStringLiteral("--overlays")) {
            overlays = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--texture")) {
            textureView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--view")) {
            cameraView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--map-show")) {
            mapShow = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--map-env")) {
            mapEnvironment = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--sound")) {
            soundPlayback = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--video")) {
            videoPlayback = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--map-select")) {
            mapSelect = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--outliner")) {
            outliner = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--script")) {
            scriptView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--xml")) {
            xmlView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--lab")) {
            labSwitch = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--document")) {
            document = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--layout-preset")) {
            layoutPreset = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--console")) {
            consoleSettings = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--settings")) {
            appSettings = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--export")) {
            exportSwitch = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--audit")) {
            audit = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--edit")) {
            edits << arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--add")) {
            edits << QStringLiteral("add ") + arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--drag") || arguments.at(i) == QStringLiteral("--nudge") ||
                   arguments.at(i) == QStringLiteral("--rotate") || arguments.at(i) == QStringLiteral("--move-axis") ||
                   arguments.at(i) == QStringLiteral("--select") || arguments.at(i) == QStringLiteral("--box")) {
            moves.append(th::app::EntitySwitch{arguments.at(i), arguments.at(i + 1)});
        } else if (arguments.at(i) == QStringLiteral("--hover")) {
            hover = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--save-mod")) {
            saveMod = arguments.at(i + 1);
        }
    }

    th::app::AppContext context;
    std::unique_ptr<th::app::MainWindow> mainWindow;
    th::app::PerfAudit* perfAudit = nullptr;
    if (audit.trimmed().compare(QStringLiteral("perf"), Qt::CaseInsensitive) == 0) {
        // before the window: the catalog starts with the window, and the
        // audit has to be listening by then
        perfAudit = new th::app::PerfAudit(app, context, sinceStart, !openKey.isEmpty());
    }

    // the switches belong to the window the run starts with, whichever way the
    // project reaches it: the launcher opens the same window, and a switch
    // dropped there is a switch the run silently ignores
    auto openMainWindow = [&](const th::project::ProjectFile& project) {
        // looked up ahead of the window, which restores the saved panel
        // layout only when no preset is going to replace it
        std::optional<th::app::LayoutPreset> preset;
        if (!layoutPreset.isEmpty()) {
            const QString name = std::exchange(layoutPreset, QString());
            preset = th::app::findLayoutPreset(name.toStdString());
            if (!preset) {
                th::log::error("app", "unknown layout preset: {}", name.toStdString());
            }
        }
        mainWindow = std::make_unique<th::app::MainWindow>(context, preset);
        if (perfAudit != nullptr) {
            perfAudit->attach(*mainWindow);
        }
        mainWindow->show();
        mainWindow->openProject(project);
        // before the switches below: they are about this document, these are
        // about the window they open in
        if (!appSettings.isEmpty()) {
            mainWindow->applySettingsSwitch(std::exchange(appSettings, QString()));
        }
        if (preset) {
            mainWindow->applyLayoutPreset(*preset);
        }
        if (!consoleSettings.isEmpty()) {
            mainWindow->applyConsole(std::exchange(consoleSettings, QString()));
        }
        if (!overlays.isEmpty()) {
            mainWindow->applyOverlays(std::exchange(overlays, QString()));
        }
        if (!textureView.isEmpty()) {
            mainWindow->applyTextureView(std::exchange(textureView, QString()));
        }
        if (!cameraView.isEmpty()) {
            mainWindow->applyCameraView(std::exchange(cameraView, QString()));
        }
        if (!mapShow.isEmpty()) {
            mainWindow->applyMapShow(std::exchange(mapShow, QString()));
        }
        if (!mapEnvironment.isEmpty()) {
            mainWindow->applyMapEnvironment(std::exchange(mapEnvironment, QString()));
        }
        if (!mapSelect.isEmpty()) {
            mainWindow->applyMapSelect(std::exchange(mapSelect, QString()));
        }
        if (!outliner.isEmpty()) {
            mainWindow->applyOutliner(std::exchange(outliner, QString()));
        }
        if (!scriptView.isEmpty()) {
            mainWindow->applyScript(std::exchange(scriptView, QString()));
        }
        if (!xmlView.isEmpty()) {
            mainWindow->applyXml(std::exchange(xmlView, QString()));
        }
        if (!document.isEmpty()) {
            // a cutscene takes --play as the seconds to set its clock to, so
            // the switch is not left for an animation of --open
            if (!playName.isEmpty() && document.trimmed().startsWith(QStringLiteral("cutscene"), Qt::CaseInsensitive)) {
                mainWindow->applyCutscenePlay(std::exchange(playName, QString()));
            }
            mainWindow->showDocument(std::exchange(document, QString()));
        }
        if (!soundPlayback.isEmpty()) {
            mainWindow->applySound(std::exchange(soundPlayback, QString()));
        }
        if (!videoPlayback.isEmpty()) {
            mainWindow->applyVideo(std::exchange(videoPlayback, QString()));
        }
        if (!labSwitch.isEmpty()) {
            mainWindow->applyLab(std::exchange(labSwitch, QString()));
        }
        if (!openKey.isEmpty()) {
            if (!playName.isEmpty()) {
                context.playAnimationWhenOpened(std::exchange(playName, QString()));
            }
            if (part >= 0) {
                context.selectPartWhenOpened(std::exchange(part, -1));
            }
            const th::AssetRef ref = th::AssetRef::fromString(std::exchange(openKey, QString()).toStdString());
            // before the asset opens, so the switches see it arrive
            mainWindow->applyEditSwitches(
                ref, std::exchange(edits, QStringList()), std::exchange(undo, 0), std::exchange(saveMod, QString()),
                std::exchange(moves, QList<th::app::EntitySwitch>()), std::exchange(hover, QString()));
            if (!exportSwitch.isEmpty()) {
                const th::Result<th::app::ExportSwitch> parsed =
                    th::app::parseExportSwitch(std::exchange(exportSwitch, QString()).toStdString());
                if (!parsed) {
                    th::log::error("app", "{}", parsed.error().message);
                } else {
                    // the same overlay order the export dialog follows: the
                    // settings' own preset/layout/overwrite, then the fields the
                    // switch actually named on top of them
                    const th::app::AppSettings& settings = context.settings();
                    th::exporter::ExportOptions options;
                    options.outputDir = th::file::fromUtf8(parsed->folder);
                    options.overwrite = settings.exportOverwrite;
                    const std::string presetName = parsed->preset.value_or(settings.exportPreset);
                    const th::exporter::ExportLayout layout = parsed->layout.value_or(settings.exportLayout);
                    if (presetName != "Custom") {
                        if (const th::Result<th::exporter::ExportOptions> withPreset =
                                th::exporter::applyPreset(presetName, options)) {
                            options = *withPreset;
                        }
                    }
                    context.exportAssetWhenReady(ref, std::move(options), layout);
                }
            }
            context.openAssetWhenReady(ref);
        } else if (!exportSwitch.isEmpty()) {
            th::log::error("app", "--export needs --open to name what it exports");
        }
        // strings name their table by the key, so they need no --open
        if (!edits.isEmpty() && moves.isEmpty() && hover.isEmpty() &&
            std::all_of(edits.begin(), edits.end(),
                        [](const QString& edit) { return edit.trimmed().startsWith(QStringLiteral("text=")); })) {
            mainWindow->applyTextEditSwitches(std::exchange(edits, QStringList()), std::exchange(undo, 0),
                                              std::exchange(saveMod, QString()));
        }
        if (!edits.isEmpty() || undo > 0 || !saveMod.isEmpty() || !moves.isEmpty() || !hover.isEmpty()) {
            th::log::error("app", "--edit, --add, --select, --box, --drag, --nudge, --rotate, --move-axis, --undo, "
                                  "--hover and --save-mod need --open to name the file they edit");
        }
    };

    // run once every window the switches above build is up: --audit tooltips
    // is the only way any of this reads a tooltip back, since neither a
    // PrintWindow screenshot nor a Qt-free test can see one
    const auto runAudit = [&audit, perfAudit]() {
        if (audit.trimmed().compare(QStringLiteral("tooltips"), Qt::CaseInsensitive) == 0) {
            th::app::auditTooltips();
        } else if (!audit.isEmpty() && perfAudit == nullptr) {
            th::log::error("app", "unknown audit: {}", audit.toStdString());
        }
    };

    if (arguments.size() > 1 && arguments.at(1).endsWith(QStringLiteral(".thproj"), Qt::CaseInsensitive)) {
        th::Result<th::project::ProjectFile> project =
            th::project::ProjectFile::load(std::filesystem::path(arguments.at(1).toStdWString()));
        if (project) {
            openMainWindow(*project);
            runAudit();
            return app.exec();
        }
        th::log::error("app", "{}", project.error().message);
    }

    auto* launcher = new th::app::LauncherWindow;
    launcher->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(launcher, &th::app::LauncherWindow::projectChosen, &app, openMainWindow);
    launcher->show();
    runAudit();
    return app.exec();
}
