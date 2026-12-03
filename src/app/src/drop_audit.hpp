#pragma once

#include <th/core/types.hpp>

#include <QObject>
#include <QPoint>

#include <string>
#include <unordered_set>

class QDropEvent;
class QWidget;

namespace th::map {
struct Entity;
} // namespace th::map

namespace th::app {

class AppContext;

/// `--audit drop=<template id>`: once the map --open names is open, hands the
/// top level window of `window` the enter, one move and the drop of a drag
/// that carries the template (the data the Assets panel puts on a drag of its
/// row), with no drag of the system behind them: the enter over the Assets
/// panel, the move and the drop at the middle of the viewport. Logs what the
/// window answered to each, the widget under the point and the one that takes
/// drops there, and the entity the drop added: whether it is the selection,
/// whether the scene holds a marker of it and, for a point light, its light.
/// Then takes the add back by an undo and quits with 0 once the entity is
/// gone again, with 1 when none was added or the undo left it.
class DropAudit : public QObject
{
    Q_OBJECT
public:
    /// Rest after the map opens, so the switches that follow it (--map-select)
    /// have run.
    static constexpr int kSettleMs = 3000;
    /// The audit ends with a failure line if the drop has added nothing by then.
    static constexpr int kDeadlineMs = 120000;

    DropAudit(AppContext& context, QWidget& window, u32 templateId);

private:
    void drag();
    /// The open map followed a step: the entity the drop added, if it is in,
    /// then the undo of the add.
    void landed();
    /// Once the step that added it is through (the selection is restored
    /// after the map is patched): the entity as the open map shows it, then
    /// the undo of the add.
    void checkAdded();
    /// The line of the entity the drop added, as the open map shows it.
    [[nodiscard]] std::string addedLine(const map::Entity& entity, const std::string& group) const;
    void report(const char* step, const QPoint& at, const QDropEvent& event) const;
    /// Where the enter happens: the middle of the Assets panel, where a real
    /// drag starts, else (the panel hidden or floated out of the window) the
    /// top left corner of the window.
    [[nodiscard]] QPoint startPoint() const;
    void finish(int code, const std::string& line);

    AppContext& m_context;
    QWidget& m_window;
    u32 m_templateId = 0;
    std::unordered_set<u32> m_before;
    bool m_started = false;
    bool m_dropped = false;
    bool m_finished = false;
    u32 m_added = 0; // the entity the drop added, once the map holds it
    std::string m_addedLine;
};

} // namespace th::app
