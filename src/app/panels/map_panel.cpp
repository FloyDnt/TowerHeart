#include "map_panel.hpp"

#include "src/app_context.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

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

/// Swatch in front of a family switch: the same diamond, in the same colour,
/// that the viewport draws for that family.
QIcon swatch(const glm::vec4& color)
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

/// "1 marker", "208 markers".
QString plural(quint64 count, const QString& one, const QString& many)
{
    return QStringLiteral("%1 %2").arg(counted(static_cast<size_t>(count)), count == 1 ? one : many);
}

} // namespace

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
    switches->addWidget(shown);
    m_families.reserve(render::kFamilyCount);
    for (const map::EntityFamily family : render::kEntityFamilies) {
        // the labels carry the entity counts of the open map, so refresh()
        // writes them
        auto* box = new QCheckBox;
        box->setChecked(true);
        box->setIcon(swatch(render::familyColor(family)));
        m_families.push_back(box);
        switches->addWidget(box);
    }
    m_helpers = new QCheckBox(QStringLiteral("Editor helpers"));
    m_helpers->setChecked(true);
    m_helpers->setToolTip(QStringLiteral("The stand-in models the map editor draws for waypoints, triggers, lights, "
                                         "sound spheres and navigation blockers. Switched off, those entities show "
                                         "their family marker instead."));
    switches->addWidget(m_helpers);

    auto* groupsLabel = new QLabel(QStringLiteral("Groups"));
    groupsLabel->setObjectName(QStringLiteral("hint"));
    auto* all = new QPushButton(QStringLiteral("Select all"));
    auto* none = new QPushButton(QStringLiteral("Select none"));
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

    auto* bodyLayout = new QVBoxLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(4);
    bodyLayout->addLayout(switches);
    bodyLayout->addLayout(groupHeader);
    bodyLayout->addWidget(m_groups, 1);
    bodyLayout->addWidget(m_counts);
    m_body = new QWidget;
    m_body->setLayout(bodyLayout);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);

    for (QCheckBox* box : m_families) {
        connect(box, &QCheckBox::toggled, this, [this](bool) { publish(); });
    }
    connect(m_helpers, &QCheckBox::toggled, this, [this](bool) { publish(); });
    connect(m_groups, &QListWidget::itemChanged, this, [this](QListWidgetItem*) { publish(); });
    connect(all, &QPushButton::clicked, this, [this]() { setAllGroups(true); });
    connect(none, &QPushButton::clicked, this, [this]() { setAllGroups(false); });

    connect(&m_context, &AppContext::mapClosed, this, &MapPanel::refresh);
    connect(&m_context, &AppContext::projectClosed, this, &MapPanel::refresh);

    refresh();
}

void MapPanel::refresh()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const bool open = file != nullptr;
    m_placeholder->setVisible(!open);
    m_body->setVisible(open);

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

    m_groups->clear();
    if (open) {
        for (const map::EntityGroup& group : file->groups) {
            auto* item = new QListWidgetItem(
                QStringLiteral("%1 (%2)").arg(QString::fromStdString(group.name), counted(group.entities.size())));
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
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
        m_groups->item(row)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    m_loading = false;
    publish();
}

void MapPanel::setCounts(quint64 models, quint64 markers, quint64 batches)
{
    m_counts->setText(QStringLiteral("%1, %2, %3")
                          .arg(plural(models, QStringLiteral("model"), QStringLiteral("models")),
                               plural(markers, QStringLiteral("marker"), QStringLiteral("markers")),
                               plural(batches, QStringLiteral("batch"), QStringLiteral("batches"))));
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

} // namespace th::app
