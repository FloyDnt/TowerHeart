#pragma once

#include <QObject>

class QAction;
class QKeySequence;
class QWidget;

namespace th::app {

/// Makes the shortcuts of the menus, the tool bar and the panels answer on a
/// non-Latin keyboard layout. Such a layout hands Qt the letter the key types
/// rather than the one printed on the cap, so QKeySequence matches no plain
/// letter shortcut - F frames the scene and nothing happens - while the native
/// virtual key is the cap itself, which is what the shortcut means (see
/// key_layout.hpp).
///
/// Installed on the application, it reads a press only after Qt itself failed
/// to match it as a shortcut - a matched one is never delivered as a key -
/// so a Latin layout goes nowhere near it and nothing can fire twice. A press
/// whose cap answers a shortcut of the focus chain or the window triggers it;
/// a chord that answers none is handed on with the cap in place of the letter,
/// which is what a widget reading the key itself needs. A press without
/// Ctrl/Alt/Meta is left exactly as it came, so typing a letter into a search
/// box stays typing.
class ShortcutLayoutFilter : public QObject
{
    Q_OBJECT
public:
    explicit ShortcutLayoutFilter(QObject* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};

/// The action `sequence` would trigger from the focus chain of `focus` or from
/// its window, by the rules of Qt::ShortcutContext, or null. Exposed for the
/// filter above and for a scenario that has to name what a key would do.
[[nodiscard]] QAction* actionForShortcut(QWidget* focus, const QKeySequence& sequence);

} // namespace th::app
