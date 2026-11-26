#include <th/map/stage.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>
#include <th/script/reach.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <span>

namespace th::map {

namespace {

/// The number of a site as a state: a constant that is a whole number.
std::optional<int> stateNumber(const script::CallArgument& argument)
{
    if (argument.kind != script::ArgKind::Number || std::floor(argument.number) != argument.number ||
        std::fabs(argument.number) > 1.0e6) {
        return std::nullopt;
    }
    return static_cast<int>(argument.number);
}

/// The piece and the number of a site, when both are constants.
bool constantSite(const script::CallSite& site, std::string& piece, int& number)
{
    if (site.openEnded || site.arguments.size() < 2 || site.arguments[0].kind != script::ArgKind::String) {
        return false;
    }
    const std::optional<int> n = stateNumber(site.arguments[1]);
    if (!n) {
        return false;
    }
    piece = site.arguments[0].text;
    number = *n;
    return true;
}

/// The same where the number is GetMetaInt(name) of an int given: the int. The
/// call stands open ended (SetState takes every result of GetMetaInt), its
/// first result the number.
bool intSite(const script::CallSite& site, const script::CallValue& value, std::string& piece, int& number)
{
    if (constantSite(site, piece, number)) {
        return true;
    }
    if (site.arguments.size() < 2 || site.arguments[0].kind != script::ArgKind::String ||
        site.arguments[1].kind != script::ArgKind::Dynamic) {
        return false;
    }
    const std::optional<script::CallArgument> given = value(site.arguments[1]);
    if (!given || given->kind != script::ArgKind::Number) {
        return false;
    }
    piece = site.arguments[0].text;
    number = static_cast<int>(given->number);
    return true;
}

/// The name a call gives as its first argument; none where that is no
/// constant string, so it may name any.
std::optional<std::string> firstName(const script::CallSite& call)
{
    if (call.arguments.empty() || call.arguments[0].kind != script::ArgKind::String) {
        return std::nullopt;
    }
    return call.arguments[0].text;
}

/// What a call writes of the meta table of the profile.
enum class MetaWrite : u8
{
    Nothing,
    Named, // the int of the name it gives
    Any,   // any name: one read at run time, or a function not known
};

/// SetMetaInt and SetMetaBool (a slot keeps the flags in the table of the
/// ints) write the name they give; a call whose function is not known at the
/// call (a value joined from two paths, a field, a method, a global the chunk
/// gives anything but a function it makes: `rewritten`) may be one of them; a
/// global function the chunk does not make is taken to write nothing, and a
/// function of the chunk (CLOSURE) by its own calls.
MetaWrite metaWrite(const script::CallSite& call, const std::set<std::string>& rewritten, std::string& name)
{
    if (call.global() && rewritten.count(call.function) != 0) {
        return MetaWrite::Any;
    }
    if (call.function == kSetMetaInt || call.function == kSetMetaBool) {
        const std::optional<std::string> given = firstName(call);
        name = given.value_or(std::string());
        return given ? MetaWrite::Named : MetaWrite::Any;
    }
    return call.global() || call.origin == "CLOSURE" ? MetaWrite::Nothing : MetaWrite::Any;
}

/// The calls of `calls` that may write `key`.
std::vector<u32> writesOf(const std::vector<script::CallSite>& calls, const std::set<std::string>& rewritten,
                          const std::string& key)
{
    std::vector<u32> out;
    for (const script::CallSite& call : calls) {
        std::string name;
        const MetaWrite write = metaWrite(call, rewritten, name);
        if (write == MetaWrite::Any || (write == MetaWrite::Named && name == key)) {
            out.push_back(call.pc);
        }
    }
    return out;
}

/// A call that reads the table by a name: GetMetaInt, or GetMetaBool, which
/// reads the int of its name as a flag.
bool metaRead(const script::CallSite& call)
{
    return call.function == kGetMetaInt || call.function == kGetMetaBool;
}

/// The globals a chunk writes: those given anything but a function it makes
/// (script::rewrittenGlobals), and every one (script::writtenGlobals).
struct ChunkGlobals
{
    std::set<std::string> rewritten;
    std::set<std::string> written;
};

/// The GetMetaInt and GetMetaBool calls of the main function that read the int given: the
/// reader is the engine's (the chunk writes no global of its name), no write
/// of their name (metaWrite) can run before them, and no nested function
/// writes their name or any (it may be called anywhere). `nested` are the
/// calls of the nested functions.
std::set<u32> givenReads(const script::LuaFunction& main, const script::CallFlow& flow,
                         std::span<const script::CallSite> nested, const ChunkGlobals& globals)
{
    const std::set<std::string>& rewritten = globals.rewritten;
    std::set<std::string> nestedNames;
    for (const script::CallSite& call : nested) {
        std::string name;
        const MetaWrite write = metaWrite(call, rewritten, name);
        if (write == MetaWrite::Any) {
            return {};
        }
        if (write == MetaWrite::Named) {
            nestedNames.insert(name);
        }
    }
    std::set<u32> out;
    for (const script::CallSite& read : flow.calls) {
        const std::optional<std::string> key = metaRead(read) ? firstName(read) : std::nullopt;
        if (!key || nestedNames.count(*key) != 0 || globals.written.count(read.function) != 0) {
            continue;
        }
        if (!script::writtenBefore(main, flow.branches, {read.pc}, writesOf(flow.calls, rewritten, *key)).front()) {
            out.insert(read.pc);
        }
    }
    return out;
}

/// What a read of the table answers: the int given for GetMetaInt, false for
/// 0 and true for any other int for GetMetaBool; none where the read is not
/// among `given` (givenReads) or its name not among the ints.
std::optional<script::CallArgument> givenValue(const script::CallArgument& argument, const MetaInts& ints,
                                               const std::set<u32>& given)
{
    const bool flag = argument.call == kGetMetaBool;
    if ((argument.call != kGetMetaInt && !flag) || given.count(argument.callPc) == 0) {
        return std::nullopt;
    }
    const auto found = ints.find(argument.key);
    if (found == ints.end()) {
        return std::nullopt;
    }
    script::CallArgument out;
    out.kind = flag ? script::ArgKind::Boolean : script::ArgKind::Number;
    out.number = found->second;
    out.boolean = found->second != 0;
    return out;
}

/// What the SetState sites of one chunk set.
struct SiteRead
{
    size_t sites = 0;
    std::vector<std::pair<std::string, int>> set; // piece, number, in code order
    std::vector<UnfoldedSite> unfolded;
    std::vector<UnfoldedSite> undecided;
    std::set<std::string> ints;
    bool byInts = false;

