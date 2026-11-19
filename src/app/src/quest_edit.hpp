#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/quest_links.hpp>
#include <th/text/quests.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// The plain properties of a quest the Quests document edits. Each is one
/// field of the record, reached by a walk from the top of the quest file and
/// set by one request of its edit session. The name of a quest is none of
/// them: the scripts call a quest by its name, so a rename is refused. Free
/// of Qt.
enum class QuestProperty : u8
{
    Description,    // 43/20, the key of the objective
    Done,           // 44/20
    DoneEvil,       // 52/20
    Domain,         // 45/20
    Subdomain,      // 46/20
    CounterMax,     // 50
    ShowCorruption, // 54
    Redemption,     // 55
    Field51,        // 51, a number the executable gives no settled name
};

inline constexpr size_t kQuestPropertyCount = 9;

/// The label the tree gives the property: "Description", "Done", "Done evil",
/// "Domain", "Subdomain", "CounterMax", "ShowCorruption", "Redemption",
/// "Field 51".
[[nodiscard]] std::string_view questPropertyLabel(QuestProperty property);

/// The property a label names, case and spaces aside ("done evil",
/// "DoneEvil", "field51"); none for any other word.
[[nodiscard]] std::optional<QuestProperty> questPropertyLabelled(std::string_view label);

/// The walk of the property of the quest with that id: "1/#27/50",
/// "1/#9/43/20".
[[nodiscard]] std::string questWalk(i32 questId, QuestProperty property);

/// What the record holds, as an edit takes it back: a key or a number; empty
/// for a key, a domain or a sub map the record does not set, "0" for a number
/// or a flag it does not carry.
[[nodiscard]] std::string questValue(const quest::Quest& quest, QuestProperty property);

/// The request that sets the property of the quest to `value`. An empty
/// value, or "none", takes a key, the domain or the sub map out. Refused: a
/// value the record holds already, a number that is none, a flag other than
/// 0 or 1, a domain outside 1 to 5, a sub map given to a quest without a
/// domain and a domain taken from a quest that names a sub map. Where the
/// domains of the campaign are known (`domains`, null when they are not): a
/// sub map past the last of the domain of the quest, and a domain that has
/// no sub map at the place the quest names.
[[nodiscard]] Result<lab::EditRequest> questRequest(const quest::Quest& quest, QuestProperty property,
                                                    std::string_view value,
                                                    const std::vector<lab::CampaignDomain>* domains = nullptr);

/// Why a quest is not renamed: the call sites that name it, which a new
/// name would leave naming no quest. `sites` is none while the links are not
/// read.
[[nodiscard]] std::string renameRefusal(const quest::Quest& quest, std::optional<size_t> sites);

/// What the last edit or refusal of the Quests document said, for its status
/// line. The note of an edit that went to the session stays through the step
/// that lands it; any note leaves with the step after that (an undo, a redo,
/// another edit) and with a search.
class QuestNote
{
public:
    /// An edit went to the session: the note waits for its step.
    void sent(std::string text);
    /// A refusal, or a failure of the session: nothing is on its way.
    void refused(std::string text);
    /// A step of the session landed.
    void stepLanded();
    void clear();
    [[nodiscard]] const std::string& text() const { return m_text; }

private:
    std::string m_text;
    bool m_awaitsStep = false;
};

} // namespace th::app
