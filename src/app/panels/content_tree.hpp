#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// Left side "Content" panel: the installation as a tree — packs, maps and
/// media grouped by kind. Selecting a pack filters the asset browser.
class ContentTree : public QWidget
{
    Q_OBJECT
public:
    explicit ContentTree(AppContext& context, QWidget* parent = nullptr);

signals:
    /// Empty path = show everything.
    void fileFilterChanged(const std::filesystem::path& file, th::project::AssetKind kind, bool anyKind);

private:
    void rebuild();
    void onCurrentChanged(QTreeWidgetItem* current);

    AppContext& m_context;
    QTreeWidget* m_tree = nullptr;
};

} // namespace th::app