    [[nodiscard]] bool stage() const
    {
        std::map<std::string, int> numbers;
        for (const auto& [piece, number] : set) {
            if (const auto [at, added] = numbers.emplace(piece, number); !added && at->second != number) {
                return false;
            }
        }
        return !set.empty();
    }
};

UnfoldedSite unfoldedOf(const std::string& script, const script::CallSite& site)
{
    return UnfoldedSite{script, site.line, script::callText(site)};
}

/// The meta ints and flags the calls of a chunk read by a constant name.
std::set<std::string> intsRead(const std::vector<script::CallSite>& calls)
{
    std::set<std::string> out;
    for (const script::CallSite& call : calls) {
        if (metaRead(call) && !call.arguments.empty() && call.arguments[0].kind == script::ArgKind::String) {
            out.insert(call.arguments[0].text);
        }
    }
    return out;
}

/// Every site as it stands: a constant piece and number set it, anything else
/// is read at run time.
SiteRead plainRead(const ScriptEntry& entry, const std::vector<script::CallSite>& calls)
{
    SiteRead out;
    out.ints = intsRead(calls);
    for (const script::CallSite& site : calls) {
        if (site.function != kSetState) {
            continue;
        }
        ++out.sites;
        std::string piece;
        int number = 0;
        if (constantSite(site, piece, number)) {
            out.set.emplace_back(std::move(piece), number);
        } else {
            out.unfolded.push_back(unfoldedOf(entry.name, site));
        }
    }
    return out;
}

/// A SetState site that runs on every path the ints leave, its piece a
/// constant: the number it sets where that is known.
struct SureSite
{
    std::string piece;
    int number = 0;
    u32 pc = 0;
    bool known = false; // the number is a constant or an int given
};

/// Whether the sites `at` of `sure` (one piece, in code order) run one after
/// the other on every path: no path leads from a later one back to an earlier
/// one (script::writtenBefore, the tests of constants alone decided).
bool runInOrder(const script::LuaFunction& main, const script::CallFlow& flow, const std::vector<SureSite>& sure,
                const std::vector<size_t>& at)
{
    for (size_t j = 1; j < at.size(); ++j) {
        std::vector<u32> earlier;
        for (size_t i = 0; i < j; ++i) {
            earlier.push_back(sure[at[i]].pc);
        }
        const std::vector<bool> before = script::writtenBefore(main, flow.branches, earlier, {sure[at[j]].pc});
        if (std::find(before.begin(), before.end(), true) != before.end()) {
            return false;
        }
    }
    return true;
}

/// A run leaves the last number a piece is set to: where every site of the
/// chunk that names a piece runs on every path (none of `open`, the pieces of
/// the sites that may run or not), they set it to two numbers or more, and one
/// follows the other on every path, the earlier ones are dropped from `sure`.
/// A last site whose number is read at run time drops nothing, and a site
/// whose piece is read at run time (an empty name in `open`) may name any, so
/// nothing is dropped.
void keepLastNumbers(const script::LuaFunction& main, const script::CallFlow& flow, std::vector<SureSite>& sure,
                     const std::set<std::string>& open)
{
    // SetState taken as a value may set any piece anywhere
    if (open.count(std::string()) != 0 || !script::globalValueReads(main, kSetState).empty()) {
        return;
    }
    std::map<std::string, std::vector<size_t>> byPiece;
    for (size_t i = 0; i < sure.size(); ++i) {
        byPiece[sure[i].piece].push_back(i);
    }
    std::vector<bool> dropped(sure.size(), false);
    for (const auto& [piece, at] : byPiece) {
        std::set<int> numbers;
        for (const size_t i : at) {
            if (sure[i].known) {
                numbers.insert(sure[i].number);
            }
        }
        if (numbers.size() < 2 || open.count(piece) != 0 || !sure[at.back()].known ||
            !runInOrder(main, flow, sure, at)) {
            continue;
        }
        for (size_t k = 0; k + 1 < at.size(); ++k) {
            dropped[at[k]] = true;
        }
    }
    std::vector<SureSite> kept;
    for (size_t i = 0; i < sure.size(); ++i) {
        if (!dropped[i]) {
            kept.push_back(std::move(sure[i]));
        }
    }
    sure = std::move(kept);
}

/// The sites of the main function as the ints decide its tests; those of its
/// nested functions, which run where they are called, undecided. `calls` are
/// those of callSites: the main function's, then the nested ones'.
SiteRead intRead(const ScriptEntry& entry, const script::LuaFunction& main, const std::vector<script::CallSite>& calls,
                 const MetaInts& ints)
{
    const script::CallFlow flow = script::callFlow(main);
    const std::span<const script::CallSite> nested =
        std::span(calls).subspan(std::min(flow.calls.size(), calls.size()));
    std::vector<const script::CallSite*> sites;
    std::vector<u32> pcs;
    for (const script::CallSite& call : flow.calls) {
        if (call.function == kSetState) {
            sites.push_back(&call);
            pcs.push_back(call.pc);
        }
    }
    const std::set<u32> given =
        givenReads(main, flow, nested, ChunkGlobals{script::rewrittenGlobals(main), script::writtenGlobals(main)});
    const script::CallValue value = [&ints, &given](const script::CallArgument& argument) {
        return givenValue(argument, ints, given);
    };
    const std::vector<script::Reach> reach = script::reachOf(main, flow.branches, pcs, value);
    SiteRead out;
    out.byInts = true;
    out.ints = intsRead(calls);
    out.sites = sites.size();
    std::vector<SureSite> sure;
    std::set<std::string> open; // the pieces of the sites that may run or not
    for (size_t i = 0; i < sites.size(); ++i) {
        std::string piece;
        int number = 0;
        if (reach[i] == script::Reach::Maybe) {
            out.undecided.push_back(unfoldedOf(entry.name, *sites[i]));
            open.insert(firstName(*sites[i]).value_or(std::string()));
        } else if (reach[i] == script::Reach::Always && intSite(*sites[i], value, piece, number)) {
            sure.push_back(SureSite{std::move(piece), number, sites[i]->pc, true});
        } else if (reach[i] == script::Reach::Always) {
            out.unfolded.push_back(unfoldedOf(entry.name, *sites[i]));
            if (std::optional<std::string> named = firstName(*sites[i])) {
                sure.push_back(SureSite{std::move(*named), 0, sites[i]->pc, false});
            } else {
                open.insert(std::string());
            }
        }
    }
    for (const script::CallSite& call : nested) {
        if (call.function == kSetState) {
            ++out.sites;
            out.undecided.push_back(unfoldedOf(entry.name, call));
            open.insert(firstName(call).value_or(std::string()));
        }
    }
    keepLastNumbers(main, flow, sure, open);
    for (SureSite& site : sure) {
        if (site.known) {
            out.set.emplace_back(std::move(site.piece), site.number);
        }
    }
    return out;
}

/// SetState taken as a value (script::globalValueReads), at `lines`: given to
/// a global or a local, handed to a call, a table or a return, it may set any
/// piece anywhere, so each one is a site whose piece and number are read at
/// run time.
void addValueSites(const ScriptEntry& entry, const std::vector<i32>& lines, SiteRead& read)
{
    // the word of doubt names the pieces the chunk lays, each of which it may
    // set again through the value
    std::set<std::string> laid;
    for (const auto& [piece, number] : read.set) {
        laid.insert(piece);
    }
    std::string text = std::string(kSetState) + " taken as a value, which may set any piece";
    for (const std::string& piece : laid) {
        text += (piece == *laid.begin() ? " (laid here: " : ", ") + piece;
    }
    text += laid.empty() ? "" : ")";
    for (const i32 line : lines) {
        ++read.sites;
        read.unfolded.push_back(UnfoldedSite{entry.name, line, text});
    }
}

/// The SetState sites of one chunk; with ints, a chunk that is no stage
/// without them and reads a meta int or flag is read again as they decide its
/// tests.
SiteRead readSites(const ScriptEntry& entry, const MetaInts& ints)
{
    if (entry.bytecode.empty()) {
        return {};
    }
    const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
    if (!chunk) {
        return {};
    }
    const std::vector<script::CallSite> calls = script::callSites(*chunk);
    const std::vector<i32> asValue = script::globalValueReads(chunk->main, kSetState);
    SiteRead plain = plainRead(entry, calls);
    addValueSites(entry, asValue, plain);
    if (ints.empty() || plain.sites == 0 || plain.stage() || plain.ints.empty()) {
        return plain;
    }
    SiteRead read = intRead(entry, chunk->main, calls, ints);
    addValueSites(entry, asValue, read);
    return read;
}

ScriptStates statesOf(const Map& map, size_t index, const MetaInts& ints)
{
    const SiteRead read = readSites(map.scripts[index], ints);
    ScriptStates out;
    out.script = index;
    out.name = map.scripts[index].name;
    out.sites = read.sites;
    out.unfolded = read.unfolded.size();
    out.undecided = read.undecided.size();
    out.byInts = read.byInts;
    out.ints = read.ints;
    for (const auto& [piece, number] : read.set) {
        out.pieces[piece].insert(number);
    }
    return out;
}

const ScriptEntry* scriptNamed(const Map& map, const std::string& name, size_t& index)
{
    for (size_t i = 0; i < map.scripts.size(); ++i) {
        if (map.scripts[i].name == name) {
            index = i;
            return &map.scripts[i];
        }
    }
    return nullptr;
}

/// Why a script is no stage, for the refusal.
std::string notAStage(const ScriptStates& states)
{
    for (const auto& [piece, numbers] : states.pieces) {
        if (numbers.size() > 1) {
            return "script \"" + states.name + "\" sets " + piece + " to " + std::to_string(numbers.size()) +
                   " numbers: it chooses at run time and is no stage";
        }
    }
    return "script \"" + states.name + "\" sets no piece to a constant state";
}

using Names = std::unordered_map<std::string, std::vector<u32>>;

Names entityNames(const Map& map)
{
    Names names;
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            if (!entity.scriptName.empty()) {
                names[entity.scriptName].push_back(entity.id);
            }
        }
    }
    return names;
}

