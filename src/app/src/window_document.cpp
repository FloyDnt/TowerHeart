#include "window_document.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/text/localisation.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringList>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <utility>

namespace th::app {

namespace {

/// The family of a font file of the game, added to the application once.
QString familyOf(const std::filesystem::path& path)
{
    static std::map<std::filesystem::path, QString> added;
    if (const auto known = added.find(path); known != added.end()) {
        return known->second;
    }
    const int id = QFontDatabase::addApplicationFont(QString::fromStdWString(path.wstring()));
    const QStringList families = id >= 0 ? QFontDatabase::applicationFontFamilies(id) : QStringList();
    const QString family = families.isEmpty() ? QString() : families.front();
    added.emplace(path, family);
    return family;
}

QTreeWidgetItem* fieldItem(const FieldRow& row)
{
    auto* item =
        new QTreeWidgetItem({QString::fromStdString(row.path + "  " + row.name), QString::fromStdString(row.standing),
                             QString::fromStdString(row.value), QString::fromStdString(row.note)});
    item->setToolTip(2, QString::fromStdString(row.value));
    item->setToolTip(3, QString::fromStdString(row.note));
    for (const FieldRow& entry : row.entries) {
        item->addChild(fieldItem(entry));
    }
    return item;
}

} // namespace

WindowDocument::WindowDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_title = new QLabel;
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_language = new QComboBox;
    m_language->setObjectName(QStringLiteral("windowLanguage"));
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        m_language->addItem(
            QString::fromLatin1(text::languageName(static_cast<text::Language>(i)).data(),
                                static_cast<int>(text::languageName(static_cast<text::Language>(i)).size())));
    }
    m_hidden = new QCheckBox(tr("Hidden controls"));
    m_hidden->setObjectName(QStringLiteral("windowHidden"));
    m_hidden->setToolTip(tr("Draw the controls whose record does not mark them visible (field 27), faded"));
    m_fit = new QPushButton(tr("Fit"));
    m_backdrop = new QPushButton(tr("Backdrop..."));
    m_backdrop->setObjectName(QStringLiteral("windowBackdrop"));
    m_backdrop->setToolTip(tr("Lay a picture file, a frame of the game, behind the window over the design space"));
    m_noBackdrop = new QPushButton(tr("No backdrop"));
    m_noBackdrop->setObjectName(QStringLiteral("windowNoBackdrop"));
    m_noBackdrop->setEnabled(false);
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_title, 1);
    bar->addWidget(new QLabel(tr("Language")));
    bar->addWidget(m_language);
    bar->addWidget(m_hidden);
    bar->addWidget(m_backdrop);
    bar->addWidget(m_noBackdrop);
    bar->addWidget(m_fit);

    m_notes = new QLabel;
    m_notes->setWordWrap(true);
    m_notes->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_canvas = new WindowCanvas;
    QWidget* side = buildSide();
    auto* split = new QSplitter(Qt::Horizontal);
    split->addWidget(m_canvas);
    split->addWidget(side);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);

    m_editNote = new QLabel;
    m_editNote->setObjectName(QStringLiteral("windowEditNote"));
    m_editNote->setWordWrap(true);
    m_editNote->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // two lines kept for it, so a note does not move the canvas under the pointer
    m_editNote->setFixedHeight(m_editNote->fontMetrics().lineSpacing() * 2 + 4);
    m_editNote->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(m_notes);
    layout->addWidget(split, 1);
    layout->addWidget(m_editNote);
    connectParts();
    connectEdits();
}

QWidget* WindowDocument::buildSide()
{
    m_tree = new QTreeWidget;
    m_tree->setObjectName(QStringLiteral("windowControls"));
    m_tree->setHeaderLabels({tr("Control"), tr("Class"), tr("Place in the game")});
    m_walk = new QLabel;
    m_walk->setWordWrap(true);
    m_walk->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_fields = new QTreeWidget;
    m_fields->setObjectName(QStringLiteral("windowFields"));
    m_fields->setHeaderLabels({tr("Field"), tr("Standing"), tr("Value"), tr("The game")});
    m_fields->setToolTip(tr("Double click a value to edit it: a number, a picture, a text"));

    auto* inspector = new QWidget;
    auto* inspectorLayout = new QVBoxLayout(inspector);
    inspectorLayout->setContentsMargins(0, 0, 0, 0);
    inspectorLayout->addWidget(m_walk);
    inspectorLayout->addWidget(m_fields, 1);
    m_sideTabs = new QTabWidget;
    m_sideTabs->setObjectName(QStringLiteral("windowSideTabs"));
    m_sideTabs->addTab(inspector, tr("Fields"));
    m_sideTabs->addTab(buildPicturesTab(), tr("Pictures"));
    m_sideTabs->addTab(buildKeysTab(), tr("Text keys"));
    auto* side = new QSplitter(Qt::Vertical);
    side->addWidget(m_tree);
    side->addWidget(m_sideTabs);
    side->setMinimumWidth(460);
    return side;
}

