#include "script_document.hpp"

#include "app_context.hpp"
#include "lua_highlighter.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>
#include <th/script/compile.hpp>

#include <QAbstractItemModel>
#include <QColor>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTextBlock>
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

/// The head of the status line: the name of the chunk, its file and the
/// counts of its byte code, or for a condition that the file keeps none.
QString statusHead(const AppContext::OpenScript& open)
{
    // a record by its title, a chunk of a map outside its records by its kind
    const std::string& beside = open.kind.empty() ? open.title : open.kind;
    const QString name = asQt(open.name) + (beside.empty() ? QString() : QStringLiteral(" (%1)").arg(asQt(beside)));
    const QString where = asQt(file::toUtf8(open.ref.file));
    if (open.sourceOnly) {
        return QStringLiteral("%1 - %2: the file keeps the source of a condition alone and no byte code; the game "
                              "compiles it%3")
            .arg(name, where,
                 open.storedCompiles ? QStringLiteral(", and it compiles here")
                                     : QStringLiteral(", and here it is no Lua"));
    }
    const script::LuaFunction& main = open.chunk.main;
    QString head = QStringLiteral("%1 - %2, %3 bytes, %4 function%5, %6 instructions, %7 constants")
                       .arg(name, where)
                       .arg(open.chunk.size)
                       .arg(main.functionCount())
                       .arg(main.functionCount() == 1 ? QString() : QStringLiteral("s"))
                       .arg(instructionCount(main))
                       .arg(constantCount(main));
    if (!open.sourceError.empty()) {
        head += QStringLiteral("; no source: %1").arg(asQt(open.sourceError));
    }
    return head;
}

} // namespace

ScriptDocument::ScriptDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No script open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));
    m_status->setWordWrap(true);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(textColumn());
    splitter->addWidget(mentionsColumn());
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
    connectEditor();
}

QWidget* ScriptDocument::textColumn()
{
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

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(new QLabel(QStringLiteral("View")));
    top->addWidget(m_view);
    top->addWidget(m_search, 1);
    addEditButtons(top);

    m_editNote = new QLabel;
    m_editNote->setObjectName(QStringLiteral("hint"));
    m_editNote->setWordWrap(true);
    m_error = new QLabel;
    m_error->setObjectName(QStringLiteral("scriptError"));
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral("color: #e05050; font-weight: bold;"));
    m_error->setVisible(false);

    auto* left = new QWidget;
    auto* leftColumn = new QVBoxLayout(left);
    leftColumn->setContentsMargins(0, 0, 0, 0);
    leftColumn->setSpacing(4);
    leftColumn->addLayout(top);
    leftColumn->addWidget(m_editNote);
    leftColumn->addWidget(m_text, 1);
    leftColumn->addWidget(m_error);
    return left;
}

void ScriptDocument::addEditButtons(QHBoxLayout* bar)
{
    m_edit = new QPushButton(QStringLiteral("Edit"));
    m_edit->setObjectName(QStringLiteral("scriptEdit"));
    m_apply = new QPushButton(QStringLiteral("Apply"));
    m_apply->setObjectName(QStringLiteral("scriptApply"));
    m_apply->setToolTip(QStringLiteral("Compile the text and write the script into the session of the file "
                                       "(Ctrl+Enter)"));
    m_revert = new QPushButton(QStringLiteral("Revert"));
    m_revert->setObjectName(QStringLiteral("scriptRevert"));
    m_revert->setToolTip(QStringLiteral("Drop the text typed and show the script as the file holds it"));
    bar->addWidget(m_edit);
    bar->addWidget(m_apply);
    bar->addWidget(m_revert);
}

QWidget* ScriptDocument::mentionsColumn()
{
    m_mentionsTitle = new QLabel(QStringLiteral("Mentions"));
    m_mentionsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_mentions = new QListWidget;
    m_mentions->setAlternatingRowColors(true);
    m_mentions->setMinimumWidth(kMentionsWidth);
    m_mentions->setToolTip(
        QStringLiteral("String constants of the chunk that name an entity of the open map; a click selects it"));

    auto* right = new QWidget;
    auto* rightColumn = new QVBoxLayout(right);
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->setSpacing(0);
    rightColumn->addWidget(m_mentionsTitle);
    rightColumn->addWidget(m_mentions, 1);
    return right;
}

