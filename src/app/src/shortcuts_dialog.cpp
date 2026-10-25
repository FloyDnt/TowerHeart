#include "shortcuts_dialog.hpp"

#include "shortcut_table.hpp"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <array>
#include <string_view>

namespace th::app {

namespace {

// the order the groups are listed in; a where the table never uses would
// just add an empty group nobody sees below
constexpr std::array<const char*, 6> kGroupOrder = {"Window", "Viewport", "Map", "Assets", "Inspector", "Fly camera"};

} // namespace

ShortcutsDialog::ShortcutsDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Keyboard Shortcuts"));

    auto* root = new QVBoxLayout(this);
    for (const char* group : kGroupOrder) {
        auto* form = new QFormLayout;
        bool any = false;
        for (const ShortcutEntry& entry : shortcutTable()) {
            if (std::string_view(entry.where) != group) {
                continue;
            }
            form->addRow(QString::fromLatin1(entry.keys), new QLabel(QString::fromLatin1(entry.title)));
            any = true;
        }
        if (!any) {
            continue;
        }
        auto* box = new QGroupBox(QString::fromLatin1(group));
        box->setLayout(form);
        root->addWidget(box);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setToolTip(QStringLiteral("Close this dialog"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

} // namespace th::app
