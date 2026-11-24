#include "map_panel.hpp"

#include "dock_scroll_area.hpp"
#include "src/app_context.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/render/map_calls.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/map_zones.hpp>
#include <th/save/slot.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace th::app {
namespace {

QString counted(size_t count)
{
    return QString::fromStdString(str::groupDigits(count));
}

/// Side of the colour swatch in front of a family switch.
constexpr int kSwatchSize = 12;

/// The family colour as a widget sees it. The palette is linear, because the
/// shader encodes it to sRGB itself; a widget colour is already a screen one.
QColor screenColor(const glm::vec4& color)
{
    const auto channel = [](float linear) {
        const float encoded = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        return static_cast<int>(std::clamp(encoded, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return QColor(channel(color.r), channel(color.g), channel(color.b));
}

QIcon swatch(const glm::vec4& color)
{
    return colorSwatch(color);
}

/// "1 marker", "208 markers".
QString plural(quint64 count, const QString& one, const QString& many)
{
    return QStringLiteral("%1 %2").arg(counted(static_cast<size_t>(count)), count == 1 ? one : many);
}

/// Row label of one environment variant: the preset name plus where the map
/// takes it from.
QString environmentLabel(const render::MapEnvironmentChoice& choice)
{
    QString source;
    switch (choice.source) {
    case render::EnvironmentSource::Start: source = QStringLiteral("start"); break;
    case render::EnvironmentSource::Editor: source = QStringLiteral("editor"); break;
    case render::EnvironmentSource::Zone: source = QStringLiteral("zone"); break;
    }
    return QStringLiteral("%1 (%2)").arg(QString::fromStdString(choice.look.name), source);
}

} // namespace

QIcon colorSwatch(const glm::vec4& color)
{
    QPixmap pixmap(kSwatchSize, kSwatchSize);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(screenColor(color));
    const qreal half = kSwatchSize / 2.0;
    const QPointF diamond[4] = {{half, 0.5}, {kSwatchSize - 0.5, half}, {half, kSwatchSize - 0.5}, {0.5, half}};
    painter.drawPolygon(diamond, 4);
    return QIcon(pixmap);
}

MapPanel::MapPanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No map open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

    auto* shown = new QLabel(QStringLiteral("Show"));
    shown->setObjectName(QStringLiteral("hint"));

    auto* switches = new QVBoxLayout;
    switches->setContentsMargins(0, 0, 0, 0);
    switches->setSpacing(2);
    addChoiceBoxes(switches);
    switches->addWidget(shown);
    m_families.reserve(render::kFamilyCount);
    for (const map::EntityFamily family : render::kEntityFamilies) {
        // the labels carry the entity counts of the open map, so refresh()
        // writes them
        auto* box = new QCheckBox;
        box->setChecked(true);
        box->setIcon(swatch(render::familyColor(family)));
        box->setToolTip(QStringLiteral("Show entities of this family, marked with the same colour in the viewport"));
        m_families.push_back(box);
        switches->addWidget(box);
    }
    m_helpers = new QCheckBox(QStringLiteral("Editor helpers"));
    m_helpers->setChecked(true);
    m_helpers->setToolTip(QStringLiteral("The stand-in models the map editor draws for waypoints, triggers, lights, "
                                         "sound spheres and navigation blockers. Switched off, those entities show "
                                         "their family marker instead."));
    switches->addWidget(m_helpers);

    auto* layersLabel = new QLabel(QStringLiteral("Layers"));
    layersLabel->setObjectName(QStringLiteral("hint"));
    switches->addWidget(layersLabel);
    m_spawns = new QCheckBox;
    m_spawns->setChecked(true);
    m_spawns->setIcon(swatch(render::spawnPointColor()));
    // the label and the tooltip of this one carry counts, so refresh() writes them
    switches->addWidget(m_spawns);
    m_cameras = new QCheckBox;
    m_cameras->setChecked(true);
    m_cameras->setIcon(swatch(render::cameraColor()));
    m_cameras->setToolTip(
        QStringLiteral("Cameras the cutscenes of the map cut between. The needle of a marker points the way that "
                       "camera looks."));
    switches->addWidget(m_cameras);
    m_links = new QCheckBox;
    m_links->setChecked(true);
    m_links->setIcon(swatch(render::referenceLinkColor()));
    // the label and the tooltip of this one carry counts, so refresh() writes them
    switches->addWidget(m_links);
    m_calls = new QCheckBox;
    m_calls->setChecked(true);
    m_calls->setIcon(swatch(render::callColor(map::CallFamily::Move)));
    // the label and the tooltip of this one carry counts, so refresh() writes them
    switches->addWidget(m_calls);
    m_lights = new QCheckBox;
    m_lights->setChecked(true);
    m_lights->setIcon(swatch(render::pointLightColor()));
    m_lights->setToolTip(QStringLiteral("Point lights of the map: a marker where each one shines from, and the "
                                        "five nearest to the view in the shading of the terrain, the way the "
                                        "game lights its landscape."));
    switches->addWidget(m_lights);
    m_zones = new QCheckBox;
    m_zones->setChecked(true);
    m_zones->setIcon(swatch(render::zoneColor()));
    // the label and the tooltip of this one carry counts, so refresh() writes them
    switches->addWidget(m_zones);

    auto* groupsLabel = new QLabel(QStringLiteral("Groups"));
    groupsLabel->setObjectName(QStringLiteral("hint"));
    auto* all = new QPushButton(QStringLiteral("Select all"));
    all->setToolTip(QStringLiteral("Draw every group except BASE, which is always drawn"));
    auto* none = new QPushButton(QStringLiteral("Select none"));
    none->setToolTip(QStringLiteral("Hide every group except BASE, which is always drawn"));
    auto* groupHeader = new QHBoxLayout;
    groupHeader->setContentsMargins(0, 0, 0, 0);
    groupHeader->addWidget(groupsLabel);
    groupHeader->addStretch(1);
    groupHeader->addWidget(all);
    groupHeader->addWidget(none);

    m_groups = new QListWidget;
    m_groups->setAlternatingRowColors(true);
    m_groups->setSelectionMode(QAbstractItemView::NoSelection);
    m_groups->setToolTip(QStringLiteral("Object groups of the map file; BASE holds the static level, the rest are "
                                        "states the scripts switch between"));

    m_counts = new QLabel;
    m_counts->setObjectName(QStringLiteral("hint"));
    m_counts->setWordWrap(true);

    m_selection = new QLabel;
    m_selection->setToolTip(QStringLiteral("The entities selected on the map: Ctrl+click adds or takes one out, "
                                           "Shift+click adds, a box over empty ground selects, Esc clears"));
    m_selection->setVisible(false);

    auto* bodyLayout = new QVBoxLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(4);
    bodyLayout->addLayout(switches);
    bodyLayout->addLayout(groupHeader);
    bodyLayout->addWidget(m_groups, 1);
    bodyLayout->addWidget(m_counts);
    bodyLayout->addWidget(m_selection);
    m_body = new QWidget;
    m_body->setLayout(bodyLayout);

    auto* contents = new QWidget;
    auto* layout = new QVBoxLayout(contents);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    // the switches alone are taller than the room the Inspector above leaves
    // in a window that is not maximized: they scroll inside the dock
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(new DockScrollArea(contents));

    for (QCheckBox* box : m_families) {
        connect(box, &QCheckBox::toggled, this, [this](bool) { publish(); });
    }
    connect(m_helpers, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_spawns, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_cameras, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_links, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_calls, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_lights, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_zones, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_groups, &QListWidget::itemChanged, this, [this](QListWidgetItem*) { publish(); });
    connect(all, &QPushButton::clicked, this, [this]() { setAllGroups(true); });
    connect(none, &QPushButton::clicked, this, [this]() { setAllGroups(false); });

    connect(&m_context, &AppContext::mapClosed, this, &MapPanel::refresh);
    connect(&m_context, &AppContext::projectClosed, this, &MapPanel::refresh);
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
        const size_t count = m_context.mapSelection().size();
        m_selection->setText(count == 1 ? QStringLiteral("1 entity selected")
                                        : QStringLiteral("%1 entities selected").arg(count));
        m_selection->setVisible(count > 0);
    });

