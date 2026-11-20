#include "window_document.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/text/localisation.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringList>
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
    const std::string value = row.note.empty() ? row.value : row.value + "  (" + row.note + ")";
    auto* item = new QTreeWidgetItem({QString::fromStdString(row.path + "  " + row.name),
                                      QString::fromStdString(row.standing), QString::fromStdString(value)});
    item->setToolTip(2, QString::fromStdString(value));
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
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_title, 1);
    bar->addWidget(new QLabel(tr("Language")));
    bar->addWidget(m_language);
    bar->addWidget(m_hidden);
    bar->addWidget(m_fit);

    m_notes = new QLabel;
    m_notes->setWordWrap(true);
    m_notes->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_canvas = new WindowCanvas;
    m_tree = new QTreeWidget;
    m_tree->setObjectName(QStringLiteral("windowControls"));
    m_tree->setHeaderLabels({tr("Control"), tr("Class"), tr("Place in the game")});
    m_walk = new QLabel;
    m_walk->setWordWrap(true);
    m_walk->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_fields = new QTreeWidget;
    m_fields->setObjectName(QStringLiteral("windowFields"));
    m_fields->setHeaderLabels({tr("Field"), tr("Standing"), tr("Value")});

    auto* inspector = new QWidget;
    auto* inspectorLayout = new QVBoxLayout(inspector);
    inspectorLayout->setContentsMargins(0, 0, 0, 0);
    inspectorLayout->addWidget(m_walk);
    inspectorLayout->addWidget(m_fields, 1);
    auto* side = new QSplitter(Qt::Vertical);
    side->addWidget(m_tree);
    side->addWidget(inspector);
    auto* split = new QSplitter(Qt::Horizontal);
    split->addWidget(m_canvas);
    split->addWidget(side);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    side->setMinimumWidth(460);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(m_notes);
    layout->addWidget(split, 1);
    connectParts();
}

void WindowDocument::connectParts()
{
    connect(&m_context, &AppContext::windowOpened, this, &WindowDocument::showWindow);
    connect(&m_context, &AppContext::textOpened, this, &WindowDocument::refreshTexts);
    connect(&m_context, &AppContext::textEdited, this, &WindowDocument::refreshTexts);
    connect(m_language, &QComboBox::currentIndexChanged, this, [this]() {
        refreshTexts();
        showFields();
    });
    connect(m_hidden, &QCheckBox::toggled, m_canvas, &WindowCanvas::setHiddenShown);
    connect(m_fit, &QPushButton::clicked, m_canvas, &WindowCanvas::fit);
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
    m_title->setText(QStringLiteral("<b>%1</b> of %2, %3 controls")
                         .arg(QString::fromStdString(m_window->layout.name), QString::fromStdString(m_window->packName))
                         .arg(m_window->layout.controlCount()));
    QStringList notes;
    for (const std::string& note : windowNotes(*m_window)) {
        notes << QString::fromStdString(note);
    }
    m_notes->setText(notes.join(QStringLiteral("\n")));
    m_canvas->setWindow(m_window, textsOf(), fontFamilies());
    buildTree();
    applyWanted();
    showFields();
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
    const std::shared_ptr<const AppContext::TextData> text = m_context.textData();
    const auto language = static_cast<text::Language>(m_language->currentIndex());
    const StringLookup lookup = [&text, language](std::string_view key) -> const std::string* {
        const text::StringRow* row = text ? text->strings.find(key) : nullptr;
        return row != nullptr ? &row->in(language) : nullptr;
    };
    for (const FieldRow& row : fieldRows(*m_window, control, lookup)) {
        m_fields->addTopLevelItem(fieldItem(row));
    }
    m_fields->expandAll();
    m_fields->resizeColumnToContents(0);
    m_fields->resizeColumnToContents(1);
}

std::vector<QString> WindowDocument::textsOf() const
{
    std::vector<QString> out;
    if (!m_window) {
        return out;
    }
    const std::shared_ptr<const AppContext::TextData> text = m_context.textData();
    const auto language = static_cast<text::Language>(m_language->currentIndex());
    const StringLookup lookup = [&text, language](std::string_view key) -> const std::string* {
        const text::StringRow* row = text ? text->strings.find(key) : nullptr;
        return row != nullptr ? &row->in(language) : nullptr;
    };
    out.reserve(m_window->controls.size());
    for (const ViewControl& view : m_window->controls) {
        out.push_back(QString::fromStdString(shownText(*view.control, lookup).text));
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
