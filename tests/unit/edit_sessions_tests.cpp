// The edit sessions of the application without a window: one session per
// edited file of a synthetic installation, the steps run the way the jobs of
// the application run them, and the order of the edits across the files that
// the undo stack of the Edit menu mirrors. An undo or redo of the stack is a
// step of the session of the file its command names.

#include "edit_sessions.hpp"
#include "map_builders.hpp"
#include "mini_pack.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using th::app::EditSessions;

namespace {

constexpr const char* kMap = "Maps/Test/Edit.omp";
constexpr const char* kPack = "Resources/Mini Pack.prp";

Bytes testMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0),
                                      maps::zoneRecord(12, 0x04400083u, "PQ_BLOCKER_01", Vec3{30.0f, 2.0f, 40.0f})}},
                                    {"CS1_ON", {maps::entityRecord(70, 13, Vec3{5.0f, 1.0f, 5.0f}, 0)}}}));
    maps::addStartCamera(main);
    return maps::mapFileOf(main);
}

/// The installation the sessions read their originals from.
std::filesystem::path testGame()
{
    const std::filesystem::path root = scratchFolder("th_edit_sessions_game");
    for (const auto& [relative, bytes] : {std::pair{kMap, testMap()}, std::pair{kPack, miniPack()}}) {
        const std::filesystem::path path = root / file::fromUtf8(relative);
        std::filesystem::create_directories(path.parent_path());
        REQUIRE(file::writeAll(path, bytes));
    }
    return root;
}

/// The undo stack of the window, reduced to what it does with the sessions:
/// a command per edit naming its file, an index below which the commands are
/// applied; a new edit drops the commands above the index.
class Stack
{
public:
    Stack(EditSessions& sessions, std::filesystem::path root) : m_sessions(sessions), m_root(std::move(root)) {}

    void apply(const std::string& file, const lab::EditRequest& request)
    {
        const EditSessions::StepResult result = step(file, EditSessions::StepKind::Apply, request);
        m_commands.resize(m_index);
        m_commands.push_back(file);
        ++m_index;
        CHECK(result.edit.result.file.empty());
    }

    std::string undo()
    {
        REQUIRE(m_index > 0);
        const std::string file = m_commands[--m_index];
        return step(file, EditSessions::StepKind::Undo, {}).edit.label();
    }

    std::string redo()
    {
        REQUIRE(m_index < m_commands.size());
        const std::string file = m_commands[m_index++];
        return step(file, EditSessions::StepKind::Redo, {}).edit.label();
    }

    /// The files of the commands below the index: what history() has to say.
    [[nodiscard]] std::vector<std::string> applied() const
    {
        return std::vector<std::string>(m_commands.begin(), m_commands.begin() + static_cast<std::ptrdiff_t>(m_index));
    }

private:
    EditSessions::StepResult step(const std::string& file, EditSessions::StepKind kind, const lab::EditRequest& request)
    {
        Result<EditSessions::StepResult> result = EditSessions::step(
            {m_sessions.find(file), m_root / file::fromUtf8(file), file::fromUtf8(file), kind, request});
        INFO((result ? std::string() : result.error().message));
        REQUIRE(result);
        m_sessions.adopt(file, std::make_shared<const lab::EditSession>(result->session), kind);
        return std::move(*result);
    }

    EditSessions& m_sessions;
    std::filesystem::path m_root;
    std::vector<std::string> m_commands;
    size_t m_index = 0;
};

lab::EditRequest request(lab::EditLocator locator, std::string field, std::string value)
{
    return lab::EditRequest{std::move(locator), std::move(field), lab::EditValue{std::move(value), false}};
}

std::vector<std::string> filesOf(const std::vector<EditSessions::HistoryStep>& history)
{
    std::vector<std::string> out;
    for (const EditSessions::HistoryStep& step : history) {
        out.push_back(step.file);
    }
    return out;
}

} // namespace