    refresh();
}

void MapPanel::addChoiceBoxes(QVBoxLayout* switches)
{
    const auto labelled = [switches](const QString& title, QComboBox* box, const QString& tip) {
        auto* label = new QLabel(title);
        label->setObjectName(QStringLiteral("hint"));
        switches->addWidget(label);
        box->setToolTip(tip);
        switches->addWidget(box);
        return label;
    };
    m_states = new QComboBox;
    labelled(QStringLiteral("Map state"), m_states,
             QStringLiteral("Map states of the file (item 35): picking one switches the groups the state puts at 1 on "
                            "and the ones it puts at 0 off, and leaves the rest as they are; the state the map starts "
                            "in is DEFAULT"));
    m_structureStates = new QComboBox;
    m_structureLabel = labelled(
        QStringLiteral("Structure states"), m_structureStates,
        QStringLiteral("The states of the structure pieces whose template lists them: every such piece is drawn with "
                       "the model of the state shown, and a piece with none in it is not drawn. Beside each number "
                       "the count of the pieces that have a model in it. A view of the tool, not a moment of the "
                       "game: the scripts set the pieces one by one, and the states of a map are of several kinds "
                       "(the look of the tower, a fill level, an upgrade, a style)"));
    addStageList(switches);
    addMetaInts(switches);
    m_environment = new QComboBox;
    labelled(QStringLiteral("Environment"), m_environment,
             QStringLiteral("Lighting variants of the map: the preset it starts with, the one the editor had "
                            "selected, and the ones its environment influencer zones switch to in the game"));
    connect(m_states, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_loading) {
            applyState(index - 1); // the first entry leaves the groups alone
        }
    });
    connect(m_environment, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_loading && index >= 0) {
            emit environmentSelected(index);
        }
    });
    connect(m_structureStates, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_loading && index >= 0) {
            m_context.setMapViewState(m_structureStates->itemData(index).toInt());
        }
    });
    connect(&m_context, &AppContext::mapReloaded, this,
            [this]() { refreshStructureStates(m_context.mapScene().get()); });
}

