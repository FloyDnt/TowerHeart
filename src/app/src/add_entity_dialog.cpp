#include "add_entity_dialog.hpp"

#include <th/core/strings.hpp>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace th::app {

namespace {

/// What the record of a new entity holds, and which classes are refused.
constexpr const char* kHint =
    "The record takes the fields every entity of the template's class carries. A spawner, a logic entity and a few "
    "rare classes are refused: every one of them carries a field nothing here fills. A point light starts with the "
    "values of its template; most lights of the game hold a radius and a colour of their own, set in the Inspector "
    "after the add.";

/// The family of a template as the second class byte names it; a point light
/// template, class (7,33,70,0), by its own name.
const char* familyName(const map::ObjectTemplate& tpl)
{
    if (!tpl.lightBlock.empty()) {
        return "point light";
    }
    switch (tpl.family()) {
    case map::EntityFamily::Object: return "object";
    case map::EntityFamily::Structure: return "structure";
    case map::EntityFamily::DestructibleProp: return "destructible prop";
    case map::EntityFamily::Item: return "item";
    case map::EntityFamily::LightOrZone: return "light or zone";
    case map::EntityFamily::Spawner: return "spawner";
    case map::EntityFamily::Logic: return "logic";
    }
    return "other";
}

QString positionText(const Vec3& position)
{
    return QStringLiteral("%1, %2, %3")
        .arg(static_cast<double>(position.x), 0, 'g', 9)
        .arg(static_cast<double>(position.y), 0, 'g', 9)
        .arg(static_cast<double>(position.z), 0, 'g', 9);
}

} // namespace

AddEntityDialog::AddEntityDialog(const map::TemplateIndex& templates, const std::vector<std::string>& groups,
                                 const std::string& group, const Vec3& position, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Add entity"));
    setObjectName(QStringLiteral("addEntityDialog"));
    resize(520, 560);
    for (const auto& [id, tpl] : templates.templates()) {
        m_templates.push_back(&tpl);
    }
    std::stable_sort(m_templates.begin(), m_templates.end(),
                     [](const map::ObjectTemplate* a, const map::ObjectTemplate* b) {
                         return str::toLower(a->name) < str::toLower(b->name);
                     });

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the templates by name or global id"));
    m_search->setToolTip(QStringLiteral("Narrows the list to the templates whose name or global id holds the text"));
    m_search->setClearButtonEnabled(true);

    m_list = new QListWidget;
    m_list->setToolTip(QStringLiteral("The templates of the installation; the new entity draws the model of the "
                                      "one picked"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);

    m_group = new QComboBox;
    m_group->setToolTip(QStringLiteral("The group of the map the entity goes into, at the end of its list"));
    for (const std::string& name : groups) {
        m_group->addItem(QString::fromStdString(name));
    }
    const int picked = m_group->findText(QString::fromStdString(group));
    m_group->setCurrentIndex(picked >= 0 ? picked : 0);

    m_position = new QLineEdit(positionText(position));
    m_position->setToolTip(QStringLiteral("Where the entity stands, x, y, z; the field starts with the centre of the "
                                          "view on the ground"));

    m_hint = new QLabel(QString::fromLatin1(kHint));
    m_hint->setWordWrap(true);
    m_hint->setObjectName(QStringLiteral("hint"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Add"));
    buttons->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Put the entity into the map as one edit"));
    buttons->button(QDialogButtonBox::Cancel)->setToolTip(QStringLiteral("Close without adding anything"));

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Group"), m_group);
    form->addRow(QStringLiteral("Position"), m_position);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_search);
    layout->addWidget(m_list, 1);
    layout->addLayout(form);
    layout->addWidget(m_hint);
    layout->addWidget(buttons);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { refilter(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { accept(); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    refilter();
    m_search->setFocus();
}

void AddEntityDialog::refilter()
{
    const QString wanted = m_search->text().trimmed();
    m_list->clear();
    for (const map::ObjectTemplate* tpl : m_templates) {
        const QString name = QString::fromStdString(tpl->name);
        const QString id = QString::number(tpl->id);
        if (!wanted.isEmpty() && !name.contains(wanted, Qt::CaseInsensitive) && !id.contains(wanted)) {
            continue;
        }
        auto* item = new QListWidgetItem(
            QStringLiteral("%1   (%2, id %3)").arg(name, QString::fromLatin1(familyName(*tpl)), id));
        item->setData(Qt::UserRole, static_cast<unsigned>(tpl->id));
        item->setToolTip(
            QStringLiteral("%1\nglobal id %2, class (%3,%4,%5,%6), model %7\n%8")
                .arg(name, id)
                .arg(static_cast<int>(tpl->flag[0]))
                .arg(static_cast<int>(tpl->flag[1]))
                .arg(static_cast<int>(tpl->flag[2]))
                .arg(static_cast<int>(tpl->flag[3]))
                .arg(tpl->modelChunk.empty() ? QStringLiteral("none") : QString::fromStdString(tpl->modelChunk),
                     QString::fromStdWString(tpl->sourceFile.filename().wstring())));
        m_list->addItem(item);
    }
    if (m_list->count() > 0) {
        m_list->setCurrentRow(0);
    }
}

void AddEntityDialog::accept()
{
    const QListWidgetItem* item = m_list->currentItem();
    if (item == nullptr) {
        m_hint->setText(QStringLiteral("Pick a template from the list."));
        return;
    }
    const QStringList parts =
        m_position->text().split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    std::array<float, 3> values{};
    bool valid = parts.size() == 3;
    for (int i = 0; valid && i < 3; ++i) {
        values[static_cast<size_t>(i)] = parts[i].toFloat(&valid);
    }
    if (!valid) {
        m_hint->setText(QStringLiteral("\"%1\" is not three numbers x, y, z.").arg(m_position->text()));
        return;
    }
    Choice choice;
    choice.templateId = item->data(Qt::UserRole).toUInt();
    choice.group = m_group->currentText().toStdString();
    choice.position = Vec3{values[0], values[1], values[2]};
    m_choice = choice;
    QDialog::accept();
}

} // namespace th::app
