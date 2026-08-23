#include "console_panel.hpp"

#include <QPlainTextEdit>
#include <QVBoxLayout>

namespace th::app {

ConsolePanel::ConsolePanel(QWidget* parent) : QWidget(parent)
{
    m_view = new QPlainTextEdit;
    m_view->setReadOnly(true);
    m_view->setMaximumBlockCount(5000);
    m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    m_view->setFont(mono);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_view);

    connect(this, &ConsolePanel::messageArrived, this, &ConsolePanel::append, Qt::QueuedConnection);
    m_sinkId = log::addSink([this](const log::Message& message) {
        emit messageArrived(static_cast<int>(message.level), QString::fromStdString(message.category),
                            QString::fromStdString(message.text));
    });
}

ConsolePanel::~ConsolePanel()
{
    log::removeSink(m_sinkId);
}

void ConsolePanel::append(int level, const QString& category, const QString& text)
{
    static const char* colors[] = {"#7a7d82", "#9a9ea5", "#e6e6e6", "#f0c674", "#ff6b6b"};
    const int index = level < 0 ? 0 : level > 4 ? 4 : level;
    m_view->appendHtml(QStringLiteral("<span style=\"color:%1\">[%2] %3: %4</span>")
                           .arg(QString::fromLatin1(colors[index]),
                                QString::fromLatin1(log::levelName(static_cast<log::Level>(index))), category,
                                text.toHtmlEscaped()));
}

} // namespace th::app