void MapPanel::addStageList(QVBoxLayout* switches)
{
    m_stage = new QListWidget;
    m_stage->setMaximumHeight(120);
    m_stageLabel = new QLabel(QStringLiteral("Stage"));
    m_stageLabel->setObjectName(QStringLiteral("hint"));
    switches->addWidget(m_stageLabel);
    switches->addWidget(m_stage);
    m_stage->setToolTip(
        QStringLiteral("A stage of the story: the scripts of the map that set the states of its pieces "
                       "(SetState with a piece and a number the byte code holds; no script is run), listed by "
                       "name. The checked ones are laid one over the other, the one that sets more pieces first and "
                       "by name between two that set as many, so a base comes before what is laid over it and a "
                       "later one wins a piece both set; the pieces none of them sets keep the Structure state. "
                       "Beside each script the count of the pieces it sets. A script that sets a piece to several "
                       "numbers, choosing by what the player owns, is not offered. Picking a map state checks the "
                       "script of its name with a leading _ where the map has one"));
    connect(m_stage, &QListWidget::itemChanged, this, [this](QListWidgetItem*) {
        if (!m_loading) {
            publishStage();
        }
    });
}

void MapPanel::addMetaInts(QVBoxLayout* switches)
{
    m_metaRow = new QWidget;
    auto* row = new QHBoxLayout(m_metaRow);
    row->setContentsMargins(0, 0, 0, 0);
    m_metaInts = new QLineEdit;
    m_metaInts->setPlaceholderText(QStringLiteral("Buy_Throne=3, Buy_Spikes=5"));
    m_metaInts->setToolTip(
        QStringLiteral("The meta ints of a profile the scripts read by GetMetaInt, as name=number pairs. A script "
                       "that sets a piece to several numbers without them (the bought blocks of the Tower) is read "
                       "again: its tests that compare an int given are decided, a site no path reaches sets "
                       "nothing, and the number GetMetaInt gives is the int; GetMetaBool reads the int of its name, "
                       "0 false and any other number true. Sites a test the ints do not decide may pass by set "
                       "nothing either. Enter lays the stage with them"));
    auto* slot = new QPushButton(QStringLiteral("Slot..."));
    slot->setToolTip(QStringLiteral("Read the meta ints of a save slot of a profile (slotN.osg.tzf); the file is "
                                    "read and never written"));
    row->addWidget(new QLabel(QStringLiteral("Meta ints")));
    row->addWidget(m_metaInts, 1);
    row->addWidget(slot);
    switches->addWidget(m_metaRow);
    connect(m_metaInts, &QLineEdit::returnPressed, this, [this]() { publishMetaInts(); });
    connect(slot, &QPushButton::clicked, this, [this]() { readSaveSlot(); });
    m_metaRow->setVisible(false);
}

