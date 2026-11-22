#include "tree_access.hpp"

#include <QAccessible>
#include <QEvent>
#include <QTreeView>

namespace th::app {

namespace {

constexpr const char* kGuarded = "thTreeAccessGuarded";

/// The accessible table of `tree` read again from the rows it shows.
void resetAccessibleTable(QTreeView* tree)
{
    if (!QAccessible::isActive()) {
        return;
    }
    QAccessibleTableModelChangeEvent reset(tree, QAccessibleTableModelChangeEvent::ModelReset);
    QAccessible::updateAccessibility(&reset);
}

} // namespace

TreeAccessFilter::TreeAccessFilter(QObject* parent) : QObject(parent) {}

bool TreeAccessFilter::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::Polish) {
        return false;
    }
    auto* tree = qobject_cast<QTreeView*>(watched);
    if (tree == nullptr || tree->property(kGuarded).toBool()) {
        return false;
    }
    tree->setProperty(kGuarded, true);
    connect(tree, &QTreeView::collapsed, tree, [tree]() { resetAccessibleTable(tree); });
    connect(tree, &QTreeView::expanded, tree, [tree]() { resetAccessibleTable(tree); });
    return false;
}

} // namespace th::app
