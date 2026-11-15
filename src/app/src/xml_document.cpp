#include "xml_document.hpp"

#include "app_context.hpp"
#include "xml_block.hpp"
#include "xml_format.hpp"
#include "xml_highlighter.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QColor>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCursor>
#include <QTextEdit>
#include <QVBoxLayout>

namespace th::app {
namespace {

/// UTF-8 of the module as a QString.
QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

} // namespace

XmlDocument::XmlDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No XML block open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_view = new QComboBox;
    m_view->addItem(QStringLiteral("Formatted"));
    m_view->addItem(QStringLiteral("As stored"));
    m_view->setToolTip(QStringLiteral("Indented and syntax highlighted, or the bytes of the block unchanged"));

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the text (Enter for the next match)"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Find text in the block shown below"));

    m_text = new QPlainTextEdit;
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_highlighter = new XmlHighlighter(m_text->document());

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));
    m_status->setWordWrap(true);

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(new QLabel(QStringLiteral("View")));
    top->addWidget(m_view);
    top->addWidget(m_search, 1);

    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    column->addLayout(top);
    column->addWidget(m_text, 1);
    column->addWidget(m_status);
    m_body = body;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    m_body->setVisible(false);

    connect(&m_context, &AppContext::xmlOpened, this, [this](const QString&) { showXml(); });
    connect(&m_context, &AppContext::xmlClosed, this, &XmlDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &XmlDocument::clear);
    connect(&m_context, &AppContext::xmlFailed, this, [this](const QString& message) {
        m_placeholder->setText(message);
        m_placeholder->setVisible(true);
        m_body->setVisible(false);
    });
    connect(m_view, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!m_loading) {
            showText();
        }
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { showMatches(); });
    connect(m_search, &QLineEdit::returnPressed, this, [this]() { jumpToMatch(); });
}

void XmlDocument::setSearch(const QString& needle)
{
    m_search->setText(needle);
}

void XmlDocument::setView(const QString& name)
{
    const QString wanted = name.trimmed().toLower();
    int index = -1;
    if (wanted == QLatin1String("formatted")) {
        index = Formatted;
    } else if (wanted == QLatin1String("stored")) {
        index = Stored;
    }
    if (index < 0) {
        log::warning("app", "unknown xml view: {}", name.toStdString());
        return;
    }
    m_view->setCurrentIndex(index);
}

void XmlDocument::applyState(const SourceState& state)
{
    if (!state.view.empty()) {
        setView(QString::fromStdString(state.view));
    }
    if (state.find) {
        setSearch(QString::fromStdString(*state.find));
    }
    if (state.scroll) {
        m_text->verticalScrollBar()->setValue(*state.scroll);
    }
    if (state.sideScroll) {
        m_text->horizontalScrollBar()->setValue(*state.sideScroll);
    }
}

SourceState XmlDocument::state() const
{
    SourceState state;
    state.view = m_view->currentIndex() == Stored ? "stored" : "formatted";
    state.find = m_search->text().toStdString();
    state.scroll = m_text->verticalScrollBar()->value();
    state.sideScroll = m_text->horizontalScrollBar()->value();
    return state;
}

void XmlDocument::clear()
{
    m_text->clear();
    m_status->clear();
    m_statusHead.clear();
    m_placeholder->setText(QStringLiteral("No XML block open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

void XmlDocument::showXml()
{
    const std::shared_ptr<const AppContext::OpenXml>& open = m_context.xml();
    if (!open) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);
    m_loading = true;
    m_view->setCurrentIndex(Formatted);
    m_loading = false;
    showText();
}

void XmlDocument::showText()
{
    const std::shared_ptr<const AppContext::OpenXml>& open = m_context.xml();
    if (!open) {
        return;
    }
    const XmlBlock& block = open->block;
    bool wellFormed = true;
    if (m_view->currentIndex() == Stored) {
        m_text->setPlainText(asQt(block.text));
    } else if (block.text.empty()) {
        m_text->setPlainText(
            QStringLiteral("<!-- item %1: an empty template, nothing written into it -->\r\n").arg(block.item));
    } else {
        // field 11 counts the trailing NUL along with the text; it is not
        // part of the XML and would otherwise show up as a stray character
        std::string_view text = block.text;
        if (!text.empty() && text.back() == '\0') {
            text.remove_suffix(1);
        }
        const FormattedXml formatted = formatXml(text);
        wellFormed = formatted.wellFormed;
        m_text->setPlainText(asQt(formatted.text));
    }

    m_statusHead = QStringLiteral("%1 item %2%3 - %4 bytes")
                       .arg(QString::fromStdWString(open->ref.file.wstring()))
                       .arg(block.item)
                       .arg(block.path.empty() ? QString() : QStringLiteral(" (%1)").arg(asQt(block.path)))
                       .arg(QString::fromStdString(str::groupDigits(static_cast<u64>(block.declaredSize))));
    if (block.text.empty()) {
        m_statusHead += QStringLiteral("; empty template");
    } else if (!wellFormed) {
        m_statusHead += QStringLiteral("; not well formed XML, shown as stored");
    }
    showMatches();
}

void XmlDocument::showMatches()
{
    const QString needle = m_search->text();
    QList<QTextEdit::ExtraSelection> found;
    if (!needle.isEmpty()) {
        QTextCharFormat format;
        format.setBackground(QColor(0x4f, 0x8c, 0xff, 0x60));
        QTextCursor cursor(m_text->document());
        while (true) {
            cursor = m_text->document()->find(needle, cursor);
            if (cursor.isNull()) {
                break;
            }
            QTextEdit::ExtraSelection selection;
            selection.cursor = cursor;
            selection.format = format;
            found.append(selection);
        }
    }
    m_text->setExtraSelections(found);
    m_status->setText(needle.isEmpty() ? m_statusHead
                                       : QStringLiteral("%1; %2 match%3 of \"%4\"")
                                             .arg(m_statusHead)
                                             .arg(found.size())
                                             .arg(found.size() == 1 ? QString() : QStringLiteral("es"), needle));
}

void XmlDocument::jumpToMatch()
{
    const QString needle = m_search->text();
    if (needle.isEmpty()) {
        return;
    }
    QTextCursor cursor = m_text->document()->find(needle, m_text->textCursor());
    if (cursor.isNull()) {
        cursor = m_text->document()->find(needle, 0); // wrap around
    }
    if (!cursor.isNull()) {
        m_text->setTextCursor(cursor);
        m_text->centerCursor();
    }
}

} // namespace th::app
