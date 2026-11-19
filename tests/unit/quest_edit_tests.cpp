// The plain properties of a quest edited through the session of the quest
// file: every kind of field written by its walk, put in where the record
// lacks it and taken out again, read back by the reader and by thcli quests,
// with every other field of every record as it was.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "edit_builders.hpp"
#include "quest_edit.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/text/quests.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using app::QuestProperty;
using th::test::cli::ran;
using th::test::cli::Ran;

namespace {

constexpr const char* kQuestFile = "Resources/System_Quests.spf";

/// A: everything a record can carry but a sub map, an evil ending and field 51. B:
/// nothing but its id and name. C: a sub map, field 51, a chunk.
std::vector<texts::QuestSpec> specs()
{
    texts::QuestSpec a{.id = 10, .name = "A", .descriptionKey = "T@A@DESCRIPTION", .doneKey = "T@A@DONE"};
    a.domain = 1;
    a.counterMax = 4;
    // both flags on one record, as on six quests of the game: the record that
    // says where one goes when a quest that carries the other gets it
    a.showCorruption = true;
    a.redemption = true;
    texts::QuestSpec b{.id = 11, .name = "B"};
    texts::QuestSpec c{.id = 12, .name = "C", .descriptionKey = "T@C@DESCRIPTION", .domain = 2, .subdomain = 1};
    c.value51 = 1;
    c.redemption = true;
    c.chunk = {0x1b, 'L', 'u', 'a', 0x50, 1, 2, 3};
    return {a, b, c};
}

std::vector<quest::Quest> questsOf(ByteSpan file)
{
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(file);
    REQUIRE(quests);
    return *quests;
}

const quest::Quest& named(const std::vector<quest::Quest>& quests, const std::string& name)
{
    for (const quest::Quest& each : quests) {
        if (each.name == name) {
            return each;
        }
    }
    FAIL("no quest " << name);
    return quests.front();
}

/// The bytes of the record of a quest, class bytes first.
Bytes recordOf(const Bytes& file, const std::string& name)
{
    const std::vector<quest::Quest> quests = questsOf(file);
    const Span span = named(quests, name).span;
    return Bytes(file.begin() + static_cast<std::ptrdiff_t>(span.offset),
                 file.begin() + static_cast<std::ptrdiff_t>(span.end));
}

/// The fields of the quests of a file as their id and their bytes, the field
/// `fieldId` of the quest `questId` left out.
std::vector<std::string> fieldsBut(ByteSpan file, i32 questId, u32 fieldId)
{
    std::vector<std::string> out;
    for (const quest::Quest& each : questsOf(file)) {
        for (const quest::Field& field : each.fields) {
            if (each.id == questId && field.id == fieldId) {
                continue;
            }
            const ByteSpan bytes =
                file.subspan(static_cast<size_t>(field.data.offset), static_cast<size_t>(field.data.size()));
            out.push_back(std::to_string(each.id) + "/" + std::to_string(field.id) + "=" + std::string(asText(bytes)));
        }
    }
    return out;
}

/// The field number a property is kept in.
u32 fieldOf(QuestProperty property)
{
    const std::string walk = app::questWalk(0, property);
    return static_cast<u32>(std::stoul(walk.substr(walk.find('/', 2) + 1)));
}

/// Sets the property of the quest through the session, reads the file back
/// and checks the value and that nothing else of any record moved.
void edit(lab::EditSession& session, const std::string& quest, QuestProperty property, const std::string& value)
{
    INFO(quest << " " << app::questPropertyLabel(property) << " = " << value);
    const Bytes before = bytesOf(session);
    const std::vector<quest::Quest> held = questsOf(before);
    const quest::Quest& record = named(held, quest);
    const i32 id = record.id;
    Result<lab::EditRequest> request = app::questRequest(record, property, value);
    INFO((request ? std::string() : request.error().message));
    REQUIRE(request);
    Result<lab::SessionEdit> applied = session.apply(*request);
    INFO((applied ? std::string() : applied.error().message));
    REQUIRE(applied);
    const Bytes after = bytesOf(session);
    CHECK(app::questValue(named(questsOf(after), quest), property) == (value == "none" ? std::string() : value));
    CHECK(fieldsBut(after, id, fieldOf(property)) == fieldsBut(before, id, fieldOf(property)));
}

} // namespace

