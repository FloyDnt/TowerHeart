#pragma once

#include <QHash>
#include <QList>
#include <QWidget>

class QLabel;
class QProgressBar;
class QToolButton;
class QVBoxLayout;

namespace th::app {

class AppContext;

/// Left side "Jobs": one row per long running job — title, progress bar,
/// current message and a cancel button. Rows of finished jobs stay for a
/// moment with their outcome and then drop out, so the list stays short.
class JobsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit JobsPanel(AppContext& context, QWidget* parent = nullptr);

    /// How long a finished row stays visible.
    static constexpr int kKeepFinishedMs = 4000;

    /// Hard cap on the rows; the oldest finished ones go first.
    static constexpr int kMaxRows = 40;

private:
    struct Row
    {
        QWidget* widget = nullptr;
        QLabel* title = nullptr;
        QProgressBar* bar = nullptr;
        QLabel* message = nullptr;
        QToolButton* cancel = nullptr;
    };

    void onStarted(quint64 id);
    void onUpdated(quint64 id);
    void onFinished(quint64 id);
    void dropRow(quint64 id);
    void trimRows();
    void updatePlaceholder();
    void setMessage(const Row& row, const QString& text);

    AppContext& m_context;
    QVBoxLayout* m_rows = nullptr;
    QLabel* m_placeholder = nullptr;
    QHash<quint64, Row> m_byId;
    QList<quint64> m_order;
};

} // namespace th::app
