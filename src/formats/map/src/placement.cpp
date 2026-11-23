#include <th/map/placement.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace th::map {

namespace {

/// Namespaces whose drawable records exist for the map editor alone; a chunk
/// of either is a stand-in, not a piece of the world.
constexpr const char* kEditorNamespaces[] = {"[MAPEDITOR]", "[WNBLOCKERS]"};

std::string lowerStem(const std::filesystem::path& file)
{
    std::string stem = file.stem().string();
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return stem;
}

} // namespace

EntityPlacement placementOf(const Entity& entity, const ObjectTemplate* tpl, bool modelFound)
{
    if (!entity.hasTransform) {
        return EntityPlacement::Skipped;
    }
    if (entity.templateId == kNoTemplateId || tpl == nullptr || tpl->modelChunk.empty() || !modelFound) {
        return EntityPlacement::Marker;
    }
    return EntityPlacement::Model;
}

std::string standInModel(const ObjectTemplate& tpl, std::optional<int> state)
{
    std::string linked = tpl.modelChunk;
    if (tpl.hasStates() && state) {
        const bool listed = *state >= 0 && static_cast<size_t>(*state) < tpl.states.size();
        const std::string& own = listed ? tpl.states[static_cast<size_t>(*state)].chunk : std::string();
        linked = !listed ? std::string() : own.empty() ? tpl.modelChunk : own;
    }
    return linked == kStateStandIn ? linked : std::string();
}

std::string drawnModel(const ObjectTemplate& tpl, std::optional<int> state)
{
    if (!tpl.hasStates() || !state) {
        return tpl.modelChunk == kStateStandIn ? std::string() : tpl.modelChunk;
    }
    return stateModel(tpl, *state);
}

std::vector<StateCount> structureStateCounts(const Map& map, const TemplateIndex& templates)
{
    std::vector<StateCount> counts;
    for (size_t state = 0; state < kTemplateStateCount; ++state) {
        counts.push_back({static_cast<int>(state), 0});
    }
    // state 0 is the one a map opens in; another one is offered where a piece
    // links a chunk in it that draws another model than its state 0 (the
    // stand-in counts: the piece leaves the view); what a piece without a link
    // draws past state 0 is not known, so its fall back to field 50 offers none
    std::array<bool, kTemplateStateCount> linked{true};
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            const ObjectTemplate* tpl =
                entity.templateId != kNoTemplateId ? templates.find(entity.templateId) : nullptr;
            if (tpl == nullptr || !tpl->hasStates() || !entity.hasTransform ||
                entity.family() != EntityFamily::Structure) {
                continue;
            }
            for (StateCount& count : counts) {
                const size_t n = static_cast<size_t>(count.state);
                count.pieces += stateModel(*tpl, count.state).empty() ? 0 : 1;
                linked[n] = linked[n] ||
                            (!tpl->states[n].chunk.empty() && stateModel(*tpl, count.state) != stateModel(*tpl, 0));
            }
        }
    }
    std::erase_if(counts, [&linked](const StateCount& count) { return !linked[static_cast<size_t>(count.state)]; });
    if (counts.size() < 2) {
        counts.clear(); // state 0 alone: no list
    }
    return counts;
}

