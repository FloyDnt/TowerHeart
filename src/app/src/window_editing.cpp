// The window document as an editor: the edits of the canvas, of the field
// list, of the pictures and of the text keys, each one step of the edit
// session of the pack, and the steps of the --window switch.

#include "app_context.hpp"
#include "window_document.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/image/image.hpp>
#include <th/image/loader.hpp>
#include <th/text/localisation.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <charconv>
#include <utility>

namespace th::app {

namespace {

constexpr int kThumb = 64;
constexpr int kKeysShown = 400;

/// "<a>:<b>" as two whole numbers.
std::optional<std::pair<i32, i32>> numberPair(const std::string& text)
{
    const size_t colon = text.find(':');
    if (colon == std::string::npos) {
        return std::nullopt;
    }
    i32 first = 0;
    i32 second = 0;
    const char* end = text.data() + text.size();
    const auto a = std::from_chars(text.data(), text.data() + colon, first);
    const auto b = std::from_chars(text.data() + colon + 1, end, second);
    if (a.ec != std::errc() || b.ec != std::errc() || b.ptr != end || a.ptr != text.data() + colon) {
        return std::nullopt;
    }
    return std::pair{first, second};
}

} // namespace

QWidget* WindowDocument::buildPicturesTab()
{
    m_pictureField = new QComboBox;
    m_pictureField->setObjectName(QStringLiteral("windowPictureField"));
    m_pictureField->setToolTip(tr("The picture field of the selected control a picture goes into, and no other"));
    m_pictureFilter = new QLineEdit;
    m_pictureFilter->setPlaceholderText(tr("Filter the pictures of the interface"));
    m_pictures = new QListWidget;
    m_pictures->setObjectName(QStringLiteral("windowPictures"));
    m_pictures->setViewMode(QListView::IconMode);
    m_pictures->setIconSize(QSize(kThumb, kThumb));
    m_pictures->setGridSize(QSize(kThumb + 72, kThumb + 34));
    m_pictures->setResizeMode(QListView::Adjust);
    // the pieces of one family differ at the end of their names,
    // MainInt_ButStretch2.TIF[0] to [8]: a name too long is cut in the middle
    m_pictures->setWordWrap(false);
    m_pictures->setTextElideMode(Qt::ElideMiddle);
    m_setPicture = new QPushButton(tr("Set picture"));
    m_takeOff = new QPushButton(tr("Take off"));
    m_takeOff->setObjectName(QStringLiteral("windowTakeOff"));
    m_takeOff->setToolTip(tr("Leave the field at the zero byte the game writes where a control has no picture"));
    m_takeOff->setProperty("editTip", m_takeOff->toolTip());
    auto* tab = new QWidget;
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("Field")));
    row->addWidget(m_pictureField, 1);
    row->addWidget(m_setPicture);
    row->addWidget(m_takeOff);
    layout->addLayout(row);
    layout->addWidget(m_pictureFilter);
    layout->addWidget(m_pictures, 1);
    return tab;
}

QWidget* WindowDocument::buildKeysTab()
{
    m_key = new QLineEdit;
    m_key->setObjectName(QStringLiteral("windowKey"));
    m_key->setPlaceholderText(tr("A key TAG@SCENE@ID or a literal; the list below filters by it"));
    m_keys = new QListWidget;
    m_keys->setObjectName(QStringLiteral("windowKeys"));
    m_setKey = new QPushButton(tr("Set text"));
    auto* tab = new QWidget;
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->addWidget(m_key, 1);
    row->addWidget(m_setKey);
    layout->addLayout(row);
    layout->addWidget(m_keys, 1);
    return tab;
}

