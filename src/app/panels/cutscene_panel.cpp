#include "cutscene_panel.hpp"

#include "src/app_context.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/map/map.hpp>

#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace th::app {
namespace {

/// Roles the place of a row rides in: which body of the map, which of its
/// tracks, which event on it. -1 stands for "this row is not one".
constexpr int kBodyRole = Qt::UserRole;
constexpr int kTrackRole = Qt::UserRole + 1;
constexpr int kEventRole = Qt::UserRole + 2;

int roleOf(const QTreeWidgetItem& item, int role)
{
    const QVariant value = item.data(0, role);
    return value.isValid() ? value.toInt() : -1;
}

QString counted(size_t count)
{
    return QString::fromStdString(str::groupDigits(count));
}

/// "1 track", "13 tracks".
QString plural(size_t count, const QString& one, const QString& many)
{
    return QStringLiteral("%1 %2").arg(counted(count), count == 1 ? one : many);
}

/// What a body row says about itself beside its name.
QString bodySummary(const exporter::CutsceneBodyView& view)
{
    QString text = QStringLiteral("%1, %2").arg(plural(view.tracks, QStringLiteral("track"), QStringLiteral("tracks")),
                                                plural(view.events, QStringLiteral("event"), QStringLiteral("events")));
    if (view.hooks != 0) {
        text += QStringLiteral(", %1").arg(plural(view.hooks, QStringLiteral("hook"), QStringLiteral("hooks")));
    }
    if (view.camera != nullptr) {
        text += QStringLiteral(", camera %1").arg(QString::fromStdString(view.camera->name));
    } else if (!view.unresolved.empty()) {
        text += QStringLiteral(", %1").arg(QString::fromStdString(view.unresolved));
    }
    if (!view.centre.empty()) {
        text += QStringLiteral(", centre %1").arg(QString::fromStdString(view.centre));
    }
    return text;
}

/// The tooltip of an event row: the key of a line and the file that speaks
/// it, which are too long for the column.
QString eventTooltip(const exporter::CutsceneEventView& view)
{
    QString text = QString::fromStdString(view.kind + ": " + view.detail);
    if (!view.textKey.empty()) {
        text += QStringLiteral("\nkey %1").arg(QString::fromStdString(view.textKey));
        text += view.voice.empty() ? QStringLiteral("\nno voice file")
                                   : QStringLiteral("\nvoice %1").arg(QString::fromStdString(view.voice));
    }
    if (view.camera != nullptr) {
        text += QStringLiteral("\nclick to stand the viewport in this camera");
    }
    if (!view.actor.empty()) {
        text += QStringLiteral("\nactor %1").arg(QString::fromStdString(view.actor));
    }
    return text;
}

/// Whether a row or any of its children carries `needle`.
bool matches(QTreeWidgetItem& item, const QString& needle)
{
    if (needle.isEmpty()) {
        return true;
    }
    bool found = false;
    for (int column = 0; column < item.columnCount(); ++column) {
        found = found || item.text(column).contains(needle, Qt::CaseInsensitive);
    }
    for (int i = 0; i < item.childCount(); ++i) {
        // every child is asked, so a hidden one is hidden even when its
        // parent is shown for another child's sake
        found = matches(*item.child(i), needle) || found;
    }
    item.setHidden(!found);
    return found;
}

} // namespace

CutscenePanel::CutscenePanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No map open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Find a scene, an event or a line"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Show only the rows carrying this text: the name of a scene, the label of an "
                                        "event, or what it points at"));

    m_tree = new QTreeWidget;
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({QStringLiteral("Scene"), QStringLiteral("Time"), QStringLiteral("What")});
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->setToolTip(QStringLiteral("Cutscene bodies of the map file: every scene, its tracks and the events on "
                                      "them in the order the editor listed them. Picking a camera event stands the "
                                      "viewport in that camera; picking an event with an actor selects the entity of "
                                      "that script name."));

    m_counts = new QLabel;
    m_counts->setObjectName(QStringLiteral("hint"));
    m_counts->setWordWrap(true);

    auto* bodyLayout = new QVBoxLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(4);
    bodyLayout->addWidget(m_search);
    bodyLayout->addWidget(m_tree, 1);
    bodyLayout->addWidget(m_counts);
    m_body = new QWidget;
    m_body->setLayout(bodyLayout);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &CutscenePanel::onRowSelected);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& needle) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            matches(*m_tree->topLevelItem(i), needle.trimmed());
        }
    });
    connect(&m_context, &AppContext::mapOpened, this, [this](const QString&) { refresh(); });
    connect(&m_context, &AppContext::mapClosed, this, &CutscenePanel::refresh);
    connect(&m_context, &AppContext::projectClosed, this, &CutscenePanel::refresh);
    connect(&m_context, &AppContext::textOpened, this, &CutscenePanel::onTextOpened);

    refresh();
}