/// A stage as its scripts are laid one over the other.
struct StageBuilder
{
    Names names;
    StageStates stage;
    std::set<std::string> missing;
    std::set<std::string> missingInts;

    /// One script over what the stage holds so far, the latest of its scripts.
    void apply(const SiteRead& read)
    {
        const size_t place = stage.scripts.size() - 1;
        stage.unfolded.insert(stage.unfolded.end(), read.unfolded.begin(), read.unfolded.end());
        stage.undecided.insert(stage.undecided.end(), read.undecided.begin(), read.undecided.end());
        for (const std::string& name : read.ints) {
            if (stage.ints.count(name) == 0) {
                missingInts.insert(name);
            }
        }
        for (const auto& [piece, number] : read.set) {
            const auto carriers = names.find(piece);
            if (carriers == names.end()) {
                missing.insert(piece);
                continue;
            }
            for (const u32 id : carriers->second) {
                stage.pieces[id] = PieceState{number, place};
            }
        }
    }
};

/// One pair of parseMetaInts, the spaces around it dropped.
Result<std::pair<std::string, i32>> metaPair(std::string_view text)
{
    const auto trim = [](std::string_view s) {
        while (!s.empty() && s.front() == ' ') {
            s.remove_prefix(1);
        }
        while (!s.empty() && s.back() == ' ') {
            s.remove_suffix(1);
        }
        return s;
    };
    const size_t equals = text.find('=');
    const std::string_view name = trim(text.substr(0, std::min(equals, text.size())));
    const std::string_view number =
        equals == std::string_view::npos ? std::string_view{} : trim(text.substr(equals + 1));
    i32 value = 0;
    const auto [end, fault] = std::from_chars(number.data(), number.data() + number.size(), value);
    if (name.empty() || number.empty() || fault != std::errc() || end != number.data() + number.size()) {
        return Error("\"" + std::string(trim(text)) + "\" is no meta int: write name=number");
    }
    return std::pair<std::string, i32>{std::string(name), value};
}

} // namespace

