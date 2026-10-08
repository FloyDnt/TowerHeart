#include "edit_history.hpp"

#include "app_context.hpp"

#include <QUndoCommand>
#include <QUndoStack>

#include <string>

namespace th::app {

namespace {

/// One edit of one file. The session has applied it by the time the command
/// is pushed, and QUndoStack::push() calls redo() at once, so the first redo
/// is passed over.
class EditCommand : public QUndoCommand
{
public:
    EditCommand(AppContext& context, std::string file, const QString& label)
        : QUndoCommand(label), m_context(context), m_file(std::move(file))
    {}

    void undo() override { m_context.undoEdit(m_file); }

    void redo() override
    {
        if (m_applied) {
            m_applied = false;
            return;
        }
        m_context.redoEdit(m_file);
    }

private:
    AppContext& m_context;
    std::string m_file;
    bool m_applied = true;
};

} // namespace

EditHistory::EditHistory(AppContext& context, QObject* parent) : QObject(parent), m_context(context)
{
    m_stack = new QUndoStack(this);
    connect(&m_context, &AppContext::editApplied, this, [this](const QString& file, const QString& label) {
        m_stack->push(new EditCommand(m_context, file.toStdString(), label));
    });
    connect(&m_context, &AppContext::editHistoryReset, this, &EditHistory::rebuild);
    connect(&m_context, &AppContext::projectClosed, this, [this]() { m_stack->clear(); });
    connect(m_stack, &QUndoStack::indexChanged, this, &EditHistory::changed);
    connect(m_stack, &QUndoStack::cleanChanged, this, &EditHistory::changed);
    // a step of a session starting or landing moves canUndo() as well
    connect(&m_context, &AppContext::jobStarted, this, &EditHistory::changed);
    connect(&m_context, &AppContext::jobFinished, this, &EditHistory::changed);
    connect(&m_context, &AppContext::editsChanged, this, &EditHistory::changed);
}

bool EditHistory::canUndo() const
{
    return m_stack->canUndo() && !m_context.editBusy();
}

bool EditHistory::canRedo() const
{
    return m_stack->canRedo() && !m_context.editBusy();
}

QString EditHistory::undoText() const
{
    return m_stack->undoText();
}

QString EditHistory::redoText() const
{
    return m_stack->redoText();
}

void EditHistory::undo()
{
    if (canUndo()) {
        m_stack->undo();
    }
}

void EditHistory::redo()
{
    if (canRedo()) {
        m_stack->redo();
    }
}

void EditHistory::rebuild()
{
    // the commands come back already applied, as the sessions hold them; what
    // was undone is not offered again
    m_stack->clear();
    for (const EditSessions::HistoryStep& step : m_context.edits().history()) {
        m_stack->push(new EditCommand(m_context, step.file, QString::fromStdString(step.label)));
    }
    emit changed();
}

} // namespace th::app
