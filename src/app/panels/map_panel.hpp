#pragma once

#include <th/render/map_filter.hpp>

#include <QWidget>

#include <vector>

class QCheckBox;
class QLabel;
class QListWidget;

namespace th::app {

class AppContext;

/// "Map": what the viewport draws of the open map. One switch per entity
/// family, one for the stand-in models the map editor draws for itself, and
/// one per object group of the file. The panel owns no state of its own worth
/// the name: it builds a render::MapFilter and hands it over, and the viewport
/// answers with the counts.
class MapPanel : public QWidget
{
    Q_OBJECT
public:
    explicit MapPanel(AppContext& context, QWidget* parent = nullptr);

    /// Rebuilds the switches from the open map. The window calls this before
    /// it hands the viewport the filter, so the two never disagree about how
    /// many groups the file has.
    void refresh();

    /// Instances, markers and batches the last filter left on screen.
    void setCounts(quint64 models, quint64 markers, quint64 batches);

    [[nodiscard]] const render::MapFilter& filter() const { return m_filter; }

    /// Moves one of the family switches, the way the panel would. Entry point
    /// of the --map-show switch; an unknown name is reported and ignored.
    void applyShow(const QString& names);

signals:
    /// The user moved a switch; the viewport fills its batches again.
    void filterChanged(const th::render::MapFilter& filter);

private:
    void publish();
    /// Collects the switches into m_filter without emitting anything.
    void readSwitches();
    void setAllGroups(bool on);

    AppContext& m_context;
    render::MapFilter m_filter;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    std::vector<QCheckBox*> m_families; // aligned with render::kEntityFamilies
    QCheckBox* m_helpers = nullptr;
    QListWidget* m_groups = nullptr;
    QLabel* m_counts = nullptr;
    /// refresh() moves every switch, and each move would publish a filter the
    /// user never asked for.
    bool m_loading = false;
};

} // namespace th::app