void WindowDocument::connectParts()
{
    connect(&m_context, &AppContext::windowOpened, this, &WindowDocument::showWindow);
    connect(&m_context, &AppContext::windowReread, this, &WindowDocument::rereadWindow);
    connect(&m_context, &AppContext::textOpened, this, &WindowDocument::refreshTexts);
    connect(&m_context, &AppContext::textEdited, this, &WindowDocument::refreshTexts);
    connect(m_language, &QComboBox::currentIndexChanged, this, [this]() {
        refreshTexts();
        showFields();
    });
    connect(m_hidden, &QCheckBox::toggled, m_canvas, &WindowCanvas::setHiddenShown);
    connect(m_fit, &QPushButton::clicked, m_canvas, &WindowCanvas::fit);
    connect(m_backdrop, &QPushButton::clicked, this, &WindowDocument::pickBackdrop);
    connect(m_noBackdrop, &QPushButton::clicked, this, [this]() { setBackdrop({}); });
    connect(m_canvas, &WindowCanvas::controlClicked, this,
            [this](int index) { select(index < 0 ? std::nullopt : std::optional<size_t>(index)); });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr) {
            select(static_cast<size_t>(item->data(0, Qt::UserRole).toULongLong()));
        }
    });
}

void WindowDocument::applySwitch(const QString& settings)
{
    const ReadState<WindowState> read = readWindowSwitch(settings.toStdString());
    for (const std::string& problem : read.problems) {
        log::warning("app", "{}", problem);
    }
    wantView(read.state);
}

WindowState WindowDocument::viewState() const
{
    WindowState state;
    if (m_window && m_selected && *m_selected < m_window->controls.size()) {
        state.select = m_window->controls[*m_selected].control->walk;
    }
    state.language = m_language->currentIndex();
    state.hidden = m_hidden->isChecked();
    if (!m_backdropPath.isEmpty()) {
        state.backdrop = m_backdropPath.toStdString();
    }
    if (!m_canvas->fitted()) {
        state.zoom = m_canvas->zoom();
        state.origin = std::array<double, 2>{m_canvas->origin().x(), m_canvas->origin().y()};
    }
    return state;
}

void WindowDocument::showWindow()
{
    m_window = m_context.window();
    m_selected.reset();
    if (!m_window) {
        return;
    }
    if (!m_context.textData()) {
        m_context.openText(); // the texts follow when the tables are read
    }
    showNotes();
    m_canvas->setWindow(m_window, textsOf(), fontFamilies());
    m_canvas->setEditable(m_window->readByGame);
    m_choices = pictureChoices(*m_window);
    m_editNote->setText(m_window->readByGame ? QString()
                                             : tr("The game reads the copy of %1: this copy takes no edit.")
                                                   .arg(QString::fromStdString(m_window->otherPack)));
    buildTree();
    applyWanted();
    showFields();
    fillPictures();
    runSteps();
}

void WindowDocument::applyWanted()
{
    const std::optional<WindowState> wanted = std::exchange(m_wanted, std::nullopt);
    if (!wanted) {
        return;
    }
    if (wanted->language) {
        m_language->setCurrentIndex(*wanted->language);
    }
    if (wanted->hidden) {
        m_hidden->setChecked(*wanted->hidden);
    }
    if (wanted->backdrop) {
        setBackdrop(QString::fromStdString(*wanted->backdrop));
    }
    if (wanted->zoom) {
        const std::array<double, 2> origin = wanted->origin.value_or(std::array<double, 2>{0.0, 0.0});
        m_canvas->setView(*wanted->zoom, QPointF(origin[0], origin[1]));
    }
    if (wanted->select) {
        const std::optional<size_t> found = controlNamed(*wanted->select);
        if (!found) {
            log::warning("app", "no control of {} is {}", m_window->layout.name, *wanted->select);
        }
        select(found);
    }
    m_steps = wanted->steps;
    m_stepLanding = false;
}

