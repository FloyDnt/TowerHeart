#pragma once

#include "expansion_filter.hpp"

#include <th/core/asset.hpp>
#include <th/project/catalog.hpp>

#include <QWidget>

class QPoint;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// Left side "Content" panel: the installation as a tree — packs, maps and
/// media grouped by kind, with the expansion content singled out under its
/// own node. Selecting a pack or node filters the asset browser; double
/// clicking a pack opens the XML document on that pack's own editor block,
/// and the context menu of a row that names a file opens that whole file in
/// the Format Lab.
class ContentTree : public QWidget
{
    Q_OBJECT
public:
    explicit ContentTree(AppContext& context, QWidget* parent = nullptr);

signals:
    /// Empty path = show everything.
    void fileFilterChanged(const std::filesystem::path& file, th::project::AssetKind kind, bool anyKind,
                           ExpansionFilter expansion);

    /// The context menu asked for the bytes of a whole file - a pack or a map.
    void openInLabRequested(const th::AssetRef& ref);
    /// "Open System tables" on the row of System.psp.
    void tablesRequested();

private:
    void rebuild();
    void onCurrentChanged(QTreeWidgetItem* current);
    /// Opens the XML block of a pack row's own file; every other kind of row
    /// (a group header, a Maps/Videos/Fonts/Text leaf) does nothing.
    void onItemDoubleClicked(QTreeWidgetItem* item);
    /// "Open in Format Lab" on a row that names a file of its own; a group
    /// header names none and gets no menu.
    void showContextMenu(const QPoint& where);

    AppContext& m_context;
    QTreeWidget* m_tree = nullptr;
};

} // namespace th::app
