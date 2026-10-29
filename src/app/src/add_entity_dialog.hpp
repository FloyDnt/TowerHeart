#pragma once

#include <th/core/types.hpp>
#include <th/map/template_index.hpp>

#include <QDialog>

#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;

namespace th::app {

/// Edit > Add entity...: a template of the installation by its name, the
/// group of the open map the new entity goes into and the position it stands
/// at. The request itself is the context's (AppContext::addMapEntity), so the
/// dialog hands back a choice and nothing else.
class AddEntityDialog : public QDialog
{
    Q_OBJECT
public:
    struct Choice
    {
        u32 templateId = 0;
        std::string group;
        Vec3 position;
    };

    /// `groups` are the groups of the map in their order, `group` the one
    /// picked at first (the group of the selected entity, or BASE), `position`
    /// the one the field starts with (the centre of the view on the ground).
    AddEntityDialog(const map::TemplateIndex& templates, const std::vector<std::string>& groups,
                    const std::string& group, const Vec3& position, QWidget* parent = nullptr);

    /// What was chosen, once exec() came back accepted.
    [[nodiscard]] const std::optional<Choice>& choice() const { return m_choice; }

private:
    /// The rows of the list: every template whose name or global id holds the
    /// text of the search field, in the order of the names.
    void refilter();
    void accept() override;

    std::vector<const map::ObjectTemplate*> m_templates; // sorted by name
    QLineEdit* m_search = nullptr;
    QListWidget* m_list = nullptr;
    QComboBox* m_group = nullptr;
    QLineEdit* m_position = nullptr;
    QLabel* m_hint = nullptr;
    std::optional<Choice> m_choice;
};

} // namespace th::app