TEST_CASE("the undo stack mirrors the edit sessions of a map and a pack", "[app][edit][session]")
{
    const std::filesystem::path root = testGame();
    EditSessions sessions;
    Stack stack(sessions, root);
    CHECK(sessions.empty());
    CHECK_FALSE(sessions.dirty());

    stack.apply(kMap, request(lab::EditLocator::ofEntity(12), "position", "34,2,40"));
    const Bytes afterFirst = bytesOf(sessions.find(kMap));
    stack.apply(kPack, request(lab::EditLocator::record("[TEST]MESH\\1"), "21", "Body, renamed"));
    stack.apply(kMap, request(lab::EditLocator::ofEntity(13), "20", "6,1,7"));
    CHECK(filesOf(sessions.history()) == stack.applied());
    REQUIRE(sessions.history().size() == 3);
    CHECK(sessions.history()[0].label == "position of PQ_BLOCKER_01");
    CHECK(sessions.history()[1].label == "name of Body");
    CHECK(sessions.history()[2].label == "position of entity 13");
    CHECK(sessions.find(kMap)->edits().size() == 2);
    CHECK(sessions.dirtyFiles() == std::vector<std::string>{kMap, kPack});
    CHECK(sessions.edited(kMap, lab::EditLocator::ofEntity(13), "20"));
    CHECK_FALSE(sessions.edited(kMap, lab::EditLocator::ofEntity(11), "20"));
    CHECK_FALSE(sessions.edited(kPack, lab::EditLocator::ofEntity(13), "20"));

    // the stack takes the edits back across the files in the order they came
    CHECK(stack.undo() == "position of entity 13");
    CHECK(filesOf(sessions.history()) == stack.applied());
    CHECK(bytesOf(sessions.find(kMap)) == afterFirst);
    CHECK_FALSE(sessions.edited(kMap, lab::EditLocator::ofEntity(13), "20"));
    CHECK(stack.undo() == "name of Body");
    CHECK(bytesOf(sessions.find(kPack)) == miniPack());
    CHECK_FALSE(sessions.find(kPack)->dirty());
    CHECK(sessions.dirtyFiles() == std::vector<std::string>{kMap});
    CHECK(filesOf(sessions.history()) == stack.applied());

    CHECK(stack.redo() == "name of Body");
    CHECK(stack.redo() == "position of entity 13");
    CHECK(filesOf(sessions.history()) == stack.applied());
    Result<map::Map> parsed = map::parseMap(sessions.find(kMap)->bytes());
    REQUIRE(parsed);
    CHECK(parsed->groups[0].entities[1].position.x == 34.0f);
    CHECK(parsed->groups[1].entities[0].position.x == 6.0f);

    // a new edit after an undo drops the command above it, as the session
    // drops the undone edit
    CHECK(stack.undo() == "position of entity 13");
    stack.apply(kMap, request(lab::EditLocator::ofEntity(11), "position", "11,1,21"));
    CHECK_FALSE(sessions.find(kMap)->canRedo());
    CHECK(filesOf(sessions.history()) == stack.applied());
    CHECK(sessions.history().back().label == "position of entity 11");

    // saved, the map is clean; discarded, the pack goes and its edits leave the
    // history the stack is built again from
    sessions.markSaved(kMap);
    CHECK_FALSE(sessions.find(kMap)->dirty());
    CHECK(sessions.dirtyFiles() == std::vector<std::string>{kPack});
    sessions.discard(kPack);
    CHECK(sessions.find(kPack) == nullptr);
    CHECK(filesOf(sessions.history()) == std::vector<std::string>{kMap, kMap});
    CHECK_FALSE(sessions.dirty());
    sessions.clear();
    CHECK(sessions.empty());
    CHECK(sessions.history().empty());
}