void ScriptDocument::connectEditor()
{
    // the message of an error is a link: a click puts the cursor on its line
    m_error->setTextFormat(Qt::RichText);
    m_error->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    m_error->setToolTip(QStringLiteral("Click to put the cursor on the line of the error"));
    connect(m_error, &QLabel::linkActivated, this, [this](const QString&) { goToLine(m_errorLine); });
    connect(m_text, &QPlainTextEdit::cursorPositionChanged, this, &ScriptDocument::showCursor);
    connect(m_edit, &QPushButton::clicked, this, [this]() { startEditing(std::nullopt); });
    connect(m_apply, &QPushButton::clicked, this, &ScriptDocument::applyText);
    connect(m_revert, &QPushButton::clicked, this, &ScriptDocument::revertText);
    for (const QKeySequence keys : {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
        auto* shortcut = new QShortcut(keys, m_text);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, &ScriptDocument::applyText);
    }
    connect(&m_context, &AppContext::editApplied, this,
            [this](const QString& file, const QString&) { stepAnswered(file, QString(), true); });
    connect(&m_context, &AppContext::editFailed, this,
            [this](const QString& file, const QString& message) { stepAnswered(file, message, false); });
    syncEditButtons();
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
    if (state.draft) {
        startEditing(QString::fromStdString(*state.draft));
    } else if (!state.edit.empty()) {
        startEditingAsAsked(state.edit);
    }
    if (state.apply) {
        applyText();
    }
    if (state.line) {
        markLine(*state.line);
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
    state.draft = draft();
    return state;
}

std::optional<std::string> ScriptDocument::draft() const
{
    if (!m_editing || m_text->toPlainText() == m_startText) {
        return std::nullopt;
    }
    return m_text->toPlainText().toStdString();
}

void ScriptDocument::clear()
{
    stopEditing();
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
    // the chunk read again under the text typed (a step of its file) leaves
    // the editor as it is; another chunk closes it, its text kept by its tab
    if (m_editing && open->ref.toString() == m_editKey) {
        syncEditButtons();
        return;
    }
    stopEditing();

    // a chunk the decompiler refuses has no rebuilt source, and only a record
    // of a map keeps one beside the byte code; a condition keeps its source
    // alone, with no byte code to list
    const bool hasSource = open->sourceError.empty();
    const bool hasStored = !open->storedSource.empty();
    m_loading = true;
    setViewEnabled(Source, hasSource);
    setViewEnabled(Listing, !open->sourceOnly);
    setViewEnabled(Stored, hasStored);
    if (open->sourceOnly) {
        m_view->setCurrentIndex(Stored);
    } else if ((m_view->currentIndex() == Source && !hasSource) || (m_view->currentIndex() == Stored && !hasStored) ||
               m_view->currentIndex() < 0) {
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
    syncEditButtons();
    // the listing is not Lua, so the colours go off before it is put in
    m_highlighter->setLua(m_view->currentIndex() != Listing);
    switch (m_view->currentIndex()) {
    case Listing: m_text->setPlainText(asQt(open->listing)); break;
    case Stored: m_text->setPlainText(asQt(open->storedSource)); break;
    default: m_text->setPlainText(asQt(open->source)); break;
    }

    m_statusHead = statusHead(*open);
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

ScriptDocument::StartText ScriptDocument::startText() const
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    if (!open) {
        return {};
    }
    const bool stored = !open->storedSource.empty();
    if (open->sourceOnly) {
        return {asQt(open->storedSource),
                QStringLiteral("Editing the condition: the file keeps its source alone, no byte code; Apply compiles "
                               "the text to check it and writes its lines"),
                true};
    }
    if (stored && open->storedCompiles) {
        return {asQt(open->storedSource),
                QStringLiteral("Editing the stored source, which compiles to the byte code "
                               "of the file"),
                true};
    }
    if (open->sourceError.empty()) {
        return {asQt(open->source),
                stored ? QStringLiteral("Editing the decompiled text: the stored source does not compile to the byte "
                                        "code of the file")
                       : QStringLiteral("Editing the decompiled text: the record keeps no source"),
                true};
    }
    if (stored) {
        return {asQt(open->storedSource),
                QStringLiteral("Editing the stored source: the decompiler refuses the byte "
                               "code, and the stored source does not compile to it"),
                true};
    }
    return {};
}

void ScriptDocument::startEditing(const std::optional<QString>& text)
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    const StartText start = startText();
    if (!open || !open->editRefusal.empty() || !start.available) {
        log::warning("app", "this script is not editable");
        return;
    }
    m_editing = true;
    m_editKey = open->ref.toString();
    m_startText = start.text;
    m_view->setEnabled(false);
    m_highlighter->setLua(true);
    m_text->setReadOnly(false);
    m_text->setPlainText(text ? *text : start.text);
    clearError();
    syncEditButtons();
    m_text->setFocus();
    showCursor();
    emit editingStarted();
}

void ScriptDocument::startEditingAsAsked(const std::string& edit)
{
    if (edit == "start") {
        startEditing(std::nullopt);
        return;
    }
    const Result<Bytes> source = file::readAll(file::fromUtf8(std::string_view(edit).substr(1)));
    if (!source) {
        log::warning("app", "the script text does not read: {}", source.error().message);
        return;
    }
    // the byte order mark an editor may write in front is no part of the source
    startEditing(asQt(str::utf8FromFileBytes(str::withoutUtf8ByteOrderMark(asText(*source)))));
}

void ScriptDocument::stopEditing()
{
    m_editing = false;
    m_editKey.clear();
    m_startText.clear();
    m_applyingFile.clear();
    m_text->setReadOnly(true);
    m_view->setEnabled(true);
    clearError();
    syncEditButtons();
    showMatches(); // the status line without the place of the cursor
}

void ScriptDocument::applyText()
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    if (!m_editing || !open || !m_applyingFile.isEmpty()) {
        return;
    }
    const std::string text = m_text->toPlainText().toStdString();
    if (scriptApplyOf(m_startText.toStdString(), text) == ScriptApply::Nothing) {
        // the text the editor started from: nothing to apply, the editor leaves as Revert does
        revertText();
        m_status->setText(
            QStringLiteral("%1; nothing to apply: the text is the one the editor started from").arg(m_status->text()));
        return;
    }
    // the compiler answers here, at once; the session compiles the text again
    const script::Compiled compiled = script::compile(text, open->numerals);
    if (!compiled) {
        showError(compiled.error->line, asQt(compiled.error->message));
        return;
    }
    clearError();
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Script;
    request.script = open->requestName;
    request.value.text = text;
    m_applyingFile = QString::fromStdString(m_context.editKey(open->ref.file));
    m_status->setText(QStringLiteral("Applying the script: %1 bytes of byte code").arg(compiled->size()));
    syncEditButtons();
    m_context.applyEdit(open->ref.file, std::move(request));
}