Result<MetaInts> parseMetaInts(std::string_view text)
{
    MetaInts out;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = std::min(text.find(',', start), text.size());
        const std::string_view part = text.substr(start, comma - start);
        start = comma + 1;
        if (part.find_first_not_of(' ') == std::string_view::npos) {
            continue;
        }
        Result<std::pair<std::string, i32>> pair = metaPair(part);
        if (!pair) {
            return pair.error();
        }
        if (!out.emplace(pair->first, pair->second).second) {
            return Error("the meta int " + pair->first + " is given twice");
        }
    }
    return out;
}

std::string metaIntsText(const MetaInts& ints)
{
    std::string out;
    for (const auto& [name, value] : ints) {
        out += (out.empty() ? "" : ", ") + name + "=" + std::to_string(value);
    }
    return out;
}

bool ScriptStates::stage() const
{
    return !pieces.empty() &&
           std::all_of(pieces.begin(), pieces.end(), [](const auto& piece) { return piece.second.size() == 1; });
}

std::vector<ScriptStates> scriptStates(const Map& map, const MetaInts& ints)
{
    std::vector<ScriptStates> out;
    for (size_t i = 0; i < map.scripts.size(); ++i) {
        ScriptStates states = statesOf(map, i, ints);
        if (states.sites != 0) {
            out.push_back(std::move(states));
        }
    }
    return out;
}

