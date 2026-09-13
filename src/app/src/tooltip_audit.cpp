#include "tooltip_audit.hpp"

#include <th/core/log.hpp>

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QLatin1Char>
#include <QLatin1String>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QScrollBar>
#include <QString>
#include <QTabBar>
#include <QToolBar>
#include <QWidget>

namespace th::app {

namespace {

QString widgetLabel(const QWidget& widget)
{
    if (!widget.objectName().isEmpty()) {
        return widget.objectName();
    }
    if (const auto* button = qobject_cast<const QAbstractButton*>(&widget)) {
        return button->text();
    }
    return QStringLiteral("(unnamed)");
}

/// The line edit a QAbstractSpinBox (or an editable QComboBox, none of ours
/// are) keeps to show its own value: its tooltip is the spin box's, not a
/// second one to set.
bool isInternalEditor(const QWidget& widget)
{
    QWidget* parent = widget.parentWidget();
    return qobject_cast<QAbstractSpinBox*>(parent) != nullptr || qobject_cast<QComboBox*>(parent) != nullptr;
}

/// The clear button setClearButtonEnabled(true) grows inside its own
/// QLineEdit: its meaning is the field's tooltip, not a second one of its own.
bool isLineEditButton(const QWidget& widget)
{
    return qobject_cast<QLineEdit*>(widget.parentWidget()) != nullptr;
}

/// A button Qt built and named for itself (its own "qt_" prefix convention),
/// or one whose place is a dock's title bar, a tab bar's scroll arrows or a
/// menu bar's overflow chevron - window chrome with a universally known
/// meaning that no application code here places or owns.
bool isPrivateChrome(const QWidget& widget)
{
    if (widget.objectName().startsWith(QLatin1String("qt_"))) {
        return true;
    }
    QWidget* parent = widget.parentWidget();
    return qobject_cast<QDockWidget*>(parent) != nullptr || qobject_cast<QTabBar*>(parent) != nullptr ||
           qobject_cast<QMenuBar*>(parent) != nullptr;
}

template <typename Widget>
void auditWidgets(QWidget& window, int& missing)
{
    for (Widget* widget : window.findChildren<Widget*>()) {
        // a toolbar builds its own button for every QAction it carries (that
        // button mirrors the action's tooltip, not a second one to set), and a
        // scroll bar is chrome a tree, table or text edit grows on its own,
        // not a control anyone reads a tooltip off
        if (isInternalEditor(*widget) || isPrivateChrome(*widget) || isLineEditButton(*widget) ||
            qobject_cast<QToolBar*>(widget->parentWidget()) != nullptr ||
            qobject_cast<QScrollBar*>(widget) != nullptr) {
            continue;
        }
        if (widget->toolTip().isEmpty()) {
            ++missing;
            log::warning("audit", "no tooltip: {} \"{}\" in {}", widget->metaObject()->className(),
                         widgetLabel(*widget).toStdString(), window.windowTitle().toStdString());
        }
    }
}

} // namespace

int auditTooltips()
{
    int missing = 0;
    for (QWidget* window : QApplication::topLevelWidgets()) {
        // a QMenu is a top level window of its own (Qt::Popup) whether or not
        // it is open, so walking it here would only repeat what the real
        // window that owns it already reaches through the QObject tree
        if (qobject_cast<QMenu*>(window) != nullptr) {
            continue;
        }
        for (QAction* action : window->findChildren<QAction*>()) {
            // an action that only opens a menu (a top menu bar entry, a
            // submenu) names itself in its own label, and a QToolBar keeps a
            // toggleViewAction() of its own that is never placed on any menu -
            // neither has anything left for a tooltip to add
            if (action->isSeparator() || action->text().isEmpty() || action->menu() != nullptr ||
                qobject_cast<QToolBar*>(action->parent()) != nullptr) {
                continue;
            }
            const QString plainText = QString(action->text()).remove(QLatin1Char('&'));
            if (action->toolTip() == plainText) {
                ++missing;
                log::warning("audit", "no tooltip: QAction \"{}\" in {}", plainText.toStdString(),
                             window->windowTitle().toStdString());
            }
        }
        auditWidgets<QAbstractButton>(*window, missing);
        auditWidgets<QComboBox>(*window, missing);
        auditWidgets<QLineEdit>(*window, missing);
        auditWidgets<QAbstractSlider>(*window, missing);
        auditWidgets<QAbstractSpinBox>(*window, missing);
    }
    log::info("audit", "tooltip audit: {} missing", missing);
    return missing;
}

} // namespace th::app
