#include "script_document.hpp"

#include "app_context.hpp"
#include "lua_highlighter.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <QAbstractItemModel>
#include <QColor>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSplitter>
#include <QTextCursor>
#include <QTextEdit>
#include <QVBoxLayout>

namespace th::app {
namespace {

/// Width of the mentions list; the text takes the rest.
constexpr int kMentionsWidth = 200;

/// UTF-8 of the modules as a QString.
QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

/// Instructions and constants of a function tree, for the status line.
u64 instructionCount(const script::LuaFunction& function)
{
    u64 total = function.code.size();
    for (const script::LuaFunction& child : function.children) {
        total += instructionCount(child);
    }
    return total;
}

u64 constantCount(const script::LuaFunction& function)
{
    u64 total = function.constants.size();
    for (const script::LuaFunction& child : function.children) {
        total += constantCount(child);
    }
    return total;
}

} // namespace

ScriptDocument::ScriptDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No script open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_view = new QComboBox;
    m_view->addItem(QStringLiteral("Decompiled source"));
    m_view->addItem(QStringLiteral("Listing"));
    m_view->addItem(QStringLiteral("Stored source"));
    m_view->setToolTip(QStringLiteral("The source rebuilt from the byte code, the byte code itself, or the source "
                                      "the editor kept beside a record of a map"));

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the text (Enter for the next match)"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Find text in the source, listing or byte code shown below"));

    m_text = new QPlainTextEdit;
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_highlighter = new LuaHighlighter(m_text->document());

    m_mentionsTitle = new QLabel(QStringLiteral("Mentions"));
    m_mentionsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_mentions = new QListWidget;
    m_mentions->setAlternatingRowColors(true);
    m_mentions->setMinimumWidth(kMentionsWidth);
    m_mentions->setToolTip(
        QStringLiteral("String constants of the chunk that name an entity of the open map; a click selects it"));

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));
    m_status->setWordWrap(true);

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(new QLabel(QStringLiteral("View")));
    top->addWidget(m_view);
    top->addWidget(m_search, 1);

    auto* left = new QWidget;
    auto* leftColumn = new QVBoxLayout(left);
    leftColumn->setContentsMargins(0, 0, 0, 0);
    leftColumn->setSpacing(4);
    leftColumn->addLayout(top);
    leftColumn->addWidget(m_text, 1);

    auto* right = new QWidget;
    auto* rightColumn = new QVBoxLayout(right);
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->setSpacing(0);
    rightColumn->addWidget(m_mentionsTitle);
    rightColumn->addWidget(m_mentions, 1);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);

    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    column->addWidget(splitter, 1);
    column->addWidget(m_status);
    m_body = body;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    m_body->setVisible(false);

    connect(&m_context, &AppContext::scriptOpened, this, [this](const QString&) { showScript(); });
    connect(&m_context, &AppContext::scriptClosed, this, &ScriptDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &ScriptDocument::clear);
    connect(&m_context, &AppContext::scriptFailed, this, [this](const QString& message) {
        m_placeholder->setText(message);
        m_placeholder->setVisible(true);
        m_body->setVisible(false);
    });
    // the mentions are read against the map that is open, so they follow it
    connect(&m_context, &AppContext::mapOpened, this, [this](const QString&) { showMentions(); });
    connect(&m_context, &AppContext::mapClosed, this, &ScriptDocument::showMentions);
    connect(m_view, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!m_loading) {
            showText();
        }
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { showMatches(); });
    connect(m_search, &QLineEdit::returnPressed, this, [this]() { jumpToMatch(); });
    connect(m_mentions, &QListWidget::itemClicked, this, &ScriptDocument::openMention);
}

void ScriptDocument::setSearch(const QString& needle)
{
    m_search->setText(needle);
}

void ScriptDocument::openMention(QListWidgetItem* item)
{
    const QVariant id = item != nullptr ? item->data(Qt::UserRole) : QVariant();
    if (id.isValid()) {
        m_context.selectMapEntityById(id.toUInt());
    }
}

void ScriptDocument::setView(const QString& name)
{
    const QString wanted = name.trimmed().toLower();
    int index = -1;
    if (wanted == QLatin1String("source")) {
        index = Source;
    } else if (wanted == QLatin1String("listing")) {
        index = Listing;
    } else if (wanted == QLatin1String("stored")) {
        index = Stored;
    }
    if (index < 0) {
        log::warning("app", "unknown script view: {}", name.toStdString());
        return;
    }
    const QModelIndex row = m_view->model()->index(index, m_view->modelColumn());
    if (!m_view->model()->flags(row).testFlag(Qt::ItemIsEnabled)) {
        log::warning("app", "this chunk has no {} to show", wanted.toStdString());
        return;
    }
    m_view->setCurrentIndex(index);
}

void ScriptDocument::selectMention(const QString& name)
{
    for (int row = 0; row < m_mentions->count(); ++row) {
        QListWidgetItem* item = m_mentions->item(row);
        if (item->data(Qt::UserRole).isValid() && item->text().section(QStringLiteral("  ("), 0, 0) == name) {
            m_mentions->setCurrentItem(item);
            openMention(item);
            return;
        }
    }
    log::warning("app", "this chunk names no entity called {}", name.toStdString());
}