std::vector<ScriptStates> stageScripts(const Map& map, const MetaInts& ints)
{
    std::vector<ScriptStates> out = scriptStates(map, ints);
    std::erase_if(out, [](const ScriptStates& states) { return !states.stage(); });
    std::stable_sort(out.begin(), out.end(), [](const ScriptStates& a, const ScriptStates& b) {
        if (a.pieces.size() != b.pieces.size()) {
            return a.pieces.size() > b.pieces.size();
        }
        return a.name < b.name;
    });
    return out;
}

std::vector<std::string> stageNamesByName(const std::vector<ScriptStates>& scripts)
{
    std::vector<std::string> names;
    names.reserve(scripts.size());
    for (const ScriptStates& script : scripts) {
        names.push_back(script.name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> layStage(const std::vector<ScriptStates>& laid, const std::vector<std::string>& checked)
{
    std::vector<std::string> out;
    out.reserve(checked.size());
    const auto add = [&out](const std::string& name) {
        if (std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(name);
        }
    };
    for (const ScriptStates& script : laid) {
        if (std::find(checked.begin(), checked.end(), script.name) != checked.end()) {
            add(script.name);
        }
    }
    for (const std::string& name : checked) {
        add(name);
    }
    return out;
}

const PieceState* StageStates::find(u32 entityId) const
{
    const auto found = pieces.find(entityId);
    return found == pieces.end() ? nullptr : &found->second;
}

int StageStates::stateOf(u32 entityId, int otherwise) const
{
    const PieceState* piece = find(entityId);
    return piece != nullptr ? piece->state : otherwise;
}

std::optional<int> StageStates::shownState(const Entity& entity, int viewState) const
{
    if (const PieceState* piece = find(entity.id)) {
        return piece->state;
    }
    if (entity.family() == EntityFamily::DestructibleProp) {
        return std::nullopt;
    }
    return viewState;
}

Result<StageStates> stageStates(const Map& map, const std::vector<std::string>& scripts, const MetaInts& ints)
{
    StageBuilder builder;
    builder.names = entityNames(map);
    builder.stage.ints = ints;
    for (const std::string& name : scripts) {
        size_t index = 0;
        const ScriptEntry* entry = scriptNamed(map, name, index);
        if (entry == nullptr) {
            return Error("the map holds no script \"" + name + "\"");
        }
        const ScriptStates states = statesOf(map, index, ints);
        if (!states.stage()) {
            return Error(notAStage(states));
        }
        builder.stage.scripts.push_back(name);
        builder.apply(readSites(*entry, ints));
    }
    builder.stage.missing.assign(builder.missing.begin(), builder.missing.end());
    builder.stage.missingInts.assign(builder.missingInts.begin(), builder.missingInts.end());
    return std::move(builder.stage);
}

std::vector<std::string> splitStageNames(std::string_view text)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = std::min(text.find(',', start), text.size());
        std::string_view name = text.substr(start, comma - start);
        while (!name.empty() && name.front() == ' ') {
            name.remove_prefix(1);
        }
        while (!name.empty() && name.back() == ' ') {
            name.remove_suffix(1);
        }
        if (!name.empty()) {
            out.emplace_back(name);
        }
        start = comma + 1;
    }
    return out;
}

} // namespace th::map
