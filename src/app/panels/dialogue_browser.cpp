#include "dialogue_browser.hpp"

#include "src/app_context.hpp"
#include "src/dialogue_index.hpp"
#include "src/icons.hpp"

#include <th/core/asset.hpp>
#include <th/core/content_root.hpp>
#include <th/core/strings.hpp>

#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace th::app {

namespace {

constexpr int kRoleRef = Qt::UserRole + 1;
constexpr int kRoleFileName = Qt::UserRole + 2;

} // namespace

DialogueBrowser::DialogueBrowser(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search dialogue (scene or file)..."));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Filter the tree below by scene or file name"));

    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({QStringLiteral("Dialogue"), QStringLiteral("Info")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->setUniformRowHeights(true);
    m_tree->setIconSize(smallIconSize(*this));

    m_count = new QLabel;
    m_count->setObjectName(QStringLiteral("hint"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_search);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_count);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { applyFilter(); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        const QVariant ref = item->data(0, kRoleRef);
        if (ref.isValid()) {
            // the line plays; browsing takes the preview tab, Ctrl a tab of its own
            const bool own = QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
            m_context.openAssetToPlay(AssetRef::fromString(ref.toString().toStdString()),
                                      own ? TabUse::Kept : TabUse::Preview);
        }
    });
    connect(&m_context, &AppContext::catalogReady, this, &DialogueBrowser::rebuild);
    connect(&m_context, &AppContext::projectClosed, this, [this]() {
        m_tree->clear();
        m_count->clear();
    });
}

void DialogueBrowser::rebuild()
{
    m_tree->clear();
    const project::Catalog* catalog = m_context.catalog();
    if (!catalog) {
        m_count->clear();
        return;
    }

    // Language/Apps/*.8ld are utility strings (Config, Launcher), not scenes;
    // only a direct child of Language/ can be a scene's companion.
    std::vector<std::filesystem::path> lightScripts;
    for (const ContentFile& cf : catalog->files()) {
        if (cf.kind == ContentKind::AmbientLight && cf.relative.parent_path().filename() == "Language") {
            lightScripts.push_back(cf.relative);
        }
    }

    const std::vector<DialogueLanguage> languages = buildDialogueTree(catalog->byKind(AssetKind::Speech), lightScripts);

    size_t totalLines = 0;
    for (const DialogueLanguage& language : languages) {
        auto* languageItem = new QTreeWidgetItem(
            m_tree, {QString::fromStdString(language.name), QStringLiteral("%1 scenes").arg(language.scenes.size())});
        for (const DialogueScene& scene : language.scenes) {
            const QString info = scene.hasLightingScript ? QStringLiteral("%1 lines, .8ld").arg(scene.lines.size())
                                                         : QStringLiteral("%1 lines").arg(scene.lines.size());
            auto* sceneItem = new QTreeWidgetItem(languageItem, {QString::fromStdString(scene.name), info});
            sceneItem->setIcon(0, iconForKind(AssetKind::Speech));
            for (const DialogueLine& line : scene.lines) {
                const QString label = line.name.matched
                                          ? QStringLiteral("%1/%2").arg(QString::fromStdString(line.name.line),
                                                                        QString::fromStdString(line.name.take))
                                          : QString::fromStdString(line.fileName);
                const QString sizeText =
                    QStringLiteral("%1 bytes").arg(QString::fromStdString(str::groupDigits(line.size)));
                auto* lineItem = new QTreeWidgetItem(sceneItem, {label, sizeText});
                lineItem->setIcon(0, iconForKind(AssetKind::Speech));
                lineItem->setToolTip(0, QString::fromStdString(line.fileName));
                lineItem->setData(0, kRoleFileName, QString::fromStdString(line.fileName));
                if (line.asset != nullptr) {
                    lineItem->setData(0, kRoleRef, QString::fromStdString(catalog->refOf(*line.asset).toString()));
                }
            }
            totalLines += scene.lines.size();
        }
        languageItem->setExpanded(true);
    }
    m_count->setText(QStringLiteral("%1 lines").arg(totalLines));
    applyFilter();
}

void DialogueBrowser::applyFilter()
{
    const std::string needle = str::toLower(m_search->text().toStdString());
    for (int li = 0; li < m_tree->topLevelItemCount(); ++li) {
        QTreeWidgetItem* languageItem = m_tree->topLevelItem(li);
        bool languageVisible = false;
        for (int si = 0; si < languageItem->childCount(); ++si) {
            QTreeWidgetItem* sceneItem = languageItem->child(si);
            const std::string sceneName = str::toLower(sceneItem->text(0).toStdString());
            const bool sceneNameMatches = needle.empty() || sceneName.find(needle) != std::string::npos;
            bool sceneVisible = sceneNameMatches; // a scene name match keeps every one of its lines
            for (int ci = 0; ci < sceneItem->childCount(); ++ci) {
                QTreeWidgetItem* lineItem = sceneItem->child(ci);
                const std::string fileName = str::toLower(lineItem->data(0, kRoleFileName).toString().toStdString());
                const bool lineVisible = sceneNameMatches || fileName.find(needle) != std::string::npos;
                lineItem->setHidden(!lineVisible);
                sceneVisible = sceneVisible || lineVisible;
            }
            sceneItem->setHidden(!sceneVisible);
            sceneItem->setExpanded(!needle.empty() && sceneVisible);
            languageVisible = languageVisible || sceneVisible;
        }
        languageItem->setHidden(!languageVisible);
    }
}

} // namespace th::app