TEST_CASE("a step that fails leaves the sessions as they were", "[app][edit][session]")
{
    const std::filesystem::path root = testGame();
    const auto stepOf = [&](const EditSessions::Session& base, EditSessions::StepKind kind,
                            const lab::EditRequest& request) {
        return EditSessions::step({base, root / kMap, kMap, kind, request});
    };
    // a file as installed has nothing to take back
    CHECK_FALSE(stepOf(nullptr, EditSessions::StepKind::Undo, {}));
    CHECK_FALSE(stepOf(nullptr, EditSessions::StepKind::Redo, {}));
    CHECK_FALSE(
        EditSessions::step({nullptr, root / "Maps/Missing.omp", "Maps/Missing.omp", EditSessions::StepKind::Apply,
                            request(lab::EditLocator::ofEntity(12), "20", "1,2,3")}));

    Result<EditSessions::StepResult> first =
        stepOf(nullptr, EditSessions::StepKind::Apply, request(lab::EditLocator::ofEntity(12), "20", "1,2,3"));
    REQUIRE(first);
    const auto base = std::make_shared<const lab::EditSession>(first->session);
    CHECK_FALSE(stepOf(base, EditSessions::StepKind::Apply, request(lab::EditLocator::ofEntity(12), "20", "1,2")));
    CHECK_FALSE(stepOf(base, EditSessions::StepKind::Apply, request(lab::EditLocator::ofEntity(99), "20", "1,2,3")));
    CHECK_FALSE(stepOf(base, EditSessions::StepKind::Redo, {}));
    // the session the steps started from is shared and was never touched
    CHECK(base->edits().size() == 1);
    Result<EditSessions::StepResult> undone = stepOf(base, EditSessions::StepKind::Undo, {});
    REQUIRE(undone);
    CHECK(Bytes(undone->session.bytes().begin(), undone->session.bytes().end()) == testMap());
    CHECK(base->edits().size() == 1);
}

TEST_CASE("a move, a copy and a removal are steps the map scene follows in place", "[app][edit][session]")
{
    const std::filesystem::path root = testGame();
    EditSessions sessions;
    const auto step = [&](EditSessions::StepKind kind, const std::string& line) {
        lab::EditRequest asked;
        if (!line.empty()) {
            Result<lab::EditRequest> parsed = lab::parseEditRequest(line);
            REQUIRE(parsed);
            asked = std::move(*parsed);
        }
        Result<EditSessions::StepResult> result =
            EditSessions::step({sessions.find(kMap), root / kMap, kMap, kind, asked});
        REQUIRE(result);
        sessions.adopt(kMap, std::make_shared<const lab::EditSession>(result->session), kind);
        return EditSessions::mapStepOf(result->edit, kind);
    };
    using Kind = EditSessions::MapStep::Kind;
    using Step = EditSessions::StepKind;

    // the position by its name and the rotation: a move, whichever way it goes
    std::optional<EditSessions::MapStep> moved = step(Step::Apply, "entity=11 position 4,5,6");
    REQUIRE(moved);
    CHECK(moved->kind == Kind::Move);
    CHECK(moved->entity == 11);
    moved = step(Step::Undo, "");
    REQUIRE(moved);
    CHECK(moved->kind == Kind::Move);
    CHECK(step(Step::Redo, "")->kind == Kind::Move);
    lab::SessionEdit turned;
    turned.request.locator = lab::EditLocator::ofEntity(13);
    turned.request.field = "21";
    REQUIRE(EditSessions::mapStepOf(turned, Step::Apply));
    CHECK(EditSessions::mapStepOf(turned, Step::Apply)->kind == Kind::Move);

    // a copy adds the entity it gave an id to; taken back, that entity goes
    const std::optional<EditSessions::MapStep> copied = step(Step::Apply, "copy entity=11 position=1,1,1");
    REQUIRE(copied);
    CHECK(copied->kind == Kind::Add);
    CHECK(copied->entity == 14);
    CHECK(copied->source == 11);
    const std::optional<EditSessions::MapStep> uncopied = step(Step::Undo, "");
    REQUIRE(uncopied);
    CHECK(uncopied->kind == Kind::Remove);
    CHECK(uncopied->entity == 14);
    CHECK(step(Step::Redo, "")->kind == Kind::Add);

    // a removal, applied or applied again; taken back, the map is read again
    const std::optional<EditSessions::MapStep> removed = step(Step::Apply, "remove entity=13");
    REQUIRE(removed);
    CHECK(removed->kind == Kind::Remove);
    CHECK(removed->entity == 13);
    CHECK_FALSE(step(Step::Undo, ""));
    CHECK(step(Step::Redo, "")->kind == Kind::Remove);

    // any other field of an entity, a field of a pack record: no
    CHECK_FALSE(step(Step::Apply, "entity=12 12 PQ_RENAMED"));
    lab::SessionEdit record;
    record.request.kind = lab::EditRequest::Kind::Copy;
    record.request.locator = lab::EditLocator::record("[TEST]MESH\\1");
    record.request.newId = 71303368;
    CHECK_FALSE(EditSessions::mapStepOf(record, Step::Apply));
}