bool isEditorHelperModel(const std::string& modelChunk)
{
    for (const char* prefix : kEditorNamespaces) {
        if (modelChunk.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

f32 instanceScale(const ObjectTemplate& tpl, const Entity& entity)
{
    const f32 min = tpl.scaleMin;
    const f32 max = tpl.scaleMax;
    if (!(max > min)) {
        return 1.0f;
    }
    if (!entity.seedPresent) {
        // the ranges of the game sit around one and are a tenth of a unit
        // wide, and the entities that carry no seed were never rolled, so the
        // model stands at its stored size
        return std::clamp(1.0f, min, max);
    }
    return min + (max - min) * static_cast<f32>(entity.seed) / 255.0f;
}

f32 groundHeight(const Terrain& terrain, f32 x, f32 z)
{
    if (terrain.width == 0 || terrain.height == 0 ||
        terrain.cells.size() < static_cast<size_t>(terrain.width) * terrain.height) {
        return 0.0f;
    }
    const f32 maxX = static_cast<f32>(terrain.width - 1);
    const f32 maxZ = static_cast<f32>(terrain.height - 1);
    // a NaN would slip through std::clamp and index anywhere
    const f32 cx = std::isfinite(x) ? std::clamp(x, 0.0f, maxX) : 0.0f;
    const f32 cz = std::isfinite(z) ? std::clamp(z, 0.0f, maxZ) : 0.0f;
    const u32 x0 = static_cast<u32>(cx);
    const u32 z0 = static_cast<u32>(cz);
    const u32 x1 = std::min(x0 + 1, terrain.width - 1);
    const u32 z1 = std::min(z0 + 1, terrain.height - 1);
    const f32 fx = cx - static_cast<f32>(x0);
    const f32 fz = cz - static_cast<f32>(z0);
    const f32 front = terrain.at(x0, z0).height() * (1.0f - fx) + terrain.at(x1, z0).height() * fx;
    const f32 back = terrain.at(x0, z1).height() * (1.0f - fx) + terrain.at(x1, z1).height() * fx;
    return front * (1.0f - fz) + back * fz;
}

Mat4 instanceMatrix(const Entity& entity, f32 scale)
{
    Quat q = entity.rotation;
    const f32 length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (length > 0) {
        q = Quat{q.x / length, q.y / length, q.z / length, q.w / length};
    } else {
        q = Quat{};
    }
    Mat4 m;
    m.at(0, 0) = 1 - 2 * (q.y * q.y + q.z * q.z);
    m.at(0, 1) = 2 * (q.x * q.y + q.z * q.w);
    m.at(0, 2) = 2 * (q.x * q.z - q.y * q.w);
    m.at(1, 0) = 2 * (q.x * q.y - q.z * q.w);
    m.at(1, 1) = 1 - 2 * (q.x * q.x + q.z * q.z);
    m.at(1, 2) = 2 * (q.y * q.z + q.x * q.w);
    m.at(2, 0) = 2 * (q.x * q.z + q.y * q.w);
    m.at(2, 1) = 2 * (q.y * q.z - q.x * q.w);
    m.at(2, 2) = 1 - 2 * (q.x * q.x + q.y * q.y);
    if (scale != 1.0f) {
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                m.at(row, col) *= scale;
            }
        }
    }
    m.at(3, 0) = entity.position.x;
    m.at(3, 1) = entity.position.y;
    m.at(3, 2) = entity.position.z;
    return m;
}

const std::filesystem::path* modelPackFor(const TemplateIndex& templates, const std::filesystem::path& environmentPack,
                                          const std::string& chunk, bool* fromEnvironment)
{
    if (fromEnvironment != nullptr) {
        *fromEnvironment = false;
    }
    const std::vector<std::filesystem::path>& holders = templates.modelPacksOf(chunk);
    if (holders.empty()) {
        return nullptr;
    }
    if (!environmentPack.empty()) {
        for (const std::filesystem::path& holder : holders) {
            if (holder == environmentPack) {
                if (fromEnvironment != nullptr) {
                    *fromEnvironment = true;
                }
                return &holder;
            }
        }
    }
    return &holders.front();
}

std::vector<std::filesystem::path> packsOfResourceTable(const Map& map, const TemplateIndex& templates)
{
    std::vector<std::filesystem::path> files;
    for (const ResourceRef& resource : map.resources) {
        const std::string want = lowerStem(std::filesystem::path(resource.file));
        for (const std::filesystem::path& file : templates.files()) {
            if (lowerStem(file) == want && std::find(files.begin(), files.end(), file) == files.end()) {
                files.push_back(file);
            }
        }
    }
    return files;
}

std::vector<std::filesystem::path> packsForGlobalId(const Map& map, const TemplateIndex& templates, u32 id)
{
    std::vector<std::filesystem::path> candidates;
    if (const auto file = templates.packFiles().find(id >> 22); file != templates.packFiles().end()) {
        candidates.push_back(file->second);
    }
    for (const std::filesystem::path& file : packsOfResourceTable(map, templates)) {
        if (std::find(candidates.begin(), candidates.end(), file) == candidates.end()) {
            candidates.push_back(file);
        }
    }
    return candidates;
}

} // namespace th::map
