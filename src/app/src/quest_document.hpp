#pragma once

#include "quest_tree.hpp"

#include <th/core/asset.hpp>

#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QModelIndex;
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
/// runs. A double click on a site opens its script at the line of the call
/// (a site in the condition of a line of a spawner selects that spawner in
/// its map, since no script name reaches a condition), on a row that names
/// another quest that quest.
///
/// The plain properties of a quest are edited in place (double click or F2 on
/// the value, Esc leaves it): the three keys, the domain and the sub map
/// picked from the domains of the campaign, CounterMax, ShowCorruption,
/// Redemption and field 51. An edit is one walk request of the session of
/// System_Quests.spf, taken back and saved as any step; the quests are read
/// again from the session after it and the value is tinted while the session
/// holds the edit. The name is not edited: a rename is refused with the count
/// of the call sites that name the quest.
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

    /// The --quest switch, "<quest>[,<step>]...": goes to the quest and opens
    /// it, then runs the steps in order once the links are read, a step of the
    /// session waiting for the one before it. `expand=<group>` opens a group
    /// (enabled, completed, counted, read, completion), `open=<group>:<n>`
    /// activates its nth row, from 0, as a double click does,
    /// `set=<property>:<value>` edits a property as its cell does,
    /// `rename=<name>` asks for the rename the document refuses, `undo` and
    /// `redo` press the items of the Edit menu, `save=<folder>` writes the mod
    /// folder.
    void applySwitch(const QString& steps);

    /// How the document asks whether the Edit menu has a step to take back
    /// or to apply again: an `undo` or `redo` step of the --quest switch with
    /// nothing behind it is passed over, not waited for.
    using HistoryCheck = std::function<bool()>;
    void setHistoryChecks(HistoryCheck canUndo, HistoryCheck canRedo);

signals:
    /// A row asks for a chunk at a line of its text.
    void scriptRequested(const th::AssetRef& ref, int line);
    /// A site in a condition asks for its spawner: the map by its file below
    /// the game root and the id of the entity in it.
    void entityRequested(const QString& map, quint32 entity);
    /// Steps of the --quest switch that belong to the window.
    void undoRequested();
    void redoRequested();
    void saveRequested(const QString& folder);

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
    /// The cells of a row and what it carries beside them.
    void fillRow(QTreeWidgetItem* item, const QuestRow& row);
    /// What a double click on the row does: the script, the quest, or a line
    /// of the status that says why nothing opens.
    void activate(QTreeWidgetItem* item);
    /// The value an editor left on a property row: a request of the session
    /// of the quest file, or a line of the status that says why none goes.
    /// True when a request went.
    bool commitValue(QTreeWidgetItem* item, const QString& value);
    /// The row of the quest, made current, opened and scrolled to; null when
    /// the tree shows no such quest.
    QTreeWidgetItem* revealQuest(const QString& name);
    /// Runs the steps of applySwitch() that wait, as far as the tree allows.
    void runSteps();
    /// One step on the quest; true when it sent a step to the session, which
    /// the steps behind it wait for.
    bool runStep(QTreeWidgetItem* quest, const QString& step);
    [[nodiscard]] QTreeWidgetItem* groupOf(QTreeWidgetItem* quest, const QString& group) const;
    /// The call sites that name the quest; none while the links are not read.
    [[nodiscard]] std::optional<size_t> sitesNaming(const std::string& name) const;
    [[nodiscard]] QTreeWidgetItem* propertyOf(QTreeWidgetItem* quest, const QString& label) const;
    /// The user opened or shut a row: what the next build keeps.
    void noteRow(QTreeWidgetItem* item, bool open);
    /// The rows of a fresh build opened as the user left them (the places
    /// above the hits of a search open) and the current row found again by
    /// its key, which is handed back; null when the tree no longer holds it.
    QTreeWidgetItem* restoreRows(const QString& current, bool searching);
    /// The rows above `item` opened and the row scrolled into view: the
    /// current row after an edit that may have moved its quest.
    void keepInView(QTreeWidgetItem* item);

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
    /// The quest and the steps of applySwitch() still to run, and whether a
    /// step of the session is on its way.
    QString m_wantedQuest;
    QStringList m_steps;
    bool m_stepLanding = false;
    /// What the last edit of this document said, behind the status line
    /// until the next step or search.
    QuestNote m_note;
    /// The rows the user opened and the places the user shut, by their keys.
    QuestOpenRows m_open;
    /// The tree is being built: its rows open and shut by the document, not
    /// by the user.
    bool m_building = false;
    /// The next build follows a step of the session: the current row is
    /// scrolled into view.
    bool m_followCurrent = false;
    HistoryCheck m_canUndo;
    HistoryCheck m_canRedo;
    /// The quests the tree shows, for the status line.
    size_t m_shownQuests = 0;
};

} // namespace th::app