TEST_CASE("a field of the light block is a step the map scene follows in place", "[app][edit][session][light]")
{
    using Kind = EditSessions::MapStep::Kind;
    using Step = EditSessions::StepKind;
    // the light the entity sheds and its marker, which a move reads off the
    // file again; the block as a whole is no value a step sets
    lab::SessionEdit lit;
    lit.request.locator = lab::EditLocator::ofEntity(13);
    for (const char* field : {"3080/3020", "3080/3023", "3080/3024", "3080/3025", "3080/3027"}) {
        lit.request.field = field;
        REQUIRE(EditSessions::mapStepOf(lit, Step::Apply));
        CHECK(EditSessions::mapStepOf(lit, Step::Apply)->kind == Kind::Move);
        CHECK(EditSessions::mapStepOf(lit, Step::Apply)->entity == 13);
        REQUIRE(EditSessions::mapStepOf(lit, Step::Undo));
        CHECK(EditSessions::mapStepOf(lit, Step::Undo)->kind == Kind::Move);
    }
    lit.request.field = "3080";
    CHECK_FALSE(EditSessions::mapStepOf(lit, Step::Apply));
}

TEST_CASE("a step request applies its request, or its batch in place of it", "[app][edit][session]")
{
    const std::filesystem::path root = testGame();
    // an apply unless the request says otherwise
    CHECK(EditSessions::StepRequest{}.kind == EditSessions::StepKind::Apply);
    Result<lab::EditRequest> removal = lab::parseEditRequest("remove entity=13");
    Result<lab::EditRequest> move = lab::parseEditRequest("entity=11 20 4,5,6");
    REQUIRE(removal);
    REQUIRE(move);

    Result<EditSessions::StepResult> single =
        EditSessions::step({.path = root / kMap, .relative = kMap, .request = *removal});
    REQUIRE(single);
    CHECK_FALSE(single->edit.isBatch());
    CHECK(single->edit.request.kind == lab::EditRequest::Kind::Remove);

    // a batch takes the place of the request, which is left aside
    Result<EditSessions::StepResult> batch = EditSessions::step(
        {.path = root / kMap, .relative = kMap, .request = *removal, .label = "move of 1 entity", .batch = {*move}});
    REQUIRE(batch);
    CHECK(batch->edit.isBatch());
    CHECK(batch->edit.label() == "move of 1 entity");
    REQUIRE(batch->edit.parts.size() == 1);
    CHECK(batch->edit.parts[0].request.locator.entity == 11);
    CHECK(batch->edit.parts[0].request.kind != lab::EditRequest::Kind::Remove);
}