void WindowDocument::connectEdits()
{
    connect(m_canvas, &WindowCanvas::controlMoved, this, &WindowDocument::moveControl);
    connect(m_canvas, &WindowCanvas::controlSized, this, [this](int index, int left, int top, int width, int height) {
        sizeControl(index, DesignRect{left, top, width, height});
    });
    connect(m_fields, &QTreeWidget::itemDoubleClicked, this, &WindowDocument::fieldActivated);
    connect(m_fields, &QTreeWidget::itemChanged, this, &WindowDocument::fieldChanged);
    connect(m_pictureFilter, &QLineEdit::textChanged, this, &WindowDocument::fillPictures);
    connect(m_pictures, &QListWidget::itemDoubleClicked, this, &WindowDocument::setPicture);
    connect(m_setPicture, &QPushButton::clicked, this, &WindowDocument::setPicture);
    connect(m_takeOff, &QPushButton::clicked, this, &WindowDocument::takePictureOff);
    connect(m_key, &QLineEdit::textEdited, this, &WindowDocument::fillKeys);
    connect(m_key, &QLineEdit::returnPressed, this, &WindowDocument::setKey);
    connect(m_setKey, &QPushButton::clicked, this, &WindowDocument::setKey);
    connect(m_keys, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { m_key->setText(item->data(Qt::UserRole).toString()); });
    connect(m_keys, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        m_key->setText(item->data(Qt::UserRole).toString());
        setKey();
    });
    connect(m_sideTabs, &QTabWidget::currentChanged, this, [this](int tab) {
        if (tab == 1) {
            fillPictures();
        } else if (tab == 2) {
            fillKeys();
        }
    });
    // an edit of the window taken back or applied again: the line under the
    // canvas says so, not the edit made last
    const auto history = [this](const QString& file, const QString& label, const QString& what) {
        if (m_window && file.toStdString() == m_context.editKey(m_window->packPath)) {
            m_editNote->setText(what.arg(label));
        }
    };
    connect(&m_context, &AppContext::editUndone, this,
            [history](const QString& file, const QString& label) { history(file, label, tr("Undone: %1")); });
    connect(&m_context, &AppContext::editRedone, this,
            [history](const QString& file, const QString& label) { history(file, label, tr("Redone: %1")); });
    // a step the session refused lands nowhere: the steps of the switch go on
    connect(&m_context, &AppContext::editFailed, this, [this](const QString& file, const QString& message) {
        if (!m_window || file.toStdString() != m_context.editKey(m_window->packPath)) {
            return;
        }
        m_editNote->setText(tr("Refused by the session: %1").arg(message));
        if (m_stepLanding) {
            m_stepLanding = false;
            QMetaObject::invokeMethod(this, [this]() { runSteps(); }, Qt::QueuedConnection);
        }
    });
}

void WindowDocument::setHistoryChecks(HistoryCheck canUndo, HistoryCheck canRedo)
{
    m_canUndo = std::move(canUndo);
    m_canRedo = std::move(canRedo);
}

void WindowDocument::rereadWindow()
{
    const std::shared_ptr<const OpenWindow> fresh = m_context.window();
    if (!fresh || !m_window) {
        showWindow();
        return;
    }
    // the control selected by its walk, the zoom and the scroll as they were
    const std::string selected = m_selected ? m_window->controls[*m_selected].control->walk : std::string();
    m_window = fresh;
    m_selected.reset();
    m_canvas->replaceWindow(m_window, textsOf());
    enableEdits();
    m_choices = pictureChoices(*m_window);
    showNotes();
    buildTree();
    select(selected.empty() ? std::nullopt : controlNamed(selected));
    m_stepLanding = false;
    runSteps();
}

void WindowDocument::enableEdits()
{
    const bool editable = m_window && m_window->readByGame;
    m_canvas->setEditable(editable);
    const QString why =
        editable ? QString() : tr("The game reads the other copy of this window: this one takes no edit");
    for (QPushButton* button : {m_setPicture, m_takeOff, m_setKey}) {
        button->setEnabled(editable);
        button->setToolTip(editable ? button->property("editTip").toString() : why);
    }
}

void WindowDocument::moveControl(int index, int dx, int dy)
{
    if (!m_window || index < 0 || static_cast<size_t>(index) >= m_window->controls.size()) {
        return;
    }
    const ViewControl& view = m_window->controls[static_cast<size_t>(index)];
    send(placeRequest(*m_window, static_cast<size_t>(index), ui::Span{view.across.start + dx, view.across.size},
                      ui::Span{view.down.start + dy, view.down.size}));
}

void WindowDocument::sizeControl(int index, const DesignRect& rect)
{
    if (!m_window || index < 0 || static_cast<size_t>(index) >= m_window->controls.size()) {
        return;
    }
    const ViewControl& view = m_window->controls[static_cast<size_t>(index)];
    send(placeRequest(*m_window, static_cast<size_t>(index),
                      ui::Span{view.across.start + rect.left - view.rect.left, rect.width},
                      ui::Span{view.down.start + rect.top - view.rect.top, rect.height}));
}

bool WindowDocument::send(const Result<WindowEdit>& edit)
{
    if (!edit) {
        m_editNote->setText(tr("Refused: %1").arg(QString::fromStdString(edit.error().message)));
        log::info("window", "refused: {}", edit.error().message);
        return false;
    }
    const std::string note = edit->note.empty() ? edit->label : edit->label + ": " + edit->note;
    m_editNote->setText(QString::fromStdString(note));
    log::info("window", "edit {} ({} fields)", note, edit->requests.size());
    m_context.applyEditBatch(m_window->packPath, edit->label, edit->requests);
    return true;
}

