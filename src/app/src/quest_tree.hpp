#pragma once

#include "quest_edit.hpp"

#include <th/lab/quest_links.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th::app {

/// The quests of the campaign the way the Quests document shows them: a tree
/// of domain, sub map and quest, and under a quest its texts, its properties,
/// the call sites that tie it and the calls of its OnCompleted chunk. Free of
/// Qt: the document builds its widgets from the rows this hands out.

/// One row of the tree: three cells and what a double click on it opens.
struct QuestRow
{
    enum class Kind
    {
        Domain,   // a domain of the campaign, or the node of the quests without one
        SubMap,   // a sub map of a domain
        Quest,    // a quest record
        Text,     // one of the three keys of a quest with its string
        Property, // a plain property of a quest
        Script,   // the OnCompleted chunk of a quest
        Group,    // "Enabled by", "Completed by", "Counted by", "Read by", "Its completion sets"
        Site,     // a call site that names the quest
        Other,    // another site of the chunk of a site: a quest the same chunk names
        Call,     // a call of the OnCompleted chunk of the quest
        Note      // a line that says something of the tree itself
    };

    Kind kind = Kind::Note;
    std::string label;
    std::string value;
    std::string detail;
    /// The name of the quest the row is (Quest) or names besides the one it
    /// stands under (Other, a Call of a quest function): a double click goes
    /// to that quest. Empty on every other row.
    std::string quest;
    /// The chunk a double click opens, by its file below the game root and
    /// what opens it there, and the line of the call; an empty selector on a
    /// Site means no script name reaches the chunk.
    std::string scriptFile;
    std::string scriptSelector;
    int line = 0;
    /// A site in the condition of a line of a spawner: the id of the spawner
    /// in the map `scriptFile` names, which a double click selects there; 0 on
    /// every other row.
    u32 entity = 0;
    /// The property the value cell of the row edits, by its label ("Done
    /// evil", "CounterMax"; "Name" for the name, whose edit is refused); empty
    /// on a row that is not edited. `stored` is what the editor starts from,
    /// `choices` what it offers, each a value and the label it shows (none:
    /// the value is typed), `walk` the walk the request of the edit goes by.
    std::string property;
    std::string stored;
    std::vector<std::pair<std::string, std::string>> choices;
    std::string walk;
    std::vector<QuestRow> children;
};

/// What the tree is made from. The domains and the links may be missing: the
/// domains while the system pack is not read (a domain is then "Domain 1"),
/// the links while their job runs (a quest then says they are being read).
struct QuestTreeSource
{
    const std::vector<quest::Quest>* quests = nullptr;
    const text::LocalizationIndex* strings = nullptr;
    text::Language language = text::Language::English;
    const std::vector<lab::CampaignDomain>* domains = nullptr;
    /// The links and the names of the quests they were made over, in the
    /// order of their QuestLinks::quests.
    const lab::QuestLinks* links = nullptr;
    const std::vector<std::string>* linkedNames = nullptr;
    /// Only the quests whose name, keys or strings hold this, case aside;
    /// empty shows them all.
    std::string_view needle;
};

/// The rows of the tree: the domains in id order, each with its quests in
/// file order and its sub maps behind them, then the quests without a domain.
[[nodiscard]] std::vector<QuestRow> questTree(const QuestTreeSource& source);

/// The quest rows of the tree, counted.
[[nodiscard]] size_t questRowCount(const std::vector<QuestRow>& rows);

/// Which rows of the tree stand open, kept apart from the widget that shows
/// them: a row a search drops from the tree comes back as the user left it,
/// not shut. A domain or a sub map (a place) is open until the user shuts it,
/// every other row shut until the user opens it. While a search is on, the
/// places above the quests it shows are open whatever the user did to them
/// before, so a search never hides its hits, and nothing of that is kept.
class QuestOpenRows
{
public:
    /// The user opened or shut the row with that key.
    void note(const std::string& key, bool place, bool open);
    /// Whether the row stands open; `searching` says a search is on.
    [[nodiscard]] bool open(const std::string& key, bool place, bool searching) const;
    void clear();

private:
    std::set<std::string> m_opened; // rows that start shut and were opened
    std::set<std::string> m_shut;   // places that were shut
};

} // namespace th::app
