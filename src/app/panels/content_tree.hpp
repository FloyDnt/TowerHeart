#pragma once

#include "expansion_filter.hpp"

#include <th/project/catalog.hpp>

#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// Left side "Content" panel: the installation as a tree — packs, maps and
/// media grouped by kind, with the expansion content singled out under its
/// own node. Selecting a pack or node filters the asset browser.
class ContentTree : public QWidget
{
    Q_OBJECT
public:
    explicit ContentTree(AppContext& context, QWidget* parent = nullptr);

signals:
    /// Empty path = show everything.
    void fileFilterChanged(const std::filesystem::path& file, th::project::AssetKind kind, bool anyKind,
                           ExpansionFilter expansion);

private:
    void rebuild();
    void onCurrentChanged(QTreeWidgetItem* current);

    AppContext& m_context;
    QTreeWidget* m_tree = nullptr;
};

} // namespace th::app