void WindowDocument::fieldActivated(QTreeWidgetItem* item, int column)
{
    if (!m_window || !m_selected || item == nullptr || item->parent() != nullptr || !m_window->readByGame) {
        return;
    }
    const ui::Control& control = *m_window->controls[*m_selected].control;
    const u32 id = item->data(0, Qt::UserRole).toUInt();
    const ui::Field* field = control.field(id);
    if (field == nullptr) {
        return;
    }
    const ui::ReferenceKind kind = ui::referenceKind(control.kind, id);
    if (kind == ui::ReferenceKind::Picture) {
        m_pictureField->setCurrentIndex(std::max(0, m_pictureField->findData(id)));
        m_sideTabs->setCurrentIndex(1);
        return;
    }
    if (field->kind == ui::Field::Kind::Number || field->kind == ui::Field::Kind::Byte) {
        if (column == 2) {
            m_filling = true;
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            m_filling = false;
            m_fields->editItem(item, 2);
        }
        return;
    }
    if (field->kind != ui::Field::Kind::Reference) {
        return;
    }
    if (kind == ui::ReferenceKind::Text) {
        m_key->setText(QString::fromStdString(field->reference.chunk));
        m_sideTabs->setCurrentIndex(2);
    }
}

void WindowDocument::fieldChanged(QTreeWidgetItem* item, int column)
{
    if (m_filling || column != 2 || item == nullptr || item->parent() != nullptr || !m_window || !m_selected) {
        return;
    }
    const u32 id = item->data(0, Qt::UserRole).toUInt();
    if (!send(fieldRequest(*m_window, *m_selected, id, item->text(2).trimmed().toStdString()))) {
        showFields(); // the value as the record holds it
    }
}

void WindowDocument::showPictureFields()
{
    const QSignalBlocker block(m_pictureField);
    const QVariant before = m_pictureField->currentData();
    m_pictureField->clear();
    if (!m_window || !m_selected) {
        return;
    }
    const ui::Control& control = *m_window->controls[*m_selected].control;
    // every picture field the control carries, a picture or the zero byte,
    // with what the game makes of it
    for (const ui::Field& field : control.fields) {
        const bool none = field.kind == ui::Field::Kind::Byte && field.byte == 0;
        if ((field.kind != ui::Field::Kind::Reference && !none) ||
            ui::pictureStanding(control.kind, field.id) == ui::PictureStanding::None) {
            continue;
        }
        const std::string held =
            none ? std::string("(none)") : (field.reference.hasName ? field.reference.name : field.reference.chunk);
        const QString label = QStringLiteral("%1  %2  - %3")
                                  .arg(field.id)
                                  .arg(QString::fromStdString(held))
                                  .arg(QString::fromStdString(ui::pictureDrawnText(control, field.id)));
        m_pictureField->addItem(label, static_cast<uint>(field.id));
        m_pictureField->setItemData(m_pictureField->count() - 1, label, Qt::ToolTipRole);
    }
    m_pictureField->setCurrentIndex(std::max(0, m_pictureField->findData(before)));
}

