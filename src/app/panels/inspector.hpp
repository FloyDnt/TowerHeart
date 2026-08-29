#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;
class QLabel;

namespace th::app {

class AppContext;

/// Right side "Inspector": properties of the selected asset, the list of the
/// parts of the open model with a visibility switch on every one, and the
/// material of whatever is selected - a material asset, or the part that is
/// highlighted. A slot of that material opens its picture on a click.
class Inspector : public QWidget
{
    Q_OBJECT
public:
    explicit Inspector(AppContext& context, QWidget* parent = nullptr);

private:
    void show(const project::AssetEntry* asset);
    void addRow(const QString& key, const QString& value, const QString& group = {});
    void showParts();
    void highlightPart(int index);
    void showMaterial();
    void showMaterialThumbnails();
    void openSlot(QTreeWidgetItem* item);

    AppContext& m_context;
    QLabel* m_title = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_partsTitle = nullptr;
    QTreeWidget* m_parts = nullptr;
    QLabel* m_materialTitle = nullptr;
    QTreeWidget* m_material = nullptr;
};

} // namespace th::app
