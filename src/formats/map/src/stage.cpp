#include <th/map/stage.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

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

/// The SetState sites of one chunk, in code order.
std::vector<script::CallSite> setStateSites(const ScriptEntry& entry)
{
    std::vector<script::CallSite> out;
    if (entry.bytecode.empty()) {
        return out;
    }
    const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
    if (!chunk) {
        return out;
    }
    for (script::CallSite& site : script::callSites(*chunk)) {
        if (site.function == kSetState) {
            out.push_back(std::move(site));
        }
    }
    return out;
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

ScriptStates statesOf(const Map& map, size_t index)
{
    ScriptStates out;
    out.script = index;
    out.name = map.scripts[index].name;
    for (const script::CallSite& site : setStateSites(map.scripts[index])) {
        ++out.sites;
        std::string piece;
        int number = 0;
        if (constantSite(site, piece, number)) {
            out.pieces[piece].insert(number);
        } else {
            ++out.unfolded;
        }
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

    /// One script over what the stage holds so far, the latest of its scripts.
    void apply(const ScriptEntry& entry)
    {
        const size_t place = stage.scripts.size() - 1;
        for (const script::CallSite& site : setStateSites(entry)) {
            std::string piece;
            int number = 0;
            if (!constantSite(site, piece, number)) {
                stage.unfolded.push_back(UnfoldedSite{entry.name, site.line, script::callText(site)});
                continue;
            }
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

} // namespace

bool ScriptStates::stage() const
{
    return !pieces.empty() &&
           std::all_of(pieces.begin(), pieces.end(), [](const auto& piece) { return piece.second.size() == 1; });
}

std::vector<ScriptStates> scriptStates(const Map& map)
{
    std::vector<ScriptStates> out;
    for (size_t i = 0; i < map.scripts.size(); ++i) {
        ScriptStates states = statesOf(map, i);
        if (states.sites != 0) {
            out.push_back(std::move(states));
        }
    }
    return out;
}

std::vector<ScriptStates> stageScripts(const Map& map)
{
    std::vector<ScriptStates> out = scriptStates(map);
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

Result<StageStates> stageStates(const Map& map, const std::vector<std::string>& scripts)
{
    StageBuilder builder;
    builder.names = entityNames(map);
    for (const std::string& name : scripts) {
        size_t index = 0;
        const ScriptEntry* entry = scriptNamed(map, name, index);
        if (entry == nullptr) {
            return Error("the map holds no script \"" + name + "\"");
        }
        const ScriptStates states = statesOf(map, index);
        if (!states.stage()) {
            return Error(notAStage(states));
        }
        builder.stage.scripts.push_back(name);
        builder.apply(*entry);
    }
    builder.stage.missing.assign(builder.missing.begin(), builder.missing.end());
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