void MapPanel::refreshMetaInts(const render::MapScene* scene)
{
    const bool reads = scene != nullptr && !scene->objects.metaIntsRead.empty();
    m_metaRow->setVisible(reads);
    if (scene == nullptr || m_metaInts->hasFocus()) {
        return;
    }
    m_metaInts->setText(QString::fromStdString(map::metaIntsText(scene->objects.stage.ints)));
    QStringList names;
    for (const std::string& name : scene->objects.metaIntsRead) {
        names << QString::fromStdString(name);
    }
    m_metaInts->setStatusTip(QStringLiteral("The scripts of this map read: %1").arg(names.join(QStringLiteral(", "))));
}

void MapPanel::publishMetaInts()
{
    const Result<map::MetaInts> ints = map::parseMetaInts(m_metaInts->text().toStdString());
    if (!ints) {
        log::warning("app", "meta ints: {}", ints.error().message);
        m_metaInts->setStyleSheet(QStringLiteral("color: #e06c5a;"));
        return;
    }
    m_metaInts->setStyleSheet({});
    m_context.setMapViewInts(*ints);
}

void MapPanel::readSaveSlot()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Read the meta ints of a save slot"), {},
                                                      QStringLiteral("Save slots (*.osg.tzf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    const Result<map::MetaInts> ints = save::metaIntsOf(file::fromUtf8(path.toStdString()), {});
    if (!ints) {
        log::warning("app", "save slot: {}", ints.error().message);
        return;
    }
    m_metaInts->setText(QString::fromStdString(map::metaIntsText(*ints)));
    m_metaInts->setStyleSheet({});
    m_context.setMapViewInts(*ints);
}

void MapPanel::refreshStage(const render::MapScene* scene)
{
    const bool loading = std::exchange(m_loading, true);
    static const std::vector<map::ScriptStates> noScripts;
    static const std::vector<std::string> noStage;
    const std::vector<map::ScriptStates>& scripts = scene != nullptr ? scene->objects.stageScripts : noScripts;
    const std::vector<std::string>& drawn = scene != nullptr ? scene->objects.stage.scripts : noStage;
    // the rows stand by name; they are filled again only when the scripts
    // change: a reading of the same map moves the checks alone, so the
    // current row and the place of the scroll stay where the hand left them
    const std::vector<std::string> names = map::stageNamesByName(scripts);
    if (!stageRowsAre(names)) {
        m_stage->clear();
        for (const std::string& name : names) {
            const auto script = std::find_if(scripts.begin(), scripts.end(),
                                             [&name](const map::ScriptStates& s) { return s.name == name; });
            auto* item =
                new QListWidgetItem(QStringLiteral("%1 (%2)").arg(QString::fromStdString(name),
                                                                  plural(script->pieces.size(), QStringLiteral("piece"),
                                                                         QStringLiteral("pieces"))),
                                    m_stage);
            item->setData(Qt::UserRole, QString::fromStdString(name));
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        }
    }
    for (int row = 0; row < m_stage->count(); ++row) {
        QListWidgetItem* item = m_stage->item(row);
        const std::string name = item->data(Qt::UserRole).toString().toStdString();
        const bool checked = std::find(drawn.begin(), drawn.end(), name) != drawn.end();
        item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    }
    m_stageLabel->setVisible(m_stage->count() > 0);
    m_stage->setVisible(m_stage->count() > 0);
    refreshMetaInts(scene);
    m_loading = loading;
}

bool MapPanel::stageRowsAre(const std::vector<std::string>& names) const
{
    if (static_cast<size_t>(m_stage->count()) != names.size()) {
        return false;
    }
    for (int row = 0; row < m_stage->count(); ++row) {
        if (m_stage->item(row)->data(Qt::UserRole).toString().toStdString() != names[static_cast<size_t>(row)]) {
            return false;
        }
    }
    return true;
}

