#pragma once

#include <QObject>

namespace th::app {

/// Keeps every tree of the window answering a client of the accessibility of
/// Windows (a screen reader, an automation). When a row with rows below it is
/// shut, the tree tells the toolkit that rows went away, but the cells the
/// toolkit already handed out keep the places they had, so a client asking for
/// the rows afterwards walks siblings that never end and the window hangs, one
/// core busy, until it gives up; a tree built anew answers at once. The filter
/// gives each tree, the first time it is polished, a reset of its accessible
/// table after a row is shut or opened: the cells are handed out again from the
/// rows the tree shows.
class TreeAccessFilter : public QObject
{
    Q_OBJECT
public:
    explicit TreeAccessFilter(QObject* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};

} // namespace th::app