std::optional<size_t> WindowDocument::controlNamed(const std::string& wanted) const
{
    for (size_t i = 0; i < m_window->controls.size(); ++i) {
        const ui::Control& control = *m_window->controls[i].control;
        if (control.walk == wanted || ui::layoutWalk(m_window->layout, control) == wanted) {
            return i;
        }
    }
    for (size_t i = 0; i < m_window->controls.size(); ++i) {
        if (m_window->controls[i].control->name == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

void WindowDocument::buildTree()
{
    const QSignalBlocker block(m_tree);
    m_tree->clear();
    m_items.clear();
    for (size_t i = 0; i < m_window->controls.size(); ++i) {
        const ViewControl& view = m_window->controls[i];
        const ui::Control& control = *view.control;
        const QString place = QStringLiteral("%1,%2 %3x%4")
                                  .arg(view.across.start)
                                  .arg(view.down.start)
                                  .arg(view.across.size)
                                  .arg(view.down.size);
        auto* item = new QTreeWidgetItem(
            {QString::fromStdString(control.name), QString::fromLatin1(ui::controlKindName(control.kind)), place});
        item->setData(0, Qt::UserRole, static_cast<qulonglong>(i));
        if (!view.ownVisible || view.consoleOnly) {
            item->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
            item->setToolTip(0, view.consoleOnly ? tr("Field 154 keeps this control to the console")
                                                 : tr("The record does not mark this control visible (field 27)"));
        }
        if (view.parent == ViewControl::kNoParent) {
            m_tree->addTopLevelItem(item);
        } else {
            m_items[view.parent]->addChild(item);
        }
        m_items.push_back(item);
    }
    m_tree->expandAll();
    for (int column = 0; column < m_tree->columnCount(); ++column) {
        m_tree->resizeColumnToContents(column);
    }
}

void WindowDocument::select(std::optional<size_t> index)
{
    if (!m_window || (index && *index >= m_window->controls.size())) {
        return;
    }
    m_selected = index;
    m_canvas->setSelected(index);
    {
        const QSignalBlocker block(m_tree);
        m_tree->setCurrentItem(index ? m_items[*index] : nullptr);
    }
    if (index) {
        m_tree->scrollToItem(m_items[*index]);
    }
    showFields();
}

void WindowDocument::showFields()
{
    const QSignalBlocker block(m_fields);
    m_fields->clear();
    if (!m_window || !m_selected) {
        m_walk->setText(m_window ? QString::fromStdString("walk " + m_window->layout.walk) : QString());
        return;
    }
    const ViewControl& view = m_window->controls[*m_selected];
    const ui::Control& control = *view.control;
    m_walk->setText(
        QStringLiteral("walk %1\nin the game at %2,%3 %4x%5 of its parent; its pixel fields say %6,%7 %8x%9")
            .arg(QString::fromStdString(ui::layoutWalk(m_window->layout, control)))
            .arg(view.across.start)
            .arg(view.down.start)
            .arg(view.across.size)
            .arg(view.down.size)
            .arg(control.left)
            .arg(control.top)
            .arg(control.width)
            .arg(control.height));
    const std::vector<FieldRow> rows = fieldRows(*m_window, control, lookup());
    for (size_t i = 0; i < rows.size(); ++i) {
        QTreeWidgetItem* item = fieldItem(rows[i]);
        // the field a double click edits, by its id
        item->setData(0, Qt::UserRole, static_cast<uint>(control.fields[i].id));
        m_fields->addTopLevelItem(item);
    }
    m_fields->expandAll();
    m_fields->resizeColumnToContents(0);
    m_fields->resizeColumnToContents(1);
    showPictureFields();
}

void WindowDocument::showNotes()
{
    m_title->setText(QStringLiteral("<b>%1</b> of %2, %3 controls")
                         .arg(QString::fromStdString(m_window->layout.name), QString::fromStdString(m_window->packName))
                         .arg(m_window->layout.controlCount()));
    QStringList notes;
    for (const std::string& note : windowNotes(*m_window)) {
        notes << QString::fromStdString(note);
    }
    m_notes->setText(notes.join(QStringLiteral("\n")));
}

void WindowDocument::pickBackdrop()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("A picture behind the window"), m_backdropPath,
                                                      tr("Pictures (*.png *.jpg *.jpeg *.bmp *.tga)"));
    if (!path.isEmpty()) {
        setBackdrop(path);
    }
}

void WindowDocument::setBackdrop(const QString& path)
{
    QImage image;
    if (!path.isEmpty() && !image.load(path)) {
        m_editNote->setText(tr("The backdrop %1 does not open as a picture").arg(path));
        log::warning("window", "the backdrop {} does not open as a picture", path.toStdString());
        return;
    }
    m_backdropPath = path;
    m_canvas->setBackdrop(image);
    m_noBackdrop->setEnabled(!path.isEmpty());
    m_backdrop->setToolTip(path.isEmpty() ? tr("Lay a picture file, a frame of the game, behind the window")
                                          : tr("Behind the window: %1").arg(path));
}

StringLookup WindowDocument::lookup() const
{
    const std::shared_ptr<const AppContext::TextData> text = m_context.textData();
    const auto language = static_cast<text::Language>(m_language->currentIndex());
    return [text, language](std::string_view key) -> const std::string* {
        const text::StringRow* row = text ? text->strings.find(key) : nullptr;
        return row != nullptr ? &row->in(language) : nullptr;
    };
}

std::vector<QString> WindowDocument::textsOf() const
{
    std::vector<QString> out;
    if (!m_window) {
        return out;
    }
    const StringLookup find = lookup();
    out.reserve(m_window->controls.size());
    for (const ViewControl& view : m_window->controls) {
        out.push_back(QString::fromStdString(shownText(*view.control, find).text));
    }
    return out;
}

void WindowDocument::refreshTexts()
{
    if (m_window) {
        m_canvas->setTexts(textsOf());
    }
}

std::map<std::string, QString> WindowDocument::fontFamilies() const
{
    std::map<std::string, QString> out;
    for (const auto& [stem, path] : m_window->fonts) {
        const QString family = familyOf(path);
        if (!family.isEmpty()) {
            out.emplace(stem, family);
        }
    }
    return out;
}

} // namespace th::app