void MapPanel::publishStage()
{
    std::vector<std::string> checked;
    for (int row = 0; row < m_stage->count(); ++row) {
        const QListWidgetItem* item = m_stage->item(row);
        if (item->checkState() == Qt::Checked) {
            checked.push_back(item->data(Qt::UserRole).toString().toStdString());
        }
    }
    // the rows stand by name, the scripts are laid in the order of the map
    const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
    m_context.setMapViewStage(scene ? map::layStage(scene->objects.stageScripts, checked) : checked);
}

bool MapPanel::checkStageOf(const std::string& stateName)
{
    const QString wanted = QString::fromStdString("_" + stateName);
    bool found = false;
    for (int row = 0; row < m_stage->count(); ++row) {
        found = found || m_stage->item(row)->data(Qt::UserRole).toString() == wanted;
    }
    if (!found) {
        return false;
    }
    const bool loading = std::exchange(m_loading, true);
    for (int row = 0; row < m_stage->count(); ++row) {
        QListWidgetItem* item = m_stage->item(row);
        item->setCheckState(item->data(Qt::UserRole).toString() == wanted ? Qt::Checked : Qt::Unchecked);
    }
    m_loading = loading;
    return true;
}

void MapPanel::refreshChoices(const map::Map* file, const render::MapScene* scene)
{
    // the map states of item 35 behind a first entry that leaves the groups
    // where they are
    m_states->clear();
    m_states->addItem(QStringLiteral("(groups as switched)"));
    static const std::vector<map::MapState> noStates;
    for (const map::MapState& state : file != nullptr ? file->states : noStates) {
        size_t on = 0;
        size_t off = 0;
        for (const map::MapStateLayer& layer : state.layers) {
            on += layer.value == 1 ? 1 : 0;
            off += layer.value == 0 ? 1 : 0;
        }
        m_states->addItem(
            QStringLiteral("%1 (%2 on, %3 off of %4)")
                .arg(QString::fromStdString(state.name), counted(on), counted(off), counted(state.layers.size())));
    }
    m_states->setCurrentIndex(0);
    m_states->setEnabled(m_states->count() > 1);

    // the lighting variants of the map, the active (start) one first; a map
    // of a single preset shows it greyed rather than an empty box
    m_environment->clear();
    if (scene != nullptr) {
        for (const render::MapEnvironmentChoice& choice : scene->environments) {
            m_environment->addItem(environmentLabel(choice));
        }
        m_environment->setCurrentIndex(m_environment->count() > 0 ? 0 : -1);
    }
    m_environment->setEnabled(m_environment->count() > 1);

    refreshStructureStates(scene);
}

void MapPanel::refreshStructureStates(const render::MapScene* scene)
{
    // the states the structure pieces are drawn in, absent on a map whose
    // pieces have none; a reload after an edit or a change of the state
    // comes here alone, the switches staying as they are
    const bool loading = std::exchange(m_loading, true);
    m_structureStates->clear();
    static const std::vector<map::StateCount> noCounts;
    for (const map::StateCount& count : scene != nullptr ? scene->objects.stateCounts : noCounts) {
        m_structureStates->addItem(QStringLiteral("%1 (%2)")
                                       .arg(count.state)
                                       .arg(plural(count.pieces, QStringLiteral("piece"), QStringLiteral("pieces"))),
                                   count.state);
    }
    m_structureStates->setCurrentIndex(m_structureStates->findData(scene != nullptr ? scene->objects.state : 0));
    m_structureLabel->setVisible(m_structureStates->count() > 0);
    m_structureStates->setVisible(m_structureStates->count() > 0);
    m_loading = loading;
    refreshStage(scene);
}

