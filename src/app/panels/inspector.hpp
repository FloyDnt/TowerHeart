#pragma once

#include "src/slot_choice.hpp"

#include <th/project/catalog.hpp>

#include <QWidget>

#include <optional>
#include <unordered_map>

class QListWidget;
class QPushButton;
class QVBoxLayout;
class QModelIndex;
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
/// Whatever these rows open is a step from the document in front: its tab
/// is kept, and what was opened takes a preview tab of its own.
///
/// The fields of a record (Structure) and of the picked entity (Fields) are
/// edited in place: a field the schema types as a number, a vector, a
/// quaternion, a string or a colour opens a line edit on a double click or F2,
/// and Enter hands the value to the edit session of the file. The row shows
/// the stored value until the session has applied the new one; a field the
/// session holds an edit of is tinted. An edited file is read from its session.
///
/// *Set a slot...* under the material points one of its slots at a texture it
/// can name (SlotDialog), a step of the edit session of its pack; the material
/// and every model drawn after the step read the slot from the session.
class Inspector : public QWidget
{
    Q_OBJECT
public:
    explicit Inspector(AppContext& context, QWidget* parent = nullptr);

    /// The --material switch: "slot=<field|role>,texture=<chunk|pack|chunk>"
    /// with "confirm=1" for the step without the question; it lands on the
    /// material the Inspector shows, or the next one it shows.
    void applyMaterialSwitch(const QString& settings);
    /// The title over the asset part: the name of the asset shown, or what
    /// stands there while none is.
    [[nodiscard]] QString title() const;

private:
    void show(const project::AssetEntry* asset);
    /// The title over the asset part while no asset is shown: "No asset
    /// selected" beside an entity or a cutscene event, "Nothing selected"
    /// when neither is shown either.
    void showEmptyTitle();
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
    /// The material rows and *Set a slot...* under them.
    void addMaterialSection(QVBoxLayout& layout);
    void showMaterialThumbnails();
    void openSlot(QTreeWidgetItem* item);
    /// The question of a slot (SlotDialog), set to what the switch asks when
    /// one is given; the step goes to the session of the pack of the material.
    void setSlot(const std::optional<MaterialSwitch>& wanted);
    /// The textures the open material can name: its own pack as its session
    /// holds it and the system packs as the window shows them.
    [[nodiscard]] std::vector<SlotChoice> materialChoices() const;
    /// Opens the script of the open map named `name`, a step from the map.
    void openMapScript(const QString& name);
    /// The value typed into the cell at `index` goes to the session of its
    /// file; the cell itself keeps the stored value.
    void commitField(const QModelIndex& index, const QString& text);
    /// Opens the value cell of the current row of `tree` when it is editable.
    void editCurrent(QTreeWidget* tree);
    /// Shows the selected asset and the entity again after an edit of `file`.
    void onEditsChanged(const QString& file);
    /// Makes the row of the edit applied last the current one of `tree` and
    /// scrolls to it, when the tree shows that field.
    void revealLastEdit(QTreeWidget* tree);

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
    QPushButton* m_setSlot = nullptr;
    /// What --material asked, for the material shown next.
    std::optional<MaterialSwitch> m_wantedSlot;
    /// The place and the field of the edit applied last ("entity=33554756",
    /// "20"), the row brought into view when its section is shown again.
    QString m_lastEditLocator;
    QString m_lastEditField;
};

} // namespace th::app