TEST_CASE("a quest property is named by its label and reached by its walk", "[app][quest][edit]")
{
    CHECK(app::questPropertyLabel(QuestProperty::DoneEvil) == "Done evil");
    CHECK(app::questPropertyLabelled("done evil") == QuestProperty::DoneEvil);
    CHECK(app::questPropertyLabelled("DoneEvil") == QuestProperty::DoneEvil);
    CHECK(app::questPropertyLabelled("field51") == QuestProperty::Field51);
    CHECK(app::questPropertyLabelled("CounterMax") == QuestProperty::CounterMax);
    CHECK_FALSE(app::questPropertyLabelled("Name"));
    CHECK(app::questWalk(9, QuestProperty::Description) == "1/#9/43/20");
    CHECK(app::questWalk(9, QuestProperty::Domain) == "1/#9/45/20");
    CHECK(app::questWalk(27, QuestProperty::CounterMax) == "1/#27/50");
    CHECK(app::questWalk(27, QuestProperty::Redemption) == "1/#27/55");

    const std::vector<quest::Quest> quests = questsOf(texts::questFileOf(specs()));
    CHECK(app::questValue(quests[0], QuestProperty::Description) == "T@A@DESCRIPTION");
    CHECK(app::questValue(quests[0], QuestProperty::Domain) == "1");
    CHECK(app::questValue(quests[0], QuestProperty::Subdomain).empty());
    CHECK(app::questValue(quests[0], QuestProperty::CounterMax) == "4");
    CHECK(app::questValue(quests[1], QuestProperty::CounterMax) == "0");
    CHECK(app::questValue(quests[1], QuestProperty::DoneEvil).empty());
    CHECK(app::questValue(quests[2], QuestProperty::Redemption) == "1");
}

TEST_CASE("a property a quest holds is set by its walk, and every other field keeps its bytes", "[app][quest][edit]")
{
    const Bytes file = texts::questFileOf(specs());
    lab::EditSession session = sessionOf(file, kQuestFile);
    edit(session, "A", QuestProperty::Description, "T@A@ANOTHER_AND_LONGER_KEY");
    edit(session, "A", QuestProperty::Done, "T@B");
    edit(session, "A", QuestProperty::Domain, "3");
    edit(session, "A", QuestProperty::CounterMax, "7");
    edit(session, "A", QuestProperty::ShowCorruption, "0");
    edit(session, "C", QuestProperty::Subdomain, "0");
    edit(session, "C", QuestProperty::Field51, "2");
    edit(session, "C", QuestProperty::Redemption, "0");
    CHECK(session.edits().size() == 8);
    CHECK(session.edits().front().request.locator.path == "1/#10/43/20");
    CHECK(session.edits().front().label() == "description of A");

    // every step taken back gives the file as built, applied again the edited one
    const Bytes edited = bytesOf(session);
    for (int i = 0; i < 8; ++i) {
        REQUIRE(session.undo());
    }
    CHECK(bytesOf(session) == file);
    for (int i = 0; i < 8; ++i) {
        REQUIRE(session.redo());
    }
    CHECK(bytesOf(session) == edited);
}

TEST_CASE("a property a quest lacks is put in where the file keeps it: the block of a key, a number, a flag",
          "[app][quest][edit]")
{
    const Bytes file = texts::questFileOf(specs());
    lab::EditSession session = sessionOf(file, kQuestFile);
    edit(session, "B", QuestProperty::Description, "T@B@DESCRIPTION");
    edit(session, "B", QuestProperty::DoneEvil, "T@B@DONE_EVIL");
    edit(session, "B", QuestProperty::Domain, "2");
    edit(session, "B", QuestProperty::Subdomain, "0");
    edit(session, "B", QuestProperty::Redemption, "1");
    edit(session, "B", QuestProperty::CounterMax, "5");
    edit(session, "B", QuestProperty::Field51, "1");
    edit(session, "B", QuestProperty::ShowCorruption, "1");

    // the record is the one a file built with these properties holds, byte
    // for byte (the lists above it are laid out by the rule of the game,
    // which the builder of the tests does not follow for a long list)
    std::vector<texts::QuestSpec> wanted = specs();
    wanted[1].descriptionKey = "T@B@DESCRIPTION";
    wanted[1].doneEvilKey = "T@B@DONE_EVIL";
    wanted[1].domain = 2;
    wanted[1].subdomain = 0;
    wanted[1].counterMax = 5;
    wanted[1].value51 = 1;
    wanted[1].showCorruption = true;
    wanted[1].redemption = true;
    CHECK(recordOf(bytesOf(session), "B") == recordOf(texts::questFileOf(wanted), "B"));
    CHECK(session.edits()[5].result.inserted);
    CHECK(session.edits()[5].result.insertAfter == 49);

    for (int i = 0; i < 8; ++i) {
        REQUIRE(session.undo());
    }
    CHECK(bytesOf(session) == file);
}