void MapPanel::refresh()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const bool open = file != nullptr;
    m_placeholder->setVisible(!open);
    m_body->setVisible(open);

    // the entities hidden one by one belong to their map: another map brings
    // its own set, the same one opened again the set it was left with
    const QString key = open ? QString::fromStdWString(file->path.wstring()) : QString();
    if (key != m_mapKey) {
        m_mapKey = key;
        m_filter.hiddenEntities = open ? m_hiddenByMap.value(key) : std::vector<u32>();
    }

    m_loading = true;
    std::array<size_t, render::kFamilyCount> perFamily{};
    if (open) {
        for (const map::EntityGroup& group : file->groups) {
            for (const map::Entity& entity : group.entities) {
                const size_t index = render::familyIndex(entity.family());
                if (index < render::kFamilyCount) {
                    ++perFamily[index];
                }
            }
        }
    }
    for (size_t i = 0; i < m_families.size(); ++i) {
        const map::EntityFamily family = render::kEntityFamilies[i];
        m_families[i]->setText(
            QStringLiteral("%1 (%2)").arg(QString::fromLatin1(render::familyLabel(family)), counted(perFamily[i])));
    }

    size_t spawnGroups = 0;
    size_t spawnPoints = 0;
    size_t cameras = 0;
    if (open) {
        spawnGroups = file->spawnGroups.size();
        cameras = file->cameras.size();
        for (const map::SpawnGroup& group : file->spawnGroups) {
            spawnPoints += group.points.size();
        }
    }
    m_spawns->setText(QStringLiteral("Spawn groups (%1)").arg(counted(spawnGroups)));
    m_spawns->setToolTip(QStringLiteral("Spawn groups of the map file, %1 of them placed by %2 spawn points. A group "
                                        "carries no place of its own; a marker stands where an entity naming that "
                                        "group stands.")
                             .arg(counted(spawnGroups), counted(spawnPoints)));
    m_cameras->setText(QStringLiteral("Cutscene cameras (%1)").arg(counted(cameras)));
    // a switch with nothing behind it says so rather than doing nothing
    m_spawns->setEnabled(spawnPoints != 0);
    m_cameras->setEnabled(cameras != 0);

    const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
    size_t links = 0;
    size_t placelessTargets = 0;
    if (open && scene != nullptr) {
        links = scene->links.links.size();
        placelessTargets = scene->links.placelessTargets;
    }
    m_links->setText(QStringLiteral("Links (%1)").arg(counted(links)));
    m_links->setToolTip(QStringLiteral("Lines from a spawner to the entity it belongs to and from a waypoint marker "
                                       "to the next point of its path: %1 links with both ends placed. %2 more "
                                       "spawners belong to a side, a squad or a script agent that stands nowhere; "
                                       "the inspector names those.")
                            .arg(counted(links), counted(placelessTargets)));
    m_links->setEnabled(links != 0);

    size_t calls = 0;
    size_t placelessEnds = 0;
    size_t deadNames = 0;
    size_t unanchored = 0;
    if (open && scene != nullptr) {
        calls = scene->calls.arrows.size();
        placelessEnds = scene->calls.placelessEnds;
        deadNames = scene->calls.deadNames;
        unanchored = scene->calls.unanchored;
    }
    m_calls->setText(QStringLiteral("Script calls (%1)").arg(counted(calls)));
    m_calls->setToolTip(QStringLiteral("Arrows of the spatial calls of the scripts of the map: who a teleport "
                                       "(violet), a move (green), a spawn (pink) or a waypoint call (lime) sends "
                                       "where, from the entity the call names or from the one the script hangs "
                                       "on. %1 arrows with both ends placed; %2 ends name a side, a squad or a "
                                       "spawn group that stands nowhere, %3 name nothing the map carries, and %4 "
                                       "calls hang on nothing placed.")
                            .arg(counted(calls), counted(placelessEnds), counted(deadNames), counted(unanchored)));
    m_calls->setEnabled(calls != 0);

    const size_t lights = open ? file->lightCount() : 0;
    m_lights->setText(QStringLiteral("Point lights (%1)").arg(counted(lights)));
    m_lights->setEnabled(lights != 0);

    // the environment zones: the influencer entities whose template a pack of
    // the resource table of the map carries
    const size_t zones = open && scene != nullptr ? scene->zones.size() : 0;
    size_t ownRange = 0;
    for (size_t i = 0; i < zones; ++i) {
        ownRange += scene->zones[i].zone.ownRange ? 1 : 0;
    }
    m_zones->setText(QStringLiteral("Environment zones (%1)").arg(counted(zones)));
    m_zones->setToolTip(QStringLiteral("Environment influencer zones of the map: a cross where each one stands "
                                       "and the rings of its two radii, inside which the game blends the "
                                       "lighting over to the preset of the zone. %1 zones; %2 carry radii of "
                                       "their own, the rest take the Range Start and Range End of their preset.")
                            .arg(counted(zones), counted(ownRange)));
    m_zones->setEnabled(zones != 0);

    refreshChoices(file.get(), open ? scene.get() : nullptr);

    m_groups->clear();
    if (open) {
        for (const map::EntityGroup& group : file->groups) {
            auto* item = new QListWidgetItem(
                QStringLiteral("%1 (%2)").arg(QString::fromStdString(group.name), counted(group.entities.size())));
            item->setCheckState(Qt::Checked);
            if (group.isBase()) {
                // the static level; hiding it would empty the map rather than
                // filter it, so the row is shown checked and left alone
                item->setFlags(item->flags() & ~(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled));
                item->setToolTip(QStringLiteral("BASE holds the static level and is always drawn"));
            } else {
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            }
            m_groups->addItem(item);
        }
    }
    m_loading = false;
    readSwitches();
}

