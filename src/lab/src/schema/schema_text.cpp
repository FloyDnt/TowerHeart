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
    {"43", "description", FieldType::List,
     "Description: a block holding the string key ...@DESCRIPTION, or a zero byte.", Confidence::Fact},
    {"44", "descriptionDone", FieldType::List, "Description once the quest is done: the key ...@DONE.",
     Confidence::Fact},
    {"52", "descriptionDoneEvil", FieldType::List,
     "Description of the evil ending: the key ...@DONE_EVIL, on 20 quests.", Confidence::Fact},
    {"45", "domain", FieldType::List, "Domain 1 to 5; absent on the tower and title quests.", Confidence::Hypothesis},
    {"47", "questTypeA", FieldType::Bool8,
     "Always a zero byte on all 82 quests; the property table offers Subdomain or Type of quest for this id and 49.",
     Confidence::Hypothesis, true},
    {"48", "scriptOnCompleted", FieldType::List, "Lua chunk run when the quest completes, on 28 quests.",
     Confidence::Fact},
    {"49", "questTypeB", FieldType::Bool8,
     "Always a zero byte on all 82 quests; the property table offers Subdomain or Type of quest for this id and 47.",
     Confidence::Hypothesis, true},
    {"50", "counterMax", FieldType::Int32, "Target of the quest counter: 2, 4, 6 or 10.", Confidence::Hypothesis},
    {"51", "showQuest", FieldType::Bool8, "A flag on the 11 dungeon quests.", Confidence::Hypothesis},
    {"54", "showCorruption", FieldType::Bool8, "A flag on the 20 quests that carry an evil ending.",
     Confidence::Hypothesis},
    {"55", "redemption", FieldType::Bool8, "A flag on the six quests that carry both endings.", Confidence::Hypothesis},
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
