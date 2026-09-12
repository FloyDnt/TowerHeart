#pragma once

#include "toast_queue.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <unordered_map>
#include <utility>
#include <vector>

class QTimer;
class QVBoxLayout;

namespace th::app {

/// Column of toast notifications, anchored to the bottom right corner of
/// `parent` and drawn over whatever it shows. Owns a ToastQueue and rebuilds
/// its child frames from ToastQueue::visible() whenever the queue changes;
/// one QTimer ticks the queue so an Info fades on its own. Not a second status
/// bar: this only ever shows the outcome of a long operation or the failure
/// to open something, never the running commentary statusMessage() carries.
class ToastStack : public QWidget
{
    Q_OBJECT
public:
    explicit ToastStack(QWidget* parent);

    /// Pushes onto the queue and rebuilds the widgets over it; `actions` are
    /// the labels of the buttons the toast offers, e.g. "Open folder", and
    /// `targets` (aligned with `actions`, or empty for none of them) is what
    /// pressing each one opens - a path handed back verbatim by
    /// actionTriggered() rather than read from whatever state the caller
    /// holds when the button is actually pressed.
    void push(ToastKind kind, const QString& title, const QString& text, const QStringList& actions = {},
              const QStringList& targets = {});

signals:
    /// One of a toast's action buttons was pressed - the id of the toast, the
    /// label of the button, and the target that came with it (empty if the
    /// push carried none), so MainWindow acts on the toast's own target
    /// rather than looking up its own current state by the button's label.
    void actionTriggered(quint64 id, const QString& action, const QString& target);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// Recomputes ToastQueue::visible() and, only when it actually changed
    /// (by id and count - text and actions of a given id never change once
    /// pushed), tears down and rebuilds the frames. Skipping a rebuild when
    /// nothing changed matters here: rebuilding under a hovered toast would
    /// fire a leave event on it and cancel the very hold that is meant to
    /// keep it on screen.
    void rebuild();
    /// Sizes to content and moves to the bottom right corner of the parent.
    void reposition();
    void dismiss(quint64 id);

    ToastQueue m_queue;
    QTimer* m_timer = nullptr;
    QVBoxLayout* m_layout = nullptr;
    std::unordered_map<QWidget*, quint64> m_frames;   // one toast frame -> its id
    std::vector<std::pair<quint64, int>> m_lastBuilt; // (id, count) of the last rebuild
};

} // namespace th::app
