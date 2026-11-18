#include "tables.hpp"

// Quests: the records that hold the keys of the string tables. They live in
// System_Quests.spf, byte for byte the same as the blob of item 70.99 of
// System.psp, so the catalog does not index them.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kQuestFile[] = {
    {"1", "quests", FieldType::Records, "The quest records of the file.", Confidence::Fact, true},
};

constexpr FieldEntry kQuest[] = {
    {"1", "id", FieldType::Int32, "Id of the quest, unique, 8 to 98.", Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name of the quest; the scene part of its string keys.", Confidence::Fact, true},
    {"43", "description", FieldType::Ref,
     "Description: a block holding the string key ...@DESCRIPTION in its field 20, or a zero byte.", Confidence::Fact,
     true},
    {"44", "descriptionDone", FieldType::Ref,
     "Description once the quest is done: the key ...@DONE in field 20; a zero byte on 14 quests.", Confidence::Fact,
     true},
    {"52", "descriptionDoneEvil", FieldType::Ref,
     "Description of the evil ending: the key ...@DONE_EVIL in field 20, on 20 quests; a zero byte on the rest.",
     Confidence::Fact, true},
    {"45", "domain", FieldType::List,
     "Link {20 -> int32} to the domain, 1 to 5: the D<n> the name starts with on all 65 quests that carry it, the "
     "domain items 52 to 56 of item 70 of System.psp; a zero byte on the tower and title quests.",
     Confidence::Fact, true},
    {"45/20", "domainId", FieldType::Int32,
     "The domain, 1 to 5: item 51 + n of item 70 of System.psp, whose name key ends in D<n>.", Confidence::Fact},
    {"46", "subdomain", FieldType::List,
     "Link {20 -> int32} on 13 quests: the place of the sub map in field 42 of the domain, counted from 0, "
     "D1S4_ENDRAID 4 = Spree Dungeon, D3_SUCCUBUS 4 = Red Light Inn; a zero byte on the rest.",
     Confidence::Fact, true},
    {"46/20", "subdomainIndex", FieldType::Int32, "The place of the sub map among the sub maps of the domain, from 0.",
     Confidence::Fact},
    {"47", "scriptOnEnabled", FieldType::List,
     "Script run when the quest is enabled: an empty script on all 82, written in every record like the other "
     "two script fields; the name is the property between Subdomain and Script OnCompleted.",
     Confidence::Hypothesis, true},
    {"48", "scriptOnCompleted", FieldType::List, "Lua chunk run when the quest completes, on 28 quests.",
     Confidence::Fact, true},
    {"48/21", "source", FieldType::Strings, "The Lua source, a line count and one length prefixed line each.",
     Confidence::Fact},
    {"48/22", "size", FieldType::Int32, "Size of the byte code that follows.", Confidence::Fact},
    {"48/23", "bytecode", FieldType::Bytes, "Compiled Lua 5.0 byte code.", Confidence::Fact},
    {"49", "scriptOnCounterChanged", FieldType::List,
     "Script run when the counter of the quest changes: an empty script on all 82, the property after Script "
     "OnCompleted.",
     Confidence::Hypothesis, true},
    {"50", "counterMax", FieldType::Int32,
     "The count the quest waits for: 10 servants, 4 hidden keys, 4 gold carts, 4 minion hives, 6 root nodes, two "
     "spokes twice and two unicorns; absent, that is 0, on the rest.",
     Confidence::Fact},
    {"51", "value51", FieldType::Int32,
     "1 on eleven quests: the sub map quests of Spree, the hives of the greens and the blues, the slugs and the "
     "spokes of the mines, the pillar, the unicorns and the elves of the slave camp. Priority and Type of quest "
     "are the int properties left for it.",
     Confidence::Hypothesis},
    {"54", "showCorruption", FieldType::Bool8,
     "1 on exactly the 20 quests whose completion script activates a corruption title of item 70/84 of "
     "System.psp.",
     Confidence::Fact},
    {"55", "redemption", FieldType::Bool8,
     "1 on exactly the six quests whose completion script has a redeeming branch, the _GOOD title with -2 "
     "corruption points.",
     Confidence::Fact},
};

constexpr ClassSchema kClasses[] = {
    {"questFile", ClassFlag(), false, Scope::Pack, "The list of System_Quests.spf.", kQuestFile},
    {"quest", ClassFlag(92, 0, 70, 0), true, Scope::Pack, "One quest: its counter, its script and its string keys.",
     kQuest, "questFile", "1/*"},
};

} // namespace

std::span<const ClassSchema> text()
{
    return kClasses;
}

} // namespace th::lab::tables
