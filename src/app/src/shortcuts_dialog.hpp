#pragma once

#include <QDialog>

namespace th::app {

/// Help > Keyboard shortcuts... (F1): every row of shortcutTable(), grouped by
/// where it acts. Opened with QDialog::open() like the settings dialog, so
/// the automation's own F1 keeps the rest of a run going; Esc or the Close
/// button dismiss it, both through QDialog::reject().
class ShortcutsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ShortcutsDialog(QWidget* parent = nullptr);
};

} // namespace th::app
