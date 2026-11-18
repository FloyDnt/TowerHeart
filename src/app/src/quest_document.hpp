#pragma once

#include "quest_tree.hpp"

#include <th/core/asset.hpp>

#include <QString>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// Document of the quests: the 82 records of the campaign as a tree of
/// domain, sub map and quest. Under a quest stand its texts in the language
/// the combo picks, its properties, and what ties it: the call sites of the
/// quest functions that enable, complete, count and read it, and the calls of
/// its own OnCompleted chunk. The records and the tables come from AppContext,
/// which reads them once for this document and for the string tables; the
/// call sites and the names of the domains are read off the chunks of the
/// installation in a job of this document, and the tree says so while it
/// runs. A double click on a site opens its script at the line of the call,
/// on a row that names another quest that quest.
class QuestDocument : public QWidget
{
    Q_OBJECT
public:
    explicit QuestDocument(AppContext& context, QWidget* parent = nullptr);

    /// Shows what is there and starts the reads when nothing has read the
    /// quests or their links yet.
    void open();

    /// Types `needle` into the search box, the way the user would. Entry point
    /// of the text behind the --document switch.
    void setSearch(const QString& needle);

    /// The --quest switch, "<quest>[,expand=<group>][,open=<group>:<n>]":
    /// goes to the quest and opens it, then runs the steps in order once the
    /// links are read. A group is enabled, completed, counted, read or
    /// completion; `expand` opens it, `open` activates its nth row, from 0,
    /// as a double click does.
    void applySwitch(const QString& steps);

signals:
    /// A row asks for a chunk at a line of its text.
    void scriptRequested(const th::AssetRef& ref, int line);

private:
    /// What the job of the links hands back.
    struct LinkSlot
    {
        lab::QuestLinks links;
        std::vector<std::string> names; // the quests the links were made over
        std::vector<lab::CampaignDomain> domains;
        double seconds = 0.0;
    };

    QWidget* buildBody();
    void connectSignals();
    void showQuests();
    void clear();
    void startLinks();
    void onJobFinished(quint64 id);
    void showStatus(size_t shown);
    void addRows(QTreeWidgetItem* parent, const std::vector<QuestRow>& rows, const QString& path);
    /// What a double click on the row does: the script, the quest, or a line
    /// of the status that says why nothing opens.
    void activate(QTreeWidgetItem* item);
    /// The row of the quest, made current, opened and scrolled to; null when
    /// the tree shows no such quest.
    QTreeWidgetItem* revealQuest(const QString& name);
    /// Runs the steps of applySwitch() that wait, as far as the tree allows.
    void runSteps();
    [[nodiscard]] QTreeWidgetItem* groupOf(QTreeWidgetItem* quest, const QString& group) const;

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QComboBox* m_language = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_status = nullptr;
    /// The links and the domains, once their job has run.
    std::shared_ptr<const LinkSlot> m_links;
    std::shared_ptr<LinkSlot> m_slot;
    quint64 m_job = 0;
    QString m_linkError;
    /// The quest and the steps of applySwitch() still to run.
    QString m_wantedQuest;
    QStringList m_steps;
    /// The tree was shown once: its top rows start open.
    bool m_shown = false;
};

} // namespace th::app
