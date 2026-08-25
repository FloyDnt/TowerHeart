#include "jobs_panel.hpp"

#include "src/app_context.hpp"

#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace th::app {
namespace {

QString stateColor(JobState state)
{
    switch (state) {
    case JobState::Finished: return QStringLiteral("#6fbf73");
    case JobState::Cancelled: return QStringLiteral("#f0c674");
    case JobState::Failed: return QStringLiteral("#ff6b6b");
    case JobState::Running: break;
    }
    return QStringLiteral("#9a9ea5");
}

QString stateText(const JobInfo& info)
{
    switch (info.state) {
    case JobState::Finished: return QStringLiteral("done");
    case JobState::Cancelled: return QStringLiteral("cancelled");
    case JobState::Failed:
        return info.message.empty() ? QStringLiteral("failed")
                                    : QStringLiteral("failed: %1").arg(QString::fromStdString(info.message));
    case JobState::Running: break;
    }
    return QString::fromStdString(info.message);
}

} // namespace

JobsPanel::JobsPanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    auto* inner = new QWidget;
    m_rows = new QVBoxLayout(inner);
    m_rows->setContentsMargins(4, 4, 4, 4);
    m_rows->setSpacing(4);

    m_placeholder = new QLabel(QStringLiteral("No running jobs"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_rows->addWidget(m_placeholder);
    m_rows->addStretch(1);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(inner);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);

    connect(&m_context, &AppContext::jobStarted, this, &JobsPanel::onStarted);
    connect(&m_context, &AppContext::jobUpdated, this, &JobsPanel::onUpdated);
    connect(&m_context, &AppContext::jobFinished, this, &JobsPanel::onFinished);

    // jobs may already be running when the panel is built
    for (const JobInfo& info : m_context.jobRegistry().snapshot()) {
        onStarted(info.id);
        if (info.done()) {
            onFinished(info.id);
        }
    }
}

void JobsPanel::onStarted(quint64 id)
{
    if (m_byId.contains(id)) {
        return;
    }
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (!info) {
        return;
    }

    Row row;
    row.widget = new QWidget;
    auto* box = new QVBoxLayout(row.widget);
    box->setContentsMargins(2, 2, 2, 2);
    box->setSpacing(2);

    auto* head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    row.title = new QLabel(QString::fromStdString(info->title));
    QFont bold = row.title->font();
    bold.setBold(true);
    row.title->setFont(bold);
    head->addWidget(row.title, 1);

    row.cancel = new QToolButton;
    row.cancel->setText(QStringLiteral("Cancel"));
    row.cancel->setToolTip(QStringLiteral("Stop this job"));
    row.cancel->setEnabled(static_cast<bool>(info->cancel));
    connect(row.cancel, &QToolButton::clicked, this, [this, id]() {
        m_context.cancelJob(id);
        const auto pending = m_byId.find(id);
        if (pending != m_byId.end()) {
            pending->cancel->setEnabled(false);
            setMessage(*pending, QStringLiteral("stopping..."));
        }
    });
    head->addWidget(row.cancel);
    box->addLayout(head);

    row.bar = new QProgressBar;
    row.bar->setRange(0, 100);
    row.bar->setValue(static_cast<int>(info->fraction * 100.0f));
    row.bar->setTextVisible(true);
    row.bar->setFixedHeight(14);
    box->addWidget(row.bar);

    row.message = new QLabel;
    // the colour is set here rather than through an object name: the finished
    // state repaints it and a rule from the theme would outrank a widget one
    row.message->setStyleSheet(QStringLiteral("color: %1").arg(stateColor(JobState::Running)));
    row.message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    box->addWidget(row.message);
    setMessage(row, QString::fromStdString(info->message));

    m_rows->insertWidget(m_rows->count() - 1, row.widget);
    m_byId.insert(id, row);
    m_order.append(id);
    trimRows();
    updatePlaceholder();
}

void JobsPanel::onUpdated(quint64 id)
{
    const auto it = m_byId.find(id);
    if (it == m_byId.end()) {
        return;
    }
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (!info) {
        dropRow(id);
        return;
    }
    it->bar->setValue(static_cast<int>(info->fraction * 100.0f));
    if (info->cancel && info->cancel->cancelled()) {
        it->cancel->setEnabled(false);
    }
    setMessage(*it, QString::fromStdString(info->message));
}

void JobsPanel::onFinished(quint64 id)
{
    const auto it = m_byId.find(id);
    if (it == m_byId.end()) {
        return;
    }
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (!info) {
        dropRow(id);
        return;
    }
    it->cancel->setEnabled(false);
    it->bar->setValue(static_cast<int>(info->fraction * 100.0f));
    it->message->setStyleSheet(QStringLiteral("color: %1").arg(stateColor(info->state)));
    setMessage(*it, stateText(*info));
    QTimer::singleShot(kKeepFinishedMs, this, [this, id]() { dropRow(id); });
}

void JobsPanel::dropRow(quint64 id)
{
    const auto it = m_byId.find(id);
    if (it == m_byId.end()) {
        return;
    }
    m_rows->removeWidget(it->widget);
    it->widget->deleteLater();
    m_byId.erase(it);
    m_order.removeAll(id);
    m_context.jobRegistry().remove(id);
    updatePlaceholder();
}

void JobsPanel::trimRows()
{
    for (int i = 0; m_order.size() > kMaxRows && i < m_order.size();) {
        const quint64 id = m_order.at(i);
        const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
        if (!info || info->done()) {
            dropRow(id);
        } else {
            ++i;
        }
    }
}

void JobsPanel::updatePlaceholder()
{
    m_placeholder->setVisible(m_byId.isEmpty());
}

void JobsPanel::setMessage(const Row& row, const QString& text)
{
    row.message->setToolTip(text);
    const int width = std::max(80, row.message->width());
    row.message->setText(QFontMetrics(row.message->font()).elidedText(text, Qt::ElideMiddle, width));
}

} // namespace th::app