void ScriptDocument::applyState(const SourceState& state)
{
    if (!state.view.empty()) {
        setView(QString::fromStdString(state.view));
    }
    if (state.find) {
        setSearch(QString::fromStdString(*state.find));
    }
    if (!state.mention.empty()) {
        selectMention(QString::fromStdString(state.mention));
    }
    if (state.scroll) {
        m_text->verticalScrollBar()->setValue(*state.scroll);
    }
    if (state.sideScroll) {
        m_text->horizontalScrollBar()->setValue(*state.sideScroll);
    }
}

SourceState ScriptDocument::state() const
{
    SourceState state;
    switch (m_view->currentIndex()) {
    case Listing: state.view = "listing"; break;
    case Stored: state.view = "stored"; break;
    default: state.view = "source"; break;
    }
    state.find = m_search->text().toStdString();
    state.scroll = m_text->verticalScrollBar()->value();
    state.sideScroll = m_text->horizontalScrollBar()->value();
    return state;
}

void ScriptDocument::clear()
{
    m_text->clear();
    m_mentions->clear();
    m_status->clear();
    m_statusHead.clear();
    m_placeholder->setText(QStringLiteral("No script open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

void ScriptDocument::showScript()
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    if (!open) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);

    // a chunk the decompiler refuses has no rebuilt source, and only a record
    // of a map keeps one beside the byte code
    const bool hasSource = open->sourceError.empty();
    const bool hasStored = !open->storedSource.empty();
    m_loading = true;
    setViewEnabled(Source, hasSource);
    setViewEnabled(Stored, hasStored);
    if ((m_view->currentIndex() == Source && !hasSource) || (m_view->currentIndex() == Stored && !hasStored)) {
        m_view->setCurrentIndex(hasSource ? Source : Listing);
    }
    m_loading = false;

    QSet<QString> globals;
    for (const std::string& name : map::chunkNames(open->chunk).globals) {
        globals.insert(asQt(name));
    }
    m_highlighter->setGlobals(globals);

    showText();
    showMentions();
}

void ScriptDocument::setViewEnabled(int index, bool enabled)
{
    // Qt::UserRole - 1 is the role a combo reads an item's enabled state from
    m_view->setItemData(index, enabled ? QVariant() : QVariant(0), Qt::UserRole - 1);
}

void ScriptDocument::showText()
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    if (!open) {
        return;
    }
    // the listing is not Lua, so the colours go off before it is put in
    m_highlighter->setLua(m_view->currentIndex() != Listing);
    switch (m_view->currentIndex()) {
    case Listing: m_text->setPlainText(asQt(open->listing)); break;
    case Stored: m_text->setPlainText(asQt(open->storedSource)); break;
    default: m_text->setPlainText(asQt(open->source)); break;
    }

    const script::LuaFunction& main = open->chunk.main;
    m_statusHead =
        QStringLiteral("%1%2 - %3, %4 bytes, %5 function%6, %7 instructions, %8 constants")
            .arg(asQt(open->name), open->title.empty() ? QString() : QStringLiteral(" (%1)").arg(asQt(open->title)),
                 asQt(file::toUtf8(open->ref.file)))
            .arg(open->chunk.size)
            .arg(main.functionCount())
            .arg(main.functionCount() == 1 ? QString() : QStringLiteral("s"))
            .arg(instructionCount(main))
            .arg(constantCount(main));
    if (!open->sourceError.empty()) {
        m_statusHead += QStringLiteral("; no source: %1").arg(asQt(open->sourceError));
    }
    showMatches();
}

void ScriptDocument::showMentions()
{
    m_mentions->clear();
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    const std::shared_ptr<const map::MapScriptIndex>& index = m_context.mapScripts();
    if (!open) {
        return;
    }
    const auto note = [this](const QString& text) {
        auto* item = new QListWidgetItem(text);
        item->setFlags(Qt::NoItemFlags);
        m_mentions->addItem(item);
    };
    if (!index) {
        m_mentionsTitle->setText(QStringLiteral("Mentions"));
        note(QStringLiteral("no map open"));
        return;
    }
    int named = 0;
    for (const std::string& value : map::chunkNames(open->chunk).strings) {
        const std::vector<u32>* ids = index->entities(value);
        if (ids == nullptr || ids->empty()) {
            continue;
        }
        QString label = asQt(value);
        if (ids->size() > 1) {
            label += QStringLiteral("  (%1 entities)").arg(ids->size());
        }
        auto* item = new QListWidgetItem(label);
        item->setData(Qt::UserRole, ids->front());
        item->setToolTip(QStringLiteral("Entity %1 of the open map").arg(ids->front()));
        m_mentions->addItem(item);
        ++named;
    }
    m_mentionsTitle->setText(QStringLiteral("Mentions (%1)").arg(named));
    if (named == 0) {
        note(QStringLiteral("no entity of the open map"));
    }
}

void ScriptDocument::showMatches()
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

void ScriptDocument::jumpToMatch()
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
