#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QTableWidget;

namespace th::app {

class AppContext;

/// Document of the quests: the 82 records of the campaign with the strings
/// their keys name, in the language the combo picks. The records and the
/// tables both come from AppContext, which reads them once for this document
/// and for the string tables. A double click on a quest that carries an
/// OnCompleted script opens that chunk in the script document.
class QuestDocument : public QWidget
{
    Q_OBJECT
public:
    explicit QuestDocument(AppContext& context, QWidget* parent = nullptr);

    /// Shows what is there and starts the read when nothing has read the
    /// quests yet.
    void open();

    /// Types `needle` into the search box, the way the user would. Entry point
    /// of the text behind the --document switch.
    void setSearch(const QString& needle);

private:
    void showQuests();
    void clear();

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QComboBox* m_language = nullptr;
    QLineEdit* m_search = nullptr;
    QTableWidget* m_quests = nullptr;
    QLabel* m_status = nullptr;
};

} // namespace th::app
