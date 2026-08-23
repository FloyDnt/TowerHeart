#pragma once

#include <th/core/log.hpp>

#include <QWidget>

class QPlainTextEdit;

namespace th::app {

/// Bottom "Console": receives every log message through a sink installed
/// on construction. Messages may come from worker threads, so they are
/// marshalled with a queued signal.
class ConsolePanel : public QWidget
{
    Q_OBJECT
public:
    explicit ConsolePanel(QWidget* parent = nullptr);
    ~ConsolePanel() override;

signals:
    void messageArrived(int level, const QString& category, const QString& text);

private:
    void append(int level, const QString& category, const QString& text);

    QPlainTextEdit* m_view = nullptr;
    int m_sinkId = 0;
};

} // namespace th::app
