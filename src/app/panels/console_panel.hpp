#pragma once

#include "src/console_log.hpp"

#include <th/core/log.hpp>

#include <QWidget>

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QPoint;

namespace th::app {

/// Bottom "Console": receives every log message through a sink installed on
/// construction, keeps the last entries in a ConsoleLog, and shows only the
/// ones the toolbar's filter (level, category, text search) lets through.
/// Messages may come from worker threads, so they are marshalled through a
/// queued signal before they reach the log or the view.
class ConsolePanel : public QWidget
{
    Q_OBJECT
public:
    explicit ConsolePanel(QWidget* parent = nullptr);
    ~ConsolePanel() override;

    /// Applies a filter parsed elsewhere (the --console switch), moving the
    /// toolbar controls to match and rebuilding the view. See
    /// parseConsoleFilter(); "show" is not part of ConsoleFilter and is the
    /// caller's job (it raises this dock rather than narrowing it).
    void setFilter(const ConsoleFilter& filter);

signals:
    void messageArrived(int level, const QString& category, const QString& text);

private:
    void append(int level, const QString& category, const QString& text);
    void appendLine(const ConsoleEntry& entry);
    void rebuildView();
    void refreshCategoryCombo();
    void copySelectionOrAll();
    void clearLog();
    void openLogFile();
    void showContextMenu(const QPoint& where);

    ConsoleLog m_log;
    ConsoleFilter m_filter;
    QComboBox* m_levelFilter = nullptr;
    QComboBox* m_categoryFilter = nullptr;
    QLineEdit* m_search = nullptr;
    QPlainTextEdit* m_view = nullptr;
    int m_sinkId = 0;
};

} // namespace th::app