TEST_CASE("a batch is one step of the sessions, and the scene and the selection follow its parts",
          "[app][edit][session][batch]")
{
    const std::filesystem::path root = testGame();
    EditSessions sessions;
    const auto batchStep = [&](EditSessions::StepKind kind, std::vector<std::string> lines) {
        std::vector<lab::EditRequest> requests;
        for (const std::string& line : lines) {
            Result<lab::EditRequest> parsed = lab::parseEditRequest(line);
            REQUIRE(parsed);
            requests.push_back(std::move(*parsed));
        }
        Result<EditSessions::StepResult> result =
            EditSessions::step({sessions.find(kMap), root / kMap, kMap, kind, {}, {}, "move of 2 entities", requests});
        INFO((result ? std::string() : result.error().message));
        REQUIRE(result);
        sessions.adopt(kMap, std::make_shared<const lab::EditSession>(result->session), kind);
        return result->edit;
    };
    using Kind = EditSessions::MapStep::Kind;
    using Step = EditSessions::StepKind;

    // a batch of two moves: one step of the history, one entry of the session,
    // two moves of the scene
    const lab::SessionEdit moved = batchStep(Step::Apply, {"entity=11 20 4,5,6", "entity=12 20 7,8,9"});
    CHECK(moved.isBatch());
    CHECK(sessions.history().size() == 1);
    CHECK(sessions.history()[0].label == "move of 2 entities");
    CHECK(sessions.find(kMap)->edits().size() == 1);
    CHECK(sessions.edited(kMap, lab::EditLocator::ofEntity(12), "20"));
    std::optional<std::vector<EditSessions::MapStep>> steps = EditSessions::mapStepsOf(moved, Step::Apply);
    REQUIRE(steps);
    REQUIRE(steps->size() == 2);
    CHECK((*steps)[0].kind == Kind::Move);
    CHECK((*steps)[1].entity == 12);

    // taken back as one: the parts the other way round
    Result<EditSessions::StepResult> undone =
        EditSessions::step({sessions.find(kMap), root / kMap, kMap, Step::Undo, {}});
    REQUIRE(undone);
    CHECK(undone->edit.isBatch());
    CHECK(Bytes(undone->session.bytes().begin(), undone->session.bytes().end()) == testMap());
    steps = EditSessions::mapStepsOf(undone->edit, Step::Undo);
    REQUIRE(steps);
    CHECK((*steps)[0].entity == 12);
    CHECK((*steps)[1].entity == 11);
    sessions.adopt(kMap, std::make_shared<const lab::EditSession>(undone->session), Step::Undo);
    CHECK(sessions.history().empty());

    // copies and removals: added and taken out in place, the copies selected
    const lab::SessionEdit copied =
        batchStep(Step::Apply, {"copy entity=11 position=1,1,1", "copy entity=12 position=2,2,2"});
    steps = EditSessions::mapStepsOf(copied, Step::Apply);
    REQUIRE(steps);
    CHECK((*steps)[0].kind == Kind::Add);
    CHECK((*steps)[0].entity == 14);
    CHECK((*steps)[0].source == 11);
    CHECK((*steps)[1].entity == 15);
    const EditSessions::MapSelection both{{11, 12}, 12};
    EditSessions::MapSelection after = EditSessions::selectionAfter(copied, Step::Apply, both);
    CHECK(after.ids == std::vector<u32>{14, 15});
    CHECK(after.current == 15);
    // the copies taken back: the originals come back
    after = EditSessions::selectionAfter(copied, Step::Undo, after);
    CHECK(after == both);
    // a selection that holds none of the originals stays
    const EditSessions::MapSelection other{{13}, 13};
    CHECK(EditSessions::selectionAfter(copied, Step::Apply, other) == other);
    // a removal of two: they leave the selection, the current one passes on
    lab::SessionEdit removal;
    removal.batch = "removal of 2 entities";
    for (const u32 id : {11u, 13u}) {
        lab::SessionEdit part;
        part.request.kind = lab::EditRequest::Kind::Remove;
        part.request.locator = lab::EditLocator::ofEntity(id);
        removal.parts.push_back(part);
    }
    after = EditSessions::selectionAfter(removal, Step::Apply, EditSessions::MapSelection{{11, 12, 13}, 11});
    CHECK(after.ids == std::vector<u32>{12});
    CHECK(after.current == 12);
    steps = EditSessions::mapStepsOf(removal, Step::Apply);
    REQUIRE(steps);
    CHECK((*steps)[1].kind == Kind::Remove);
    // a removal taken back reads the map again, and so does a batch with any
    // part the scene cannot follow
    CHECK_FALSE(EditSessions::mapStepsOf(removal, Step::Undo));
    lab::SessionEdit renamed = removal;
    renamed.parts[1].request.kind = lab::EditRequest::Kind::Set;
    renamed.parts[1].request.field = "12";
    CHECK_FALSE(EditSessions::mapStepsOf(renamed, Step::Apply));
    // a move keeps the selection as it is
    CHECK(EditSessions::selectionAfter(moved, Step::Apply, both) == both);
}