TEST_CASE("an empty value takes a key, a domain or a sub map out and leaves the zero byte of the file",
          "[app][quest][edit]")
{
    const Bytes file = texts::questFileOf(specs());
    lab::EditSession session = sessionOf(file, kQuestFile);
    edit(session, "C", QuestProperty::Subdomain, "none");
    edit(session, "C", QuestProperty::Domain, "none");
    edit(session, "C", QuestProperty::Description, "");
    std::vector<texts::QuestSpec> wanted = specs();
    wanted[2].descriptionKey.clear();
    wanted[2].domain = 0;
    wanted[2].subdomain = -1;
    CHECK(bytesOf(session) == texts::questFileOf(wanted));
    CHECK(session.edits().back().result.newValue == "none");

    // an empty value for a block that is empty already is no edit
    Result<lab::EditableFile> opened = lab::openEditable(bytesOf(session), "spf");
    REQUIRE(opened);
    const Result<lab::WalkEdit> nothing = lab::setOnWalk(*opened, "1/#12/43/20", lab::EditValue{});
    REQUIRE_FALSE(nothing);
    CHECK(nothing.error().message.find("holds no value and none is given") != std::string::npos);
    // a field below a block that is not there keeps the refusal of the walk
    const Result<lab::WalkEdit> below = lab::setOnWalk(*opened, "1/#11/48/22", lab::EditValue{"12"});
    REQUIRE_FALSE(below);
    CHECK(below.error().message.find("48") != std::string::npos);
}

TEST_CASE("the requests a quest refuses: the same value, no number, a flag of 2, a sub map without a domain",
          "[app][quest][edit]")
{
    const std::vector<quest::Quest> quests = questsOf(texts::questFileOf(specs()));
    const auto refusal = [&](size_t quest, QuestProperty property, const std::string& value) {
        const Result<lab::EditRequest> request = app::questRequest(quests[quest], property, value);
        return request ? std::string("accepted") : request.error().message;
    };
    CHECK(refusal(0, QuestProperty::CounterMax, "4") == "CounterMax of A holds 4 already");
    CHECK(refusal(1, QuestProperty::Done, "") == "Done of B holds none already");
    CHECK(refusal(0, QuestProperty::CounterMax, "four") == "CounterMax takes a whole number, not four");
    CHECK(refusal(0, QuestProperty::ShowCorruption, "2") == "ShowCorruption is 0 or 1");
    CHECK(refusal(0, QuestProperty::Domain, "6") == "a domain is 1 to 5, or none");
    CHECK(refusal(1, QuestProperty::Subdomain, "0") == "B has no domain, so no sub map of one");
    CHECK(refusal(2, QuestProperty::Domain, "none") == "C names a sub map of its domain: take the sub map out first");
    CHECK(refusal(2, QuestProperty::Subdomain, "-1") ==
          "a sub map is its place among the sub maps of the domain, from 0");
    CHECK(refusal(0, QuestProperty::Domain, "2") == "accepted");

    // a rename is refused with the sites that name the quest
    CHECK(app::renameRefusal(quests[0], size_t{14}) ==
          "A is not renamed: 14 call sites of the scripts name it and would name no quest");
    CHECK(app::renameRefusal(quests[0], std::nullopt).find("still being read") != std::string::npos);
}

TEST_CASE("a mod folder of an edited quest file: the file, and a recipe that replays its walks", "[app][quest][edit]")
{
    const std::filesystem::path scratch = scratchFolder("th_quest_edit_recipe");
    const Bytes file = texts::questFileOf(specs());
    const std::filesystem::path game = gameWith(scratch / "game", kQuestFile, file);
    lab::EditSession session = sessionOf(file, kQuestFile);
    edit(session, "A", QuestProperty::Done, "T@A@DONE_AGAIN");
    edit(session, "B", QuestProperty::CounterMax, "5");
    edit(session, "B", QuestProperty::Domain, "4");
    edit(session, "C", QuestProperty::Subdomain, "none");

    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    INFO((saved ? std::string() : saved.error().message));
    REQUIRE(saved);
    CHECK(saved->file == scratch / "mod" / "Resources" / "System_Quests.spf");
    Result<Bytes> written = file::readAll(saved->file);
    REQUIRE(written);
    CHECK(*written == bytesOf(session));
    Result<Bytes> recipeText = file::readAll(saved->recipe);
    REQUIRE(recipeText);
    Result<json::Value> recipe = json::parse(asText(*recipeText));
    REQUIRE(recipe);
    REQUIRE(recipe->get("edits").size() == 4);
    CHECK(recipe->get("edits").asArray()[1].get("walk").asString() == "1/#11/50");
    CHECK(recipe->get("edits").asArray()[3].get("value").asString().empty());

    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
}