void ScriptDocument::revertText()
{
    stopEditing();
    showText();
}

void ScriptDocument::stepAnswered(const QString& file, const QString& message, bool applied)
{
    if (m_applyingFile.isEmpty() || file != m_applyingFile) {
        return;
    }
    m_applyingFile.clear();
    if (applied) {
        // the session holds the script now; the chunk is read again from it
        stopEditing();
        return;
    }
    static const QRegularExpression lined(QStringLiteral("^line (\\d+): (.*)$"));
    const QRegularExpressionMatch match = lined.match(message);
    if (match.hasMatch()) {
        showError(match.captured(1).toInt(), match.captured(2));
    } else {
        showError(0, message);
    }
    syncEditButtons();
}

void ScriptDocument::showError(int line, const QString& message)
{
    const QTextBlock block = m_text->document()->findBlockByNumber(line - 1);
    m_errorLine = line > 0 && block.isValid() ? line : 0;
    const QString text = (line > 0 ? QStringLiteral("line %1: %2").arg(line).arg(message) : message).toHtmlEscaped();
    m_error->setText(m_errorLine > 0
                         ? QStringLiteral("<a href=\"line\" style=\"color: #e05050; text-decoration: none;\">"
                                          "%1</a>")
                               .arg(text)
                         : text);
    m_error->setVisible(true);
    if (m_errorLine == 0) {
        return;
    }
    QTextEdit::ExtraSelection mark;
    mark.cursor = QTextCursor(block);
    mark.format.setBackground(QColor(0xe0, 0x50, 0x50, 0x70));
    mark.format.setProperty(QTextFormat::FullWidthSelection, true);
    m_text->setExtraSelections({mark});
    goToLine(m_errorLine);
}

void ScriptDocument::markLine(int line)
{
    const QTextBlock block = m_text->document()->findBlockByNumber(line - 1);
    if (line <= 0 || !block.isValid()) {
        return;
    }
    // the line a call site names, tinted across the text until a search or an error takes the marks
    QTextEdit::ExtraSelection mark;
    mark.cursor = QTextCursor(block);
    mark.format.setBackground(QColor(230, 170, 40, 70));
    mark.format.setProperty(QTextFormat::FullWidthSelection, true);
    m_text->setExtraSelections({mark});
    goToLine(line);
}

void ScriptDocument::goToLine(int line)
{
    const QTextBlock block = m_text->document()->findBlockByNumber(line - 1);
    if (line <= 0 || !block.isValid()) {
        return;
    }
    m_text->setTextCursor(QTextCursor(block));
    m_text->centerCursor();
    m_text->setFocus();
}

void ScriptDocument::showCursor()
{
    if (!m_editing) {
        return;
    }
    const QTextCursor cursor = m_text->textCursor();
    m_status->setText(QStringLiteral("%1; line %2, column %3")
                          .arg(m_statusHead)
                          .arg(cursor.blockNumber() + 1)
                          .arg(cursor.positionInBlock() + 1));
}

void ScriptDocument::clearError()
{
    m_errorLine = 0;
    m_error->clear();
    m_error->setVisible(false);
    m_text->setExtraSelections({});
}

void ScriptDocument::syncEditButtons()
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    const StartText start = startText();
    QString why;
    if (open && !open->editRefusal.empty()) {
        why = asQt(open->editRefusal);
    } else if (open && !start.available) {
        why = QStringLiteral("the decompiler refuses the byte code and the file keeps no source");
    }
    m_edit->setVisible(!m_editing);
    m_edit->setEnabled(open && why.isEmpty());
    m_edit->setToolTip(why.isEmpty() ? QStringLiteral("Edit the source of the script; Apply compiles it into the file")
                                     : QStringLiteral("Not editable: %1").arg(why));
    m_apply->setVisible(m_editing);
    m_apply->setEnabled(m_applyingFile.isEmpty());
    m_revert->setVisible(m_editing);
    m_editNote->setText(m_editing       ? start.note
                        : why.isEmpty() ? QString()
                                        : QStringLiteral("Not editable: %1").arg(why));
    m_editNote->setVisible(!m_editNote->text().isEmpty());
}

} // namespace th::app