TEST_CASE("a string edited in the grid is one text step of the session of the file of its table",
          "[app][edit][session][text]")
{
    const std::filesystem::path root = testGame();
    // a .8ld file of the installation beside the map and the pack
    const std::filesystem::path relative = "Language/D1_MAIN.8ld";
    const std::string key = file::toUtf8(relative);
    std::filesystem::create_directories(root / "Language");
    REQUIRE(file::writeAll(root / relative, texts::encrypt8ld(texts::workbook(texts::dictionaryRows()), 77)));

    // the table as the index reads it from the file as installed
    Result<std::vector<text::StringTable>> installed = EditSessions::tablesOf(nullptr, root / relative, relative);
    REQUIRE(installed);
    REQUIRE(installed->size() == 1);
    const text::StringTable& table = installed->front();
    const text::StringRow* row = table.find("100", "10");
    REQUIRE(row != nullptr);
    const lab::EditRequest request = EditSessions::textRequest(table, *row, text::Language::Spanish, "Hola");
    CHECK(request.kind == lab::EditRequest::Kind::Text);
    CHECK(request.key == "D1_MAIN@100@10");
    CHECK(request.language == "spanish");
    CHECK(request.value.text == "Hola");

    // the step a cell of the grid sends, run as the job runs it
    Result<EditSessions::StepResult> applied =
        EditSessions::step({nullptr, root / relative, relative, EditSessions::StepKind::Apply, request});
    REQUIRE(applied);
    CHECK(EditSessions::setsText(applied->edit));
    CHECK_FALSE(EditSessions::mapStepsOf(applied->edit, EditSessions::StepKind::Apply));
    EditSessions sessions;
    sessions.adopt(key, std::make_shared<const lab::EditSession>(std::move(applied->session)),
                   EditSessions::StepKind::Apply);
    CHECK(sessions.dirty());
    CHECK(sessions.dirtyFiles() == std::vector<std::string>{key});
    CHECK(sessions.editedText(key, "d1_main@100@10", text::Language::Spanish));
    CHECK_FALSE(sessions.editedText(key, "D1_MAIN@100@10", text::Language::French));
    CHECK_FALSE(sessions.editedText(key, "D1_MAIN@200@20", text::Language::Spanish));
    REQUIRE(sessions.history().size() == 1);
    CHECK(sessions.history()[0].label == "text D1_MAIN@100@10 spanish");

    // the table read again from the bytes of the session, and the index
    // following it with the tables of the file replaced
    Result<std::vector<text::StringTable>> edited =
        EditSessions::tablesOf(sessions.find(key), root / relative, relative);
    REQUIRE(edited);
    REQUIRE(edited->size() == 1);
    CHECK(edited->front().find("100", "10")->in(text::Language::Spanish) == "Hola");
    text::LocalizationIndex index = text::LocalizationIndex::fromTables(*installed, text::Language::Spanish);
    CHECK(index.text("D1_MAIN@100@10") == "Ah,");
    index.replaceTables(root / relative, std::move(*edited));
    CHECK(index.tables().size() == 1);
    CHECK(index.text("D1_MAIN@100@10") == "Hola");
    REQUIRE(index.tableOf("D1_MAIN@100@10") != nullptr);
    CHECK(index.tableOf("D1_MAIN@100@10")->path == root / relative);

    // Edit > Undo takes it back, and the table reads as installed again
    Result<EditSessions::StepResult> undone =
        EditSessions::step({sessions.find(key), root / relative, relative, EditSessions::StepKind::Undo, {}});
    REQUIRE(undone);
    CHECK(EditSessions::setsText(undone->edit));
    Result<std::vector<text::StringTable>> back = EditSessions::tablesOf(
        std::make_shared<const lab::EditSession>(std::move(undone->session)), root / relative, relative);
    REQUIRE(back);
    CHECK(back->front().find("100", "10")->in(text::Language::Spanish) == "Ah,");
}