QIcon WindowDocument::thumbnail(const PictureChoice& choice)
{
    const std::string key = choice.pack + "|" + choice.chunk;
    if (const auto known = m_thumbs.find(key); known != m_thumbs.end()) {
        return known->second;
    }
    QIcon icon;
    for (const std::shared_ptr<const container::Pack>& pack : m_window->packs) {
        const container::AssetRecord* record =
            file::toUtf8(pack->path().filename()) == choice.pack ? pack->findRecord(choice.chunk) : nullptr;
        if (record == nullptr) {
            continue;
        }
        Result<image::Image> picture = image::loadTexture(*record, pack->bytes());
        Result<Bytes> rgba =
            picture && !picture->levels.empty() ? image::toRgba8(*picture, 0) : Result<Bytes>(Error(""));
        if (rgba) {
            const QImage wrapped(rgba->data(), static_cast<int>(picture->width), static_cast<int>(picture->height),
                                 static_cast<int>(picture->width) * 4, QImage::Format_RGBA8888);
            icon = QIcon(
                QPixmap::fromImage(wrapped.scaled(kThumb, kThumb, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        }
        break;
    }
    m_thumbs.emplace(key, icon);
    return icon;
}

void WindowDocument::fillPictures()
{
    if (!m_window || m_sideTabs->currentIndex() != 1) {
        return;
    }
    const QString filter = m_pictureFilter->text().trimmed();
    m_pictures->clear();
    for (const PictureChoice& choice : m_choices) {
        const QString name = QString::fromStdString(choice.name);
        if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive) &&
            !QString::fromStdString(choice.chunk).contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        auto* item = new QListWidgetItem(thumbnail(choice), name);
        item->setData(Qt::UserRole, QString::fromStdString(choice.chunk));
        item->setToolTip(QString::fromStdString(choice.pack + "|" + choice.chunk + " " + choice.name));
        m_pictures->addItem(item);
    }
}

void WindowDocument::setPicture()
{
    const QListWidgetItem* item = m_pictures->currentItem();
    if (!m_window || !m_selected || item == nullptr || m_pictureField->currentIndex() < 0) {
        m_editNote->setText(tr("Select a control, a field and a picture"));
        return;
    }
    send(pictureRequest(*m_window, *m_selected, m_pictureField->currentData().toUInt(),
                        item->data(Qt::UserRole).toString().toStdString()));
}

void WindowDocument::takePictureOff()
{
    if (!m_window || !m_selected || m_pictureField->currentIndex() < 0) {
        m_editNote->setText(tr("Select a control and a picture field"));
        return;
    }
    send(pictureRequest(*m_window, *m_selected, m_pictureField->currentData().toUInt(), {}));
}

void WindowDocument::fillKeys()
{
    const std::shared_ptr<const AppContext::TextData> text = m_context.textData();
    if (!text || m_sideTabs->currentIndex() != 2) {
        return;
    }
    const QString filter = m_key->text().trimmed();
    const auto language = static_cast<text::Language>(m_language->currentIndex());
    m_keys->clear();
    for (const text::StringTable& table : text->strings.tables()) {
        for (const text::StringRow& row : table.lines) {
            const QString key = QString::fromStdString(table.tag + "@" + row.scene + "@" + row.id);
            const QString line = QString::fromStdString(row.in(language));
            if (!filter.isEmpty() && !key.contains(filter, Qt::CaseInsensitive) &&
                !line.contains(filter, Qt::CaseInsensitive)) {
                continue;
            }
            auto* item = new QListWidgetItem(key + QStringLiteral("  ") + line.left(80));
            item->setData(Qt::UserRole, key);
            m_keys->addItem(item);
            if (m_keys->count() >= kKeysShown) {
                return;
            }
        }
    }
}

void WindowDocument::setKey()
{
    if (!m_window || !m_selected) {
        m_editNote->setText(tr("Select a label or a button"));
        return;
    }
    send(textRequest(*m_window, *m_selected, m_key->text().trimmed().toStdString(), lookup()));
}

void WindowDocument::runSteps()
{
    if (m_stepLanding || !m_window) {
        return;
    }
    while (!m_steps.empty()) {
        const WindowState::Step step = m_steps.front();
        m_steps.erase(m_steps.begin());
        if (runStep(step)) {
            m_stepLanding = true; // the steps behind it follow the window it leaves
            return;
        }
    }
}

bool WindowDocument::runStep(const WindowState::Step& step)
{
    if (step.name == "select") {
        select(controlNamed(step.value));
        return false;
    }
    if (step.name == "undo" || step.name == "redo") {
        const HistoryCheck& possible = step.name == "undo" ? m_canUndo : m_canRedo;
        if (!possible || !possible()) {
            log::warning("window", "--window {}: the Edit menu has nothing for it", step.name);
            return false;
        }
        if (step.name == "undo") {
            emit undoRequested();
        } else {
            emit redoRequested();
        }
        return true;
    }
    if (step.name == "save") {
        emit saveRequested(QString::fromStdString(step.value));
        return false;
    }
    if (!m_selected) {
        log::warning("window", "--window {}={}: no control is selected", step.name, step.value);
        return false;
    }
    return runEditStep(step);
}

bool WindowDocument::runEditStep(const WindowState::Step& step)
{
    const ViewControl& view = m_window->controls[*m_selected];
    const std::optional<std::pair<i32, i32>> pair = numberPair(step.value);
    const size_t colon = step.value.find(':');
    if ((step.name == "move" || step.name == "size") && pair) {
        const bool move = step.name == "move";
        return send(
            placeRequest(*m_window, *m_selected,
                         ui::Span{move ? pair->first : view.across.start, move ? view.across.size : pair->first},
                         ui::Span{move ? pair->second : view.down.start, move ? view.down.size : pair->second}));
    }
    if ((step.name == "picture" || step.name == "field") && colon != std::string::npos) {
        u32 field = 0;
        std::from_chars(step.value.data(), step.value.data() + colon, field);
        const std::string value = step.value.substr(colon + 1);
        return send(step.name == "picture" ? pictureRequest(*m_window, *m_selected, field, value)
                                           : fieldRequest(*m_window, *m_selected, field, value));
    }
    if (step.name == "key") {
        return send(textRequest(*m_window, *m_selected, step.value, lookup()));
    }
    log::warning("window", "--window: the step {}={} is not understood", step.name, step.value);
    return false;
}

} // namespace th::app
