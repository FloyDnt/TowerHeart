#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

#include <unordered_map>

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
/// does the template row of an entity that draws a model. A template lists
/// the effects and sound actions its links name and the target priority set
/// of its chase behaviour; a sound action lists the sounds of its events.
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
    /// The Links section of a template: every effect and sound action it
    /// names, with the record of the catalog the global id resolves to, and
    /// the target priority set a chase behaviour picks.
    void showTemplateLinks(const project::AssetEntry& asset);
    /// The Sounds section of a sound action: one row per event with the
    /// sound record it plays and the volume, frequency and distance stored.
    void showActionSounds(const project::AssetEntry& asset);
    /// The catalog entry a global id of a namespace record names, the one of
    /// `file` first when the id is kept in several packs.
    const project::AssetEntry* namespaceEntry(u32 globalId, const std::filesystem::path& file);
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
    /// Global id -> catalog entries of the effects and sound actions, built
    /// once per catalog the first time a template is shown.
    const project::Catalog* m_namespaceIndexOf = nullptr;
    std::unordered_map<u32, std::vector<const project::AssetEntry*>> m_namespaceIndex;
    QLabel* m_entityTitle = nullptr;
    QTreeWidget* m_entity = nullptr;
    QLabel* m_scriptsTitle = nullptr;
    QListWidget* m_scripts = nullptr;
    QLabel* m_callsTitle = nullptr;
    QListWidget* m_calls = nullptr;
    QLabel* m_cutsceneTitle = nullptr;
    QTreeWidget* m_cutscene = nullptr;
    QLabel* m_partsTitle = nullptr;
    QTreeWidget* m_parts = nullptr;
    QLabel* m_materialTitle = nullptr;
    QTreeWidget* m_material = nullptr;
};

} // namespace th::app
