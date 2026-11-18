#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit_session.hpp>
#include <th/text/quests.hpp>

#include <optional>
#include <string>
#include <string_view>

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
/// domain and a domain taken from a quest that names a sub map.
[[nodiscard]] Result<lab::EditRequest> questRequest(const quest::Quest& quest, QuestProperty property,
                                                    std::string_view value);

/// Why a quest is not renamed: the call sites that name it, which a new
/// name would leave naming no quest. `sites` is none while the links are not
/// read.
[[nodiscard]] std::string renameRefusal(const quest::Quest& quest, std::optional<size_t> sites);

} // namespace th::app
