#pragma once

#include <QObject>
#include <QString>

class QUndoStack;

namespace th::app {

class AppContext;

/// The Edit menu's undo stack. It mirrors the edit sessions of AppContext and
/// owns no bytes: every command names the file of one edit, its undo asks the
/// session of that file to take its last edit back and its redo to apply the
/// edit undone last again. A command is pushed once the session has applied
/// the edit (editApplied()), so its first redo does nothing; the stack is
/// built again from the history of the sessions when one of them goes away.
class EditHistory : public QObject
{
    Q_OBJECT
public:
    explicit EditHistory(AppContext& context, QObject* parent = nullptr);

    [[nodiscard]] QUndoStack& stack() { return *m_stack; }

    /// Undo and redo are offered while no step of any session is on its way:
    /// the next step of the stack is the edit the session holds last only
    /// once the steps before it have landed.
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    /// "position of PQ_BLOCKER_01", empty when there is nothing to take back.
    [[nodiscard]] QString undoText() const;
    [[nodiscard]] QString redoText() const;

    void undo();
    void redo();

signals:
    /// canUndo(), canRedo() or the texts may read differently now.
    void changed();

private:
    void rebuild();

    AppContext& m_context;
    QUndoStack* m_stack = nullptr;
};

} // namespace th::app