void MapPanel::readSwitches()
{
    for (size_t i = 0; i < m_families.size(); ++i) {
        m_filter.families[i] = m_families[i]->isChecked();
    }
    m_filter.editorHelpers = m_helpers->isChecked();
    m_filter.spawnGroups = m_spawns->isChecked();
    m_filter.cameras = m_cameras->isChecked();
    m_filter.links = m_links->isChecked();
    m_filter.calls = m_calls->isChecked();
    m_filter.lights = m_lights->isChecked();
    m_filter.zones = m_zones->isChecked();
    m_filter.groups.assign(static_cast<size_t>(m_groups->count()), true);
    for (int row = 0; row < m_groups->count(); ++row) {
        m_filter.groups[static_cast<size_t>(row)] = m_groups->item(row)->checkState() == Qt::Checked;
    }
}

void MapPanel::publish()
{
    if (m_loading) {
        return;
    }
    readSwitches();
    emit filterChanged(m_filter);
}

void MapPanel::setAllGroups(bool on)
{
    m_loading = true;
    for (int row = 0; row < m_groups->count(); ++row) {
        QListWidgetItem* item = m_groups->item(row);
        // "select none" leaves BASE where it is, like every other way of
        // moving that row
        if ((item->flags() & Qt::ItemIsUserCheckable) == 0) {
            continue;
        }
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    m_loading = false;
    publish();
}

void MapPanel::applyState(int index)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file || index < 0 || static_cast<size_t>(index) >= file->states.size()) {
        return;
    }
    const map::MapState& state = file->states[static_cast<size_t>(index)];
    m_loading = true;
    for (const map::MapStateLayer& layer : state.layers) {
        if (layer.value != 0 && layer.value != 1) {
            continue; // -1 leaves the layer as it is; 2 to 4 are states the viewer cannot show
        }
        const std::string name = layer.groupName();
        for (int row = 0; row < m_groups->count() && static_cast<size_t>(row) < file->groups.size(); ++row) {
            if (file->groups[static_cast<size_t>(row)].name != name) {
                continue;
            }
            QListWidgetItem* item = m_groups->item(row);
            if ((item->flags() & Qt::ItemIsUserCheckable) == 0) {
                break; // BASE stays
            }
            item->setCheckState(layer.value == 1 ? Qt::Checked : Qt::Unchecked);
            break;
        }
    }
    m_loading = false;
    publish();
    if (checkStageOf(state.name)) {
        publishStage();
    }
}

void MapPanel::setCounts(const render::MapFilterCounts& counts)
{
    QString text = QStringLiteral("%1, %2, %3")
                       .arg(plural(counts.models, QStringLiteral("model"), QStringLiteral("models")),
                            plural(counts.markers, QStringLiteral("marker"), QStringLiteral("markers")),
                            plural(counts.batches, QStringLiteral("batch"), QStringLiteral("batches")));
    if (counts.spawnPoints != 0 || counts.cameras != 0) {
        text += QStringLiteral(", %1 spawn, %2 camera").arg(counted(counts.spawnPoints), counted(counts.cameras));
    }
    if (counts.links != 0) {
        text += QStringLiteral(", %1 %2").arg(counted(counts.links),
                                              counts.links == 1 ? QStringLiteral("link") : QStringLiteral("links"));
    }
    if (counts.calls != 0) {
        text += QStringLiteral(", %1 %2").arg(counted(counts.calls),
                                              counts.calls == 1 ? QStringLiteral("call") : QStringLiteral("calls"));
    }
    if (counts.lights != 0) {
        text += QStringLiteral(", %1 %2").arg(counted(counts.lights),
                                              counts.lights == 1 ? QStringLiteral("light") : QStringLiteral("lights"));
    }
    if (counts.zones != 0) {
        text += QStringLiteral(", %1 %2").arg(counted(counts.zones),
                                              counts.zones == 1 ? QStringLiteral("zone") : QStringLiteral("zones"));
    }
    m_counts->setText(text);
}

