#include "shortcut_layout.hpp"

#include "key_layout.hpp"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QKeyCombination>
#include <QKeyEvent>
#include <QKeySequence>
#include <QList>
#include <QWidget>

#include <algorithm>

namespace th::app {

namespace {

/// The modifiers a shortcut is spelled with; a press also carries the state of
/// the keypad and of the layout group, which no QKeySequence names.
constexpr Qt::KeyboardModifiers kShortcutModifiers =
    Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;

bool hasShortcut(const QAction& action, const QKeySequence& sequence)
{
    if (!action.isEnabled()) {
        return false;
    }
    const QList<QKeySequence> shortcuts = action.shortcuts();
    return std::find(shortcuts.begin(), shortcuts.end(), sequence) != shortcuts.end();
}

} // namespace

QAction* actionForShortcut(QWidget* focus, const QKeySequence& sequence)
{
    if (focus == nullptr || sequence.isEmpty()) {
        return nullptr;
    }
    // the focus chain first: the context a widget shortcut resolves in, and
    // where the camera actions of the viewport sit
    for (QWidget* widget = focus; widget != nullptr; widget = widget->parentWidget()) {
        for (QAction* action : widget->actions()) {
            if (action->shortcutContext() == Qt::WidgetShortcut && widget != focus) {
                continue;
            }
            if (hasShortcut(*action, sequence)) {
                return action;
            }
        }
    }
    // a window shortcut answers wherever the focus is inside that window, and
    // the menus and the tool bar are what parent those actions
    QWidget* window = focus->window();
    if (window == nullptr) {
        return nullptr;
    }
    for (QAction* action : window->findChildren<QAction*>()) {
        const Qt::ShortcutContext context = action->shortcutContext();
        if (context != Qt::WindowShortcut && context != Qt::ApplicationShortcut) {
            continue;
        }
        if (hasShortcut(*action, sequence)) {
            return action;
        }
    }
    return nullptr;
}

ShortcutLayoutFilter::ShortcutLayoutFilter(QObject* parent) : QObject(parent) {}

bool ShortcutLayoutFilter::eventFilter(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease) {
        return false;
    }
    auto* key = static_cast<QKeyEvent*>(event);
    const int cap = latinKeyForVirtualKey(key->nativeVirtualKey());
    if (cap == 0 || cap == key->key()) {
        return false; // a Latin layout, or a key no shortcut can spell
    }

    if (type == QEvent::KeyPress) {
        const Qt::KeyboardModifiers modifiers = key->modifiers() & kShortcutModifiers;
        const QKeySequence sequence(QKeyCombination(modifiers, static_cast<Qt::Key>(cap)));
        if (QAction* action = actionForShortcut(QApplication::focusWidget(), sequence)) {
            action->trigger();
            return true;
        }
    }
    // a widget can read a chord itself instead of binding an action (Ctrl+A of
    // an item view is read by its keyPressEvent), so a chord that answered no
    // action still goes on, with the cap in place of the letter; the text is
    // kept as it came, so a field types what the layout says and only the key
    // code changes. Ctrl and a letter already reach Qt as the Latin letter -
    // the control character it types says which one - which is why only the
    // plain keys were ever lost, but Alt and Meta carry no such hint
    if ((key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0) {
        return false;
    }
    QKeyEvent corrected(type, cap, key->modifiers(), key->nativeScanCode(), key->nativeVirtualKey(),
                        key->nativeModifiers(), key->text(), key->isAutoRepeat(), static_cast<quint16>(key->count()));
    QCoreApplication::sendEvent(watched, &corrected);
    return true;
}

} // namespace th::app