TEST_CASE("every edited kind of field of the installed quests is written, read by the reader and by thcli quests",
          "[app][quest][edit][game]")
{
    const std::filesystem::path installed = gameRootOrSkip();
    Result<Bytes> file = file::readAll(installed / "Resources" / "System_Quests.spf");
    REQUIRE(file);
    lab::EditSession session = sessionOf(*file, kQuestFile);
    edit(session, "D1_WORLDSTONE", QuestProperty::Description, "SYSTEM_QUESTS_RPK@D1_PILLAR@DESCRIPTION");
    edit(session, "D1_WORLDSTONE", QuestProperty::CounterMax, "3");
    edit(session, "D1_WORLDSTONE", QuestProperty::ShowCorruption, "1");
    edit(session, "D1_SERVANTS", QuestProperty::Done, "SYSTEM_QUESTS_RPK@D1_SERVANTS@DONE");
    edit(session, "TOWER_WIZARD1", QuestProperty::Domain, "5");
    edit(session, "D1S4_ENDRAID", QuestProperty::Subdomain, "1");
    edit(session, "D1S4_ENDRAID", QuestProperty::Field51, "0");
    edit(session, "D1_FOOD", QuestProperty::Redemption, "0");
    edit(session, "D1_FOOD", QuestProperty::DoneEvil, "");
    edit(session, "D4_FREE_ELVES", QuestProperty::Field51, "7");
    CHECK(session.edits().size() == 10);

    // the edited file in a scratch installation, read by the command line
    const std::filesystem::path root = scratchInstallation("th_quest_edit_cli");
    REQUIRE(file::writeAll(root / "Resources" / "System_Quests.spf", bytesOf(session)));
    const Ran text = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--lang", "english"});
    REQUIRE(text.code == 0);
    INFO(text.out);
    CHECK(text.out.find("     Domain 1, CounterMax 3, ShowCorruption 1\n") != std::string::npos);
    CHECK(text.out.find("     Domain 5\n") != std::string::npos);
    CHECK(text.out.find("     Domain 1, Subdomain 1, field 51 0\n") != std::string::npos);
    CHECK(text.out.find("82 quests, strings in ENGLISH\n") != std::string::npos);
    const Ran asJson = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--lang", "english", "--json"});
    REQUIRE(asJson.code == 0);
    const Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    const json::Value& first = document->get("quests").asArray().at(0);
    CHECK(first.get("descriptionKey").asString() == "SYSTEM_QUESTS_RPK@D1_PILLAR@DESCRIPTION");
    CHECK(document->get("quests").asArray().at(5).get("doneEvilKey").asString().empty());

    for (int i = 0; i < 10; ++i) {
        REQUIRE(session.undo());
    }
    CHECK(bytesOf(session) == *file);
}

