#include "console_panel.hpp"

#include <th/core/file.hpp>

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace th::app {

namespace {

// bound on the view's own block count, so lines from before the ring's tail
// evicted them do not linger in the QPlainTextEdit forever between rebuilds
constexpr int kViewBlockLimit = 5000;

constexpr const char* kLevelColors[] = {"#7a7d82", "#9a9ea5", "#e6e6e6", "#f0c674", "#ff6b6b"};

QString colorOf(log::Level level)
{
    const int index = static_cast<int>(level) < 0 ? 0 : static_cast<int>(level) > 4 ? 4 : static_cast<int>(level);
    return QString::fromLatin1(kLevelColors[index]);
}

std::filesystem::path logFilePath()
{
    return file::userDataDir() / "logs" / "towerheart.log";
}

} // namespace

ConsolePanel::ConsolePanel(QWidget* parent) : QWidget(parent)
{
    m_levelFilter = new QComboBox;
    for (const log::Level level :
         {log::Level::Trace, log::Level::Debug, log::Level::Info, log::Level::Warning, log::Level::Error}) {
        m_levelFilter->addItem(QString::fromLatin1(log::levelName(level)), static_cast<int>(level));
    }
    m_levelFilter->setToolTip(QStringLiteral("Show this level and above"));

    m_categoryFilter = new QComboBox;
    m_categoryFilter->addItem(QStringLiteral("All"), QString());
    m_categoryFilter->setToolTip(QStringLiteral("Category"));

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Filter text..."));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Show only lines containing this text"));

    auto* copyButton = new QPushButton(QStringLiteral("Copy"));
    copyButton->setToolTip(QStringLiteral("Copy the selection, or every visible line if nothing is selected"));
    auto* clearButton = new QPushButton(QStringLiteral("Clear"));
    clearButton->setToolTip(QStringLiteral("Clear the console; the log file is not touched"));
    auto* openLogButton = new QPushButton(QStringLiteral("Open log file"));
    openLogButton->setToolTip(QString::fromStdWString(logFilePath().wstring()));

    m_view = new QPlainTextEdit;
    m_view->setReadOnly(true);
    m_view->setMaximumBlockCount(kViewBlockLimit);
    m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    QFont mono(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    m_view->setFont(mono);

    auto* toolbar = new QHBoxLayout;
    toolbar->addWidget(m_levelFilter);
    toolbar->addWidget(m_categoryFilter);
    toolbar->addWidget(m_search, 1);
    toolbar->addWidget(copyButton);
    toolbar->addWidget(clearButton);
    toolbar->addWidget(openLogButton);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(toolbar);
    layout->addWidget(m_view);

    connect(this, &ConsolePanel::messageArrived, this, &ConsolePanel::append, Qt::QueuedConnection);
    connect(m_levelFilter, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_filter.minLevel = static_cast<log::Level>(m_levelFilter->itemData(index).toInt());
        rebuildView();
    });
    connect(m_categoryFilter, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_filter.category = m_categoryFilter->itemData(index).toString().toStdString();
        rebuildView();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_filter.find = text.toStdString();
        rebuildView();
    });
    connect(copyButton, &QPushButton::clicked, this, &ConsolePanel::copySelectionOrAll);
    connect(clearButton, &QPushButton::clicked, this, &ConsolePanel::clearLog);
    connect(openLogButton, &QPushButton::clicked, this, &ConsolePanel::openLogFile);
    connect(m_view, &QWidget::customContextMenuRequested, this, &ConsolePanel::showContextMenu);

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
    ConsoleEntry entry{static_cast<log::Level>(level), category.toStdString(), text.toStdString()};
    // categories() returns a fresh vector each call, so both ends of the
    // search have to come from the one instance kept here - two calls would
    // compare iterators of two different temporaries
    const std::vector<std::string> knownCategories = m_log.categories();
    const bool isNewCategory =
        std::find(knownCategories.begin(), knownCategories.end(), entry.category) == knownCategories.end();
    m_log.push(entry);
    if (isNewCategory) {
        refreshCategoryCombo();
    }
    if (m_filter.passes(entry)) {
        appendLine(entry);
    }
}

void ConsolePanel::appendLine(const ConsoleEntry& entry)
{
    m_view->appendHtml(QStringLiteral("<span style=\"color:%1\">%2</span>")
                           .arg(colorOf(entry.level), QString::fromStdString(formatEntry(entry)).toHtmlEscaped()));
}

void ConsolePanel::rebuildView()
{
    m_view->clear();
    for (const ConsoleEntry& entry : m_log.entries()) {
        if (m_filter.passes(entry)) {
            appendLine(entry);
        }
    }
}

void ConsolePanel::refreshCategoryCombo()
{
    // m_filter.category, not the combo's own current item, is the selection
    // to restore: a filter applied by setFilter() before its category ever
    // logged a line stays selected once that category's first entry adds it
    // to the list, rather than being left on "All" forever
    const QSignalBlocker blocker(m_categoryFilter);
    m_categoryFilter->clear();
    m_categoryFilter->addItem(QStringLiteral("All"), QString());
    for (const std::string& category : m_log.categories()) {
        m_categoryFilter->addItem(QString::fromStdString(category), QString::fromStdString(category));
    }
    const int index = m_categoryFilter->findData(QString::fromStdString(m_filter.category));
    m_categoryFilter->setCurrentIndex(index < 0 ? 0 : index);
}

void ConsolePanel::copySelectionOrAll()
{
    if (m_view->textCursor().hasSelection()) {
        m_view->copy();
        return;
    }
    QStringList lines;
    for (const ConsoleEntry& entry : m_log.entries()) {
        if (m_filter.passes(entry)) {
            lines << QString::fromStdString(formatEntry(entry));
        }
    }
    QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

void ConsolePanel::clearLog()
{
    m_log.clear();
    m_view->clear();
}

void ConsolePanel::openLogFile()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(logFilePath().wstring())));
}

void ConsolePanel::showContextMenu(const QPoint& where)
{
    QMenu menu(this);
    QAction* copy = menu.addAction(QStringLiteral("Copy"));
    copy->setToolTip(QStringLiteral("Copy the selection, or every visible line if nothing is selected"));
    connect(copy, &QAction::triggered, this, &ConsolePanel::copySelectionOrAll);
    QAction* clear = menu.addAction(QStringLiteral("Clear"));
    clear->setToolTip(QStringLiteral("Clear the console; the log file is not touched"));
    connect(clear, &QAction::triggered, this, &ConsolePanel::clearLog);
    QAction* openLog = menu.addAction(QStringLiteral("Open log file"));
    openLog->setToolTip(QString::fromStdWString(logFilePath().wstring()));
    connect(openLog, &QAction::triggered, this, &ConsolePanel::openLogFile);
    menu.exec(m_view->viewport()->mapToGlobal(where));
}

void ConsolePanel::setFilter(const ConsoleFilter& filter)
{
    m_filter = filter;
    {
        const QSignalBlocker blocker(m_levelFilter);
        m_levelFilter->setCurrentIndex(m_levelFilter->findData(static_cast<int>(filter.minLevel)));
    }
    {
        const QSignalBlocker blocker(m_search);
        m_search->setText(QString::fromStdString(filter.find));
    }
    refreshCategoryCombo(); // reads the category to select from m_filter, set above
    rebuildView();
}

} // namespace th::app