void MapPanel::applyShow(const QString& names)
{
    m_loading = true;
    for (const QString& raw : names.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        QString name = raw.trimmed().toLower();
        const bool on = !name.startsWith(QLatin1String("no-"));
        if (!on) {
            name = name.mid(3);
        }
        if (name == QLatin1String("helpers")) {
            m_helpers->setChecked(on);
            continue;
        }
        if (name == QLatin1String("spawns")) {
            m_spawns->setChecked(on);
            continue;
        }
        if (name == QLatin1String("links")) {
            m_links->setChecked(on);
            continue;
        }
        if (name == QLatin1String("calls")) {
            m_calls->setChecked(on);
            continue;
        }
        if (name == QLatin1String("cameras")) {
            m_cameras->setChecked(on);
            continue;
        }
        if (name == QLatin1String("lights")) {
            m_lights->setChecked(on);
            continue;
        }
        if (name == QLatin1String("zones")) {
            m_zones->setChecked(on);
            continue;
        }
        bool found = false;
        for (size_t i = 0; i < m_families.size(); ++i) {
            QString label = QString::fromLatin1(render::familyLabel(render::kEntityFamilies[i])).toLower();
            label.replace(QLatin1Char(' '), QLatin1Char('-'));
            if (label == name) {
                m_families[i]->setChecked(on);
                found = true;
                break;
            }
        }
        if (!found) {
            log::warning("app", "unknown map filter name: {}", name.toStdString());
        }
    }
    m_loading = false;
    publish();
}

void MapPanel::applyEnvironment(const QString& name)
{
    const QString want = name.trimmed();
    for (int row = 0; row < m_environment->count(); ++row) {
        if (m_environment->itemText(row).contains(want, Qt::CaseInsensitive)) {
            // moves the combo the way a click would, so the selection signal
            // reaches the viewport through the same path
            m_environment->setCurrentIndex(row);
            return;
        }
    }
    log::warning("app", "no environment variant of the map matches: {}", want.toStdString());
}

int MapPanel::environmentIndex() const
{
    return m_environment->currentIndex();
}

void MapPanel::setGroupShown(size_t index, bool on)
{
    if (index >= static_cast<size_t>(m_groups->count())) {
        return;
    }
    QListWidgetItem* item = m_groups->item(static_cast<int>(index));
    if ((item->flags() & Qt::ItemIsUserCheckable) == 0) {
        return; // BASE
    }
    // the check box publishes the filter through itemChanged
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
}

void MapPanel::setGroupsShown(const std::vector<bool>& shown)
{
    m_loading = true;
    for (int row = 0; row < m_groups->count() && static_cast<size_t>(row) < shown.size(); ++row) {
        QListWidgetItem* item = m_groups->item(row);
        if ((item->flags() & Qt::ItemIsUserCheckable) != 0) {
            item->setCheckState(shown[static_cast<size_t>(row)] ? Qt::Checked : Qt::Unchecked);
        }
    }
    m_loading = false;
    publish();
}

void MapPanel::setEnvironmentIndex(int index)
{
    if (index >= 0 && index < m_environment->count()) {
        m_environment->setCurrentIndex(index);
    }
}

void MapPanel::setFamilyShown(size_t index, bool on)
{
    if (index < m_families.size()) {
        m_families[index]->setChecked(on);
    }
}

void MapPanel::setHiddenEntities(std::vector<u32> ids)
{
    if (ids == m_filter.hiddenEntities) {
        return;
    }
    if (!m_mapKey.isEmpty()) {
        m_hiddenByMap.insert(m_mapKey, ids);
    }
    m_filter.hiddenEntities = std::move(ids);
    emit filterChanged(m_filter);
}

} // namespace th::app
