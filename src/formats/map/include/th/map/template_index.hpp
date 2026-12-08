#pragma once

#include <th/container/list.hpp>
#include <th/core/content_root.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace th::map {

/// Layout version of the on-disk template index cache. Bump it whenever the
/// cached fields change shape; a cache written by any other version is discarded.
/// 2: the states of the structure templates. 3: those of the destructible props.
/// 4: the light block of the point light templates.
inline constexpr u32 kTemplateIndexCacheVersion = 4;

/// Field 70 of a structure or destructible prop template lists its states as
/// the entries 40 to 47, state n being entry 40 + n (the executable names them
/// "State #0" to "State #7"); every one of the 1 037 lists of the installation
/// (242 structures, 795 props) has all eight.
inline constexpr size_t kTemplateStateCount = 8;

/// "Dummy Model [DO NOT REMOVE]", a 24 vertex box: field 50 of 128 structure
/// templates of the Tower whose states carry the models, and the only model of
/// its invisible walk planes. It stands for no model of a state.
inline constexpr std::string_view kStateStandIn = "[OVERLORDTOWER_STATIC_OPTIMIZED]OBJ\\0";

/// The model link of one state: field 42 of the entry of the state, {20 chunk,
/// 21 name}. Either part may be empty: a link stored as one zero byte has
/// neither, and 490 links of the installation keep a name without a chunk.
struct TemplateState
{
    std::string chunk;
    std::string name;

    friend bool operator==(const TemplateState&, const TemplateState&) = default;
};

/// Object template (prefab) stored in the namespace lists of the packs.
/// Map entities reference templates through the global id
///     id = (pack id of the creating pack << 22) | index
/// Templates are copied between packs with the id kept, so the pack that
/// holds a template is not necessarily the pack that created it.
struct ObjectTemplate
{
    u32 id = 0;
    std::array<u8, 4> flag{};
    std::string chunk;
    std::string name;
    std::string modelChunk; // sub list (20 chunk, 21 name); the field depends on the family
    std::string modelName;
    std::filesystem::path sourceFile;
    f32 viewDistance = 0; // field 33, objects and destructible props only
    f32 fadeDistance = 0; // field 34, same
    f32 scaleMin = 1;     // field 36, same
    f32 scaleMax = 1;     // field 37, same
    /// The states of a structure or destructible prop template whose field 70
    /// lists them, the kTemplateStateCount of them in order; empty for every
    /// other template.
    std::vector<TemplateState> states;
    /// Field 70 of a point light template, class (7,33,70,0), as the record
    /// stores it: the light block an entity of (4,33,70,0) keeps in its field
    /// 3080. Empty on every other template and on one without the field.
    Bytes lightBlock;

    [[nodiscard]] u32 creatorPackId() const { return id >> 22; }
    [[nodiscard]] u32 index() const { return id & 0x3FFFFF; }
    [[nodiscard]] bool hasStates() const { return !states.empty(); }

    /// Second flag byte, the same families the map entities use.
    [[nodiscard]] EntityFamily family() const { return static_cast<EntityFamily>(flag[1]); }
};

/// The model links of the states a template record lists in its field 70,
/// kTemplateStateCount of them with an empty one for an entry the list lacks;
/// empty when field 70 holds none of the entries 40 to 47.
[[nodiscard]] std::vector<TemplateState> readTemplateStates(ByteSpan data, const container::List& fields);

/// The model a piece of `tpl` shows in `state`: the chunk of the state's link,
/// else the model of the template (field 50, field 31 of a prop) - a state
/// whose link names no chunk, a name kept alone among them, changes nothing of
/// the model; the stand-in is no model. Empty for none, for a state outside the
/// list and for a template without states.
[[nodiscard]] std::string stateModel(const ObjectTemplate& tpl, int state);

/// Whether the list of `tpl` is worth listing: a structure's whenever it has
/// one, a destructible prop's where an entry links a chunk or keeps a name. A
/// prop whose entries link nothing draws field 31 in every state.
[[nodiscard]] bool listsStates(const ObjectTemplate& tpl);

/// Index of every template of every pack of an installation, plus which
/// packs contain which model chunk. Built once per project and cached.
class TemplateIndex
{
public:
    using Progress = std::function<void(size_t done, size_t total, const std::string& file)>;

