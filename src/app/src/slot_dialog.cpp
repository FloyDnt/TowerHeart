#include "slot_dialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace th::app {

SlotDialog::SlotDialog(u8 shaderClass, std::vector<std::pair<lab::MaterialSlot, std::string>> rows,
                       std::vector<SlotChoice> choices, QWidget* parent)
    : QDialog(parent), m_slots(std::move(rows)), m_choices(std::move(choices))
{
    setWindowTitle(tr("Set a slot of the material"));
    m_slot = new QComboBox;
    for (const auto& [slot, current] : m_slots) {
        m_slot->addItem(QStringLiteral("%1  %2").arg(slot.field).arg(QString::fromLatin1(slot.role)));
    }
    m_slot->setToolTip(tr("The slots the class %1 reads").arg(shaderClass));
    m_current = new QLabel;
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Filter by chunk or name"));
    m_list = new QListWidget;
    m_list->setMinimumSize(520, 320);
    m_list->setToolTip(tr("The textures of the pack of the material, and of System.psp, System Content1 and System "
                          "Content2, which the game holds on every map; cube maps for a reflection alone"));
    auto* form = new QFormLayout;
    form->addRow(tr("Slot"), m_slot);
    form->addRow(tr("Names now"), m_current);
    form->addRow(tr("Filter"), m_filter);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_set = buttons->addButton(tr("Set"), QDialogButtonBox::AcceptRole);
    m_set->setDefault(true);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_list, 1);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_slot, &QComboBox::currentIndexChanged, this, &SlotDialog::fill);
    connect(m_filter, &QLineEdit::textChanged, this, &SlotDialog::fill);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) { m_set->setEnabled(row >= 0); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
    fill();
}

void SlotDialog::fill()
{
    const std::optional<lab::MaterialSlot> chosen = slot();
    m_list->clear();
    m_shown.clear();
    if (!chosen) {
        m_set->setEnabled(false);
        return;
    }
    m_current->setText(QString::fromStdString(m_slots[static_cast<size_t>(m_slot->currentIndex())].second));
    m_shown = choicesOf(m_choices, *chosen, m_filter->text().toStdString());
    for (const SlotChoice* choice : m_shown) {
        m_list->addItem(QString::fromStdString(choice->label));
    }
    m_set->setEnabled(m_list->currentRow() >= 0);
}

void SlotDialog::preselect(u32 field, const SlotChoice* choice)
{
    for (size_t i = 0; i < m_slots.size(); ++i) {
        if (m_slots[i].first.field == field) {
            m_slot->setCurrentIndex(static_cast<int>(i));
        }
    }
    fill();
    for (size_t i = 0; i < m_shown.size() && choice != nullptr; ++i) {
        // the choice may come from another copy of the list: the texture names it
        if (m_shown[i]->texture.chunk == choice->texture.chunk && m_shown[i]->texture.pack == choice->texture.pack) {
            m_list->setCurrentRow(static_cast<int>(i));
            m_list->scrollToItem(m_list->item(static_cast<int>(i)));
        }
    }
}

std::optional<lab::MaterialSlot> SlotDialog::slot() const
{
    const int index = m_slot->currentIndex();
    if (index < 0 || index >= static_cast<int>(m_slots.size())) {
        return std::nullopt;
    }
    return m_slots[static_cast<size_t>(index)].first;
}

const SlotChoice* SlotDialog::choice() const
{
    const int row = m_list->currentRow();
    return row >= 0 && row < static_cast<int>(m_shown.size()) ? m_shown[static_cast<size_t>(row)] : nullptr;
}

} // namespace th::app
