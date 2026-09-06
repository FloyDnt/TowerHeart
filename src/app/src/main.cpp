#include "app_context.hpp"
#include "launcher_window.hpp"
#include "main_window.hpp"
#include "theme.hpp"

#include <th/core/asset.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/version.hpp>

#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QStringList>
#include <QSurfaceFormat>

#include <filesystem>
#include <memory>

int main(int argc, char** argv)
{
    QSurfaceFormat format;
    format.setVersion(4, 5);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    // no samples here: a multisampled widget framebuffer cannot be the target
    // of the renderer's MSAA resolve blit; the resolve target supplies the AA
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("TowerHeart"));
    QApplication::setApplicationName(QString::fromLatin1(th::kProductName));
    QApplication::setApplicationVersion(QString::fromLatin1(th::kVersionString));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));
    th::app::applyDarkTheme(app);

    (void)th::log::addFileSink(th::file::userDataDir() / "logs");

    th::app::AppContext context;
    std::unique_ptr<th::app::MainWindow> mainWindow;

    auto openMainWindow = [&](const th::project::ProjectFile& project) {
        mainWindow = std::make_unique<th::app::MainWindow>(context);
        mainWindow->show();
        mainWindow->openProject(project);
    };

    th::log::info("app", "{} {} started", th::kProductName, th::kVersionString);
    th::log::info("app", "user data directory: {}", th::file::toUtf8(th::file::userDataDir()));

    // TowerHeart.exe <project.thproj> skips the launcher; --open "<file>|<chunk>"
    // opens the document that fits that asset as soon as the catalog can resolve
    // the key, and a chunk spelled "script:<name>" opens one Lua chunk of that
    // file instead (a record name on a map, a record chunk or name in a pack, or
    // the number of the chunk in the file; an .omp file also raises the map,
    // so Mentions and the Map panel have it to show against), a chunk spelled "xml" (or
    // "xml:<item>" for one of System.psp's extra text items) opens the editor
    // XML block of that pack instead, --xml "view=formatted|stored,find=<text>"
    // says how to show it, --play "<name>" starts one of its animations as soon as it is
    // open, --part N highlights one part of it (the Material section of the
    // inspector follows that highlight), --overlays "skeleton,bounds" switches
    // viewer overlays on beforehand, --texture "channel=a,face=3" says how the
    // picture is to be shown, --view front|side|top points the camera at a
    // preset once the model of --open finishes loading, --map-show
    // "no-helpers,no-spawners,no-cameras" moves the switches of the Map panel
    // once a map is open, families by their labels plus helpers, spawns and
    // cameras, --map-env "<name part>" picks the environment variant of
    // the map by preset name, --map-select "<name|id>" selects one entity of
    // it, --script "<record>[,view=source|listing|stored][,find=<text>]
    // [,mention=<name>]" opens one script of the open map and says how to show
    // it, --document localization|quests opens a document
    // of the text of the game the way its View menu entry does and searches it
    // for the text behind a colon (all of them stand in for the addressed
    // keyboard
    // and mouse input the GUI automation rules keep off the owner's desktop)
    const QStringList arguments = QCoreApplication::arguments();
    QString openKey;
    QString playName;
    QString overlays;
    QString textureView;
    QString cameraView;
    QString mapShow;
    QString mapEnvironment;
    QString document;
    QString mapSelect;
    QString scriptView;
    QString xmlView;
    int part = -1;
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
        } else if (arguments.at(i) == QStringLiteral("--map-select")) {
            mapSelect = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--script")) {
            scriptView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--xml")) {
            xmlView = arguments.at(i + 1);
        } else if (arguments.at(i) == QStringLiteral("--document")) {
            document = arguments.at(i + 1);
        }
    }
    if (arguments.size() > 1 && arguments.at(1).endsWith(QStringLiteral(".thproj"), Qt::CaseInsensitive)) {
        th::Result<th::project::ProjectFile> project =
            th::project::ProjectFile::load(std::filesystem::path(arguments.at(1).toStdWString()));
        if (project) {
            openMainWindow(*project);
            if (!overlays.isEmpty()) {
                mainWindow->applyOverlays(overlays);
            }
            if (!textureView.isEmpty()) {
                mainWindow->applyTextureView(textureView);
            }
            if (!cameraView.isEmpty()) {
                mainWindow->applyCameraView(cameraView);
            }
            if (!mapShow.isEmpty()) {
                mainWindow->applyMapShow(mapShow);
            }
            if (!mapEnvironment.isEmpty()) {
                mainWindow->applyMapEnvironment(mapEnvironment);
            }
            if (!mapSelect.isEmpty()) {
                mainWindow->applyMapSelect(mapSelect);
            }
            if (!scriptView.isEmpty()) {
                mainWindow->applyScript(scriptView);
            }
            if (!xmlView.isEmpty()) {
                mainWindow->applyXml(xmlView);
            }
            if (!document.isEmpty()) {
                mainWindow->showDocument(document);
            }
            if (!openKey.isEmpty()) {
                if (!playName.isEmpty()) {
                    context.playAnimationWhenOpened(playName);
                }
                if (part >= 0) {
                    context.selectPartWhenOpened(part);
                }
                context.openAssetWhenReady(th::AssetRef::fromString(openKey.toStdString()));
            }
            return app.exec();
        }
        th::log::error("app", "{}", project.error().message);
    }

    auto* launcher = new th::app::LauncherWindow;
    launcher->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(launcher, &th::app::LauncherWindow::projectChosen, &app, openMainWindow);
    launcher->show();
    return app.exec();
}