    /// How much of the last buildCached() came out of the cache.
    struct CacheStats
    {
        bool loaded = false; // the cache file was present, current and readable
        size_t reused = 0;   // pack files taken from the cache
        size_t scanned = 0;  // pack files read from disk
    };

    /// Counters of the pass. The copies are the interesting part: a template
    /// keeps its global id when it is copied into another pack, and the copies
    /// do not always name the same model chunk.
    struct Stats
    {
        size_t namespaceRecords = 0;   // records of the namespace items
        size_t templateRecords = 0;    // of those, the ones flagged as templates
        size_t duplicateIds = 0;       // global ids carried by more than one record
        size_t duplicateRecords = 0;   // records dropped as copies of an id already seen
        size_t modelDisagreements = 0; // ids whose copies name different model chunks
        size_t packIdCollisions = 0;   // pack ids used by more than one file
        size_t modelRecords = 0;       // drawable records found in the main asset lists
    };

    /// Scans the packs named by the caller. The list comes from the project
    /// layer, which knows the installation; this module only reads packs.
    /// Files are sorted by path, and the first of them holding a global id
    /// wins - the deterministic pick ChunkIndex makes for chunks.
    [[nodiscard]] static Result<TemplateIndex>
    build(const std::vector<ContentFile>& packs, const Progress& progress = {}, const CancelToken* cancel = nullptr);

    /// Same result as build(), kept in `cacheFile` between runs. A pack whose
    /// size and modification time still match the cached ones is taken from
    /// the cache, the rest are read again and the cache is rewritten. A
    /// missing, outdated or damaged cache costs a full pass and nothing else.
    [[nodiscard]] static Result<TemplateIndex> buildCached(const std::vector<ContentFile>& packs,
                                                           const std::filesystem::path& cacheFile,
                                                           const Progress& progress = {},
                                                           const CancelToken* cancel = nullptr);

    /// The template a map entity's field 11 points at, or null when no pack
    /// carries that global id.
    [[nodiscard]] const ObjectTemplate* find(u32 id) const;

    /// The records of later packs that carry the global id of a template of
    /// find() under another class (the two packs of the pack id 17 give two
    /// such ids, 71303362 and 71303364); empty for every other id.
    [[nodiscard]] std::vector<const ObjectTemplate*> otherClassesOf(u32 id) const;

    [[nodiscard]] const std::map<u32, ObjectTemplate>& templates() const { return m_templates; }

    /// Every pack file holding the drawable record `chunk`, sorted by path;
    /// empty when no pack does. A map picks its environment pack out of these.
    /// Every "OBJ" record of the installation is indexed, not only the ones a
    /// template names.
    [[nodiscard]] const std::vector<std::filesystem::path>& modelPacksOf(const std::string& chunk) const;

    [[nodiscard]] const std::map<std::string, std::vector<std::filesystem::path>>& modelPacks() const
    {
        return m_modelPacks;
    }

    /// Pack id (the high bits of a global id) to the file carrying it. Ids are
    /// not unique across an installation, so a collision keeps the first file
    /// by sorted path and is counted in stats().
    [[nodiscard]] const std::map<u32, std::filesystem::path>& packFiles() const { return m_packFiles; }

    [[nodiscard]] const std::vector<std::filesystem::path>& files() const { return m_files; }
    [[nodiscard]] const Stats& stats() const { return m_stats; }
    [[nodiscard]] const CacheStats& cacheStats() const { return m_cacheStats; }

private:
    [[nodiscard]] static Result<TemplateIndex> buildImpl(const std::vector<ContentFile>& packs,
                                                         const std::filesystem::path* cacheFile,
                                                         const Progress& progress, const CancelToken* cancel);

    /// The templates of one pack, the first record of an id kept; the ids
    /// a later copy repeats, and those whose copies name another model, noted.
    void takeTemplates(std::vector<ObjectTemplate>& templates, const std::filesystem::path& path,
                       std::set<u32>& duplicated, std::set<u32>& disagreed);

    std::vector<std::filesystem::path> m_files; // sorted by path
    std::map<u32, ObjectTemplate> m_templates;
    std::map<u32, std::vector<ObjectTemplate>> m_otherClasses;
    std::map<std::string, std::vector<std::filesystem::path>> m_modelPacks;
    std::map<u32, std::filesystem::path> m_packFiles;
    Stats m_stats;
    CacheStats m_cacheStats;
};

} // namespace th::map