void CutscenePanel::refresh()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const bool open = file != nullptr && !file->cutsceneBodies.empty();
    m_placeholder->setText(file ? QStringLiteral("This map carries no cutscene body") : QStringLiteral("No map open"));
    m_placeholder->setVisible(!open);
    m_body->setVisible(open);
    rebuild();
}

void CutscenePanel::rebuild()
{
    m_loading = true;
    m_tree->clear();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        m_counts->clear();
        m_loading = false;
        return;
    }
    const exporter::CutsceneContext context = m_context.cutsceneContext();
    size_t tracks = 0;
    size_t events = 0;
    bool wantsText = false;

    for (size_t b = 0; b < file->cutsceneBodies.size(); ++b) {
        const map::CutsceneBody& body = file->cutsceneBodies[b];
        const exporter::CutsceneBodyView view = exporter::viewCutsceneBody(context, body);
        tracks += view.tracks;
        events += view.events;
        auto* bodyRow = new QTreeWidgetItem(m_tree);
        bodyRow->setText(0, QString::fromStdString(body.name));
        bodyRow->setText(1, QString::fromStdString(exporter::cutsceneSeconds(view.length)));
        bodyRow->setText(2, bodySummary(view));
        bodyRow->setData(0, kBodyRole, static_cast<int>(b));
        bodyRow->setData(0, kTrackRole, -1);
        bodyRow->setData(0, kEventRole, -1);

        for (size_t t = 0; t < body.tracks.size(); ++t) {
            const map::CutsceneTrack& track = body.tracks[t];
            // a body of one track is the usual case; hanging its events
            // straight off the body saves a level that says nothing
            QTreeWidgetItem* parent = bodyRow;
            if (body.tracks.size() > 1) {
                parent = new QTreeWidgetItem(bodyRow);
                QString title =
                    track.title.empty() ? QStringLiteral("track %1").arg(t + 1) : QString::fromStdString(track.title);
                parent->setText(0, title);
                parent->setText(
                    1, QString::fromStdString(exporter::cutsceneSeconds(exporter::cutsceneTrackLength(track))));
                parent->setText(2, track.description.empty()
                                       ? plural(track.events.size(), QStringLiteral("event"), QStringLiteral("events"))
                                       : QString::fromStdString(track.description));
                parent->setData(0, kBodyRole, static_cast<int>(b));
                parent->setData(0, kTrackRole, static_cast<int>(t));
                parent->setData(0, kEventRole, -1);
            } else if (!track.title.empty()) {
                bodyRow->setText(0, QStringLiteral("%1 - %2").arg(QString::fromStdString(body.name),
                                                                  QString::fromStdString(track.title)));
            }

            for (size_t e = 0; e < track.events.size(); ++e) {
                const map::CutsceneEvent& event = track.events[e];
                wantsText = wantsText || event.recordClass == map::cutsceneEvent::kDialogue ||
                            event.recordClass == map::cutsceneEvent::kFace;
                const exporter::CutsceneEventView eventView = exporter::viewCutsceneEvent(context, event);
                auto* row = new QTreeWidgetItem(parent);
                row->setText(0, event.name.empty() ? QString::fromStdString(eventView.kind)
                                                   : QString::fromStdString(event.name));
                row->setText(1, QString::fromStdString(exporter::cutsceneEventTime(event)));
                row->setText(2, QString::fromStdString(eventView.detail));
                row->setToolTip(0, eventTooltip(eventView));
                row->setToolTip(2, eventTooltip(eventView));
                row->setData(0, kBodyRole, static_cast<int>(b));
                row->setData(0, kTrackRole, static_cast<int>(t));
                row->setData(0, kEventRole, static_cast<int>(e));
            }
        }
    }

    QString text = QStringLiteral("%1, %2, %3")
                       .arg(plural(file->cutsceneBodies.size(), QStringLiteral("body"), QStringLiteral("bodies")),
                            plural(tracks, QStringLiteral("track"), QStringLiteral("tracks")),
                            plural(events, QStringLiteral("event"), QStringLiteral("events")));
    if (wantsText && !m_context.textData()) {
        // the lines are keys until the tables are read; reading them opens
        // every pack of the installation, so it is a job of its own
        text += m_context.textLoading() ? QStringLiteral(", reading the string tables...")
                                        : QStringLiteral(", the lines are keys until the string tables are read");
        m_context.openText();
    }
    m_counts->setText(text);

    const AppContext::CutsceneSelection& selection = m_context.cutsceneSelection();
    if (QTreeWidgetItem* row = rowOf(selection.body, selection.track, selection.event); row != nullptr) {
        m_tree->setCurrentItem(row);
    }
    const QString needle = m_search->text().trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        matches(*m_tree->topLevelItem(i), needle);
    }
    m_loading = false;
}

