#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

class QListWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;

namespace th::app {

class AppContext;

/// Right side "Inspector": properties of the selected asset, the entity picked
/// on the open map, the event picked in the Cutscenes panel, the list of the
/// parts of the open model with a visibility switch on every one, and the
/// material of whatever is selected - a material asset, or the part that is
/// highlighted. A slot of that material opens its picture on a click, and so
/// does the template row of an entity that draws a model.
class Inspector : public QWidget
{
    Q_OBJECT
public:
    explicit Inspector(AppContext& context, QWidget* parent = nullptr);

private:
    void show(const project::AssetEntry* asset);
    /// The Structure section of a record: one row per field, named after the
    /// schema of its class wherever the schema knows the name.
    void showStructure(const project::AssetEntry& asset);
    QTreeWidgetItem* addRow(const QString& key, const QString& value, const QString& group = {});
    void showEntity();
    /// The scripts of the open map that name the selected entity.
    void showEntityScripts();
    /// What the event picked in the Cutscenes panel points at: the line as
    /// text with its actor and voice file, the camera, the record, the Lua.
    void showCutsceneEvent();
    void showParts();
    void highlightPart(int index);
    void showMaterial();
    void showMaterialThumbnails();
    void openSlot(QTreeWidgetItem* item);

    AppContext& m_context;
    QLabel* m_title = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_entityTitle = nullptr;
    QTreeWidget* m_entity = nullptr;
    QLabel* m_scriptsTitle = nullptr;
    QListWidget* m_scripts = nullptr;
    QLabel* m_cutsceneTitle = nullptr;
    QTreeWidget* m_cutscene = nullptr;
    QLabel* m_partsTitle = nullptr;
    QTreeWidget* m_parts = nullptr;
    QLabel* m_materialTitle = nullptr;
    QTreeWidget* m_material = nullptr;
};

} // namespace th::app