TEST_CASE("an edit below the copy of the quest file in the system pack sets the size beside it",
          "[lab][quest][edit][game]")
{
    const std::filesystem::path installed = gameRootOrSkip();
    Result<Bytes> pack = file::readAll(installed / "Resources" / "System.psp");
    REQUIRE(pack);
    Result<lab::EditableFile> opened = lab::openEditable(std::move(*pack), "psp");
    REQUIRE(opened);
    // a shorter key, then a field put in: the copy changes its size twice
    Result<lab::WalkEdit> key =
        lab::setOnWalk(*opened, "70/99/11/#9/43/20", lab::EditValue{"SYSTEM_QUESTS_RPK@D1_PILLAR@DESCRIPTION"});
    REQUIRE(key);
    CHECK(key->edit.recomputed == std::vector<std::string>{"70/99/10 24706 -> 24702"});
    Result<lab::EditableFile> shorter = lab::openEditable(std::move(key->edit.file), "psp");
    REQUIRE(shorter);
    Result<lab::WalkEdit> counter = lab::setOnWalk(*shorter, "70/99/11/#9/50", lab::EditValue{"3"});
    REQUIRE(counter);
    CHECK(counter->edit.recomputed == std::vector<std::string>{"70/99/10 24702 -> 24708"});

    // field 10 holds the size of field 11, which reads as the quest file with both edits
    Result<lab::EditableFile> edited = lab::openEditable(std::move(counter->edit.file), "psp");
    REQUIRE(edited);
    Result<lab::WalkField> size = lab::placeOnWalk(*edited, "70/99/10");
    REQUIRE(size);
    Result<std::vector<container::ChainStep>> chain = lab::chainOf(*edited, size->place);
    REQUIRE(chain);
    const container::Entry* copy = chain->back().list.find(11);
    REQUIRE(copy != nullptr);
    CHECK(copy->size() == 24708);
    CHECK(container::readU32(edited->bytes(), chain->back().list.entries[chain->back().entry]) == 24708);
    const std::vector<quest::Quest> quests =
        questsOf(edited->bytes().subspan(static_cast<size_t>(copy->offset()), static_cast<size_t>(copy->size())));
    REQUIRE(quests.size() == 82);
    CHECK(quests[0].descriptionKey == "SYSTEM_QUESTS_RPK@D1_PILLAR@DESCRIPTION");
    CHECK(app::questValue(quests[0], QuestProperty::CounterMax) == "3");
    // an edit of the same size leaves the size alone
    Result<lab::WalkEdit> same = lab::setOnWalk(*edited, "70/99/11/#9/50", lab::EditValue{"4"});
    REQUIRE(same);
    CHECK(same->edit.recomputed.empty());
}

TEST_CASE("where the domains are known a sub map past the last of its domain and a domain without it are refused",
          "[app][quest][edit]")
{
    const std::vector<quest::Quest> quests = questsOf(texts::questFileOf(specs()));
    // domain 1 with two sub maps, domain 2 with three, domain 3 with none
    const std::vector<lab::CampaignDomain> domains = {{1, "Hills", "", {{"Mill", ""}, {"Cellar", ""}}},
                                                      {2, "Forest", "", {{"Cave", ""}, {"Grove", ""}, {"Temple", ""}}},
                                                      {3, "Peak", "", {}}};
    const auto refusal = [&](size_t quest, QuestProperty property, const std::string& value) {
        const Result<lab::EditRequest> request = app::questRequest(quests[quest], property, value, &domains);
        return request ? std::string("accepted") : request.error().message;
    };
    // A, of domain 1 and no sub map: a sub map of its two, not a third
    CHECK(refusal(0, QuestProperty::Subdomain, "1") == "accepted");
    CHECK(refusal(0, QuestProperty::Subdomain, "2") == "Hills has 2 sub maps, 0 to 1");
    CHECK(refusal(0, QuestProperty::Domain, "3") == "accepted");
    // C, of domain 2 and its sub map 1: domain 1 has a sub map 1, domain 3 has none
    CHECK(refusal(2, QuestProperty::Domain, "1") == "accepted");
    CHECK(refusal(2, QuestProperty::Domain, "3") ==
          "C names sub map 1, and Peak has no sub map: take the sub map out first");
    CHECK(refusal(2, QuestProperty::Subdomain, "3") == "Forest has 3 sub maps, 0 to 2");
    CHECK(refusal(2, QuestProperty::Subdomain, "2") == "accepted");
    // a domain the table does not list, and no table at all, refuse nothing more
    CHECK(refusal(2, QuestProperty::Domain, "5") == "accepted");
    CHECK(app::questRequest(quests[2], QuestProperty::Subdomain, "9"));
}

TEST_CASE("the note of an edit stays through its own step and leaves with the next one or a search",
          "[app][quest][edit]")
{
    app::QuestNote note;
    note.sent("CounterMax of D1_SERVANTS set");
    note.stepLanded();
    CHECK(note.text() == "CounterMax of D1_SERVANTS set");
    // an undo, a redo or another edit is the next step
    note.stepLanded();
    CHECK(note.text().empty());
    // a refusal sends no step: the next one takes its note
    note.refused("D1_SERVANTS is not renamed");
    CHECK(note.text() == "D1_SERVANTS is not renamed");
    note.stepLanded();
    CHECK(note.text().empty());
    note.sent("Domain of D1_SERVANTS set");
    note.clear();
    CHECK(note.text().empty());
    note.stepLanded();
    CHECK(note.text().empty());
}