void CutscenePanel::onTextOpened()
{
    // the keys of the lines become the lines themselves; the pick stays where
    // it is, because rebuild() puts the current row back
    if (m_context.mapFile()) {
        rebuild();
    }
}

void CutscenePanel::onRowSelected()
{
    if (m_loading) {
        return;
    }
    const QTreeWidgetItem* row = m_tree->currentItem();
    if (row == nullptr) {
        m_context.selectCutscene({});
        return;
    }
    AppContext::CutsceneSelection selection;
    selection.body = roleOf(*row, kBodyRole);
    selection.track = roleOf(*row, kTrackRole);
    selection.event = roleOf(*row, kEventRole);
    m_context.selectCutscene(selection);
}

QTreeWidgetItem* CutscenePanel::rowOf(int body, int track, int event) const
{
    if (body < 0) {
        return nullptr;
    }
    for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it) {
        QTreeWidgetItem* row = *it;
        if (roleOf(*row, kBodyRole) == body && roleOf(*row, kTrackRole) == track && roleOf(*row, kEventRole) == event) {
            return row;
        }
    }
    return nullptr;
}

void CutscenePanel::applySelection(const QString& bodyAndEvent)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        log::warning("app", "no map open, nothing to pick a cutscene body of");
        return;
    }
    const QString wantedBody = bodyAndEvent.section(QLatin1Char('|'), 0, 0).trimmed();
    const QString wantedEvent = bodyAndEvent.section(QLatin1Char('|'), 1).trimmed();
    const map::CutsceneBody* body = exporter::findCutsceneBody(*file, wantedBody.toStdString());
    if (body == nullptr) {
        log::warning("app", "no cutscene body of the open map is named {}", wantedBody.toStdString());
        return;
    }
    AppContext::CutsceneSelection selection;
    selection.body = static_cast<int>(body - file->cutsceneBodies.data());
    if (!wantedEvent.isEmpty()) {
        bool found = false;
        for (size_t t = 0; t < body->tracks.size() && !found; ++t) {
            const map::CutsceneTrack& track = body->tracks[t];
            for (size_t e = 0; e < track.events.size() && !found; ++e) {
                const bool byIndex =
                    wantedEvent.startsWith(QLatin1Char('#')) && wantedEvent.mid(1).toInt() == static_cast<int>(e) + 1;
                if (byIndex ||
                    QString::fromStdString(track.events[e].name).compare(wantedEvent, Qt::CaseInsensitive) == 0) {
                    selection.track = static_cast<int>(t);
                    selection.event = static_cast<int>(e);
                    found = true;
                }
            }
        }
        if (!found) {
            log::warning("app", "no event of {} is named {}", body->name, wantedEvent.toStdString());
        }
    }
    m_context.selectCutscene(selection);
    if (QTreeWidgetItem* row = rowOf(selection.body, selection.track, selection.event); row != nullptr) {
        for (QTreeWidgetItem* parent = row->parent(); parent != nullptr; parent = parent->parent()) {
            parent->setExpanded(true);
        }
        row->setExpanded(true);
        m_tree->setCurrentItem(row);
        m_tree->scrollToItem(row);
    }
}

} // namespace th::app
