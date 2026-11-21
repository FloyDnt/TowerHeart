#pragma once

#include "slot_choice.hpp"

#include <th/lab/slot_edit.hpp>

#include <QDialog>

#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace th::app {

/// Sets a slot of a material to a texture it can name: the slots its class
/// reads, each with the texture it names now, and the textures of the pack of
/// the material and of the system packs (cube maps for a reflection alone).
class SlotDialog : public QDialog
{
    Q_OBJECT
public:
    SlotDialog(u8 shaderClass, std::vector<std::pair<lab::MaterialSlot, std::string>> rows,
               std::vector<SlotChoice> choices, QWidget* parent = nullptr);

    /// Picks the slot of that field and the texture of that choice.
    void preselect(u32 field, const SlotChoice* choice);
    [[nodiscard]] std::optional<lab::MaterialSlot> slot() const;
    [[nodiscard]] const SlotChoice* choice() const;

private:
    /// The list of textures follows the slot and the filter.
    void fill();

    std::vector<std::pair<lab::MaterialSlot, std::string>> m_slots; // the slot and the texture it names now
    std::vector<SlotChoice> m_choices;
    std::vector<const SlotChoice*> m_shown;
    QComboBox* m_slot = nullptr;
    QLineEdit* m_filter = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_current = nullptr;
    QPushButton* m_set = nullptr;
};

} // namespace th::app
