// What a new entity record is built from, read over the whole installation:
// the class bytes of an entity against the ones of its template, the fields
// every entity of a class carries and the values most of them hold, the cell
// and the quarter turns of a structure piece, and the order the game's
// serialiser stores the fields of a record in. Every count here is a fact of
// the files; the rule the editor takes from them (lab::entityRecordRule, the
// sequences of lab::entityFieldSequence) is checked against them here.

#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/template_index.hpp>

#include <queue>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

std::vector<ContentFile> filesOf(const std::filesystem::path& root, ContentKind kind)
{
    std::vector<ContentFile> out;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == kind) {
            out.push_back(f);
        }
    }
    std::sort(out.begin(), out.end(), [](const ContentFile& a, const ContentFile& b) {
        return a.relative.generic_string() < b.relative.generic_string();
    });
    return out;
}

/// The template index of the installation, built once for the run and kept
/// between runs in the temp folder.
const map::TemplateIndex* templateIndex(const std::filesystem::path& root)
{
    static std::unique_ptr<map::TemplateIndex> index;
    static bool tried = false;
    if (!tried) {
        tried = true;
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
        std::filesystem::create_directories(dir);
        Result<map::TemplateIndex> built = map::TemplateIndex::buildCached(filesOf(root, ContentKind::ResourcePack),
                                                                           dir / "map_objects_templates.bin");
        if (built) {
            index = std::make_unique<map::TemplateIndex>(std::move(*built));
        }
    }
    return index.get();
}

std::string flagText(const std::array<u8, 4>& flag)
{
    return str::format("({},{},{},{})", static_cast<int>(flag[0]), static_cast<int>(flag[1]), static_cast<int>(flag[2]),
                       static_cast<int>(flag[3]));
}

std::string hexOf(ByteSpan bytes)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const u8 byte : bytes) {
        out.push_back(kDigits[byte >> 4]);
        out.push_back(kDigits[byte & 15]);
    }
    return out;
}

/// One field of a class over every record seen: how many carry it, the sizes
/// it takes, and the values of up to 64 bytes with their counts.
struct FieldStat
{
    size_t present = 0;
    std::map<u64, size_t> sizes;
    std::map<Bytes, size_t> values;
    bool overflow = false; // more distinct values than the map keeps

    void add(ByteSpan bytes)
    {
        ++present;
        ++sizes[bytes.size()];
        if (bytes.size() > 64 || overflow) {
            return;
        }
        const Bytes key(bytes.begin(), bytes.end());
        const auto found = values.find(key);
        if (found != values.end()) {
            ++found->second;
        } else if (values.size() < 20000) {
            values.emplace(key, 1);
        } else {
            overflow = true;
        }
    }

    /// The value most carriers hold and how many; nothing past the cap.
    [[nodiscard]] std::pair<Bytes, size_t> majority() const
    {
        std::pair<Bytes, size_t> best;
        for (const auto& [value, count] : values) {
            if (count > best.second) {
                best = {value, count};
            }
        }
        return overflow ? std::pair<Bytes, size_t>{} : best;
    }
};

/// The records of one key (a family, a class) and their fields.
struct ClassStat
{
    size_t records = 0;
    std::map<u32, FieldStat> fields;

    void add(ByteSpan file, const container::List& list)
    {
        ++records;
        for (const container::Entry& e : list.entries) {
            fields[e.id].add(file.subspan(static_cast<size_t>(e.offset()), static_cast<size_t>(e.size())));
        }
    }
};

/// The order of the fields of one key over every record seen: every pair of
/// fields stored one in front of the other, counted both ways.
struct OrderStat
{
    size_t records = 0;
    std::set<u32> ids;
    std::unordered_map<u64, size_t> before; // (a << 32 | b): a stored in front of b

    static u64 key(u32 a, u32 b) { return (static_cast<u64>(a) << 32) | b; }

    void add(const container::List& list)
    {
        ++records;
        for (size_t i = 0; i < list.entries.size(); ++i) {
            ids.insert(list.entries[i].id);
            for (size_t j = i + 1; j < list.entries.size(); ++j) {
                ++before[key(list.entries[i].id, list.entries[j].id)];
            }
        }
    }

    /// Pairs seen both ways round: the records disagree on the order.
    [[nodiscard]] size_t contradictions() const
    {
        size_t count = 0;
        for (const auto& [k, n] : before) {
            const u32 a = static_cast<u32>(k >> 32);
            const u32 b = static_cast<u32>(k & 0xFFFFFFFFu);
            if (a < b && before.count(key(b, a)) != 0) {
                ++count;
            }
        }
        return count;
    }

    /// Pairs stored with the higher id first.
    [[nodiscard]] size_t descending() const
    {
        size_t count = 0;
        for (const auto& [k, n] : before) {
            if (static_cast<u32>(k >> 32) > static_cast<u32>(k & 0xFFFFFFFFu)) {
                ++count;
            }
        }
        return count;
    }

    /// Pairs stored with the higher id first once 19 and 1 are taken as the
    /// tail of a record: what breaks the ascending order besides the tail.
    [[nodiscard]] size_t descendingInside() const
    {
        size_t count = 0;
        for (const auto& [k, n] : before) {
            const u32 a = static_cast<u32>(k >> 32);
            const u32 b = static_cast<u32>(k & 0xFFFFFFFFu);
            const bool aTail = a == 19 || a == 1;
            const bool bTail = b == 19 || b == 1;
            if (a > b && aTail == bTail && !(a == 19 && b == 1)) {
                ++count;
            }
        }
        return count;
    }

    /// The one sequence every record follows, when the pairs do not
    /// contradict each other: a topological order of the pairs, ties (fields
    /// never stored together) broken by the lower id first.
    [[nodiscard]] std::vector<u32> sequence() const
    {
        std::map<u32, size_t> indegree;
        std::map<u32, std::vector<u32>> next;
        for (const u32 id : ids) {
            indegree[id] = 0;
        }
        for (const auto& [k, n] : before) {
            const u32 a = static_cast<u32>(k >> 32);
            const u32 b = static_cast<u32>(k & 0xFFFFFFFFu);
            next[a].push_back(b);
            ++indegree[b];
        }
        std::priority_queue<u32, std::vector<u32>, std::greater<u32>> ready;
        for (const auto& [id, degree] : indegree) {
            if (degree == 0) {
                ready.push(id);
            }
        }
        std::vector<u32> out;
        while (!ready.empty()) {
            const u32 id = ready.top();
            ready.pop();
            out.push_back(id);
            for (const u32 b : next[id]) {
                if (--indegree[b] == 0) {
                    ready.push(b);
                }
            }
        }
        return out; // shorter than ids on a cycle
    }
};

/// `list { [1] -> list of records }`: the inner list, or nothing.
std::optional<container::List> wrappedList(ByteSpan file, const container::Entry& entry)
{
    std::optional<container::List> outer = container::parseList(file, entry);
    if (!outer || outer->size() != 1 || outer->entries[0].id != 1) {
        return std::nullopt;
    }
    return container::parseList(file, outer->entries[0]);
}

/// A family line: the records, then every field with its share, its sizes
/// and the value most carriers hold with its count.
std::string statText(const ClassStat& stat)
{
    std::string out = str::format("{} records;", stat.records);
    for (const auto& [id, field] : stat.fields) {
        std::string sizes;
        for (const auto& [size, count] : field.sizes) {
            sizes += (sizes.empty() ? "" : "/") + std::to_string(size);
        }
        out += str::format(" {}:{} b{}", id, field.present, sizes);
        if (const auto [value, count] = field.majority(); count != 0 && field.present * 2 > stat.records) {
            out += str::format(" ={} x{}", hexOf(value), count);
        }
        out += ";";
    }
    return out;
}

/// The rule the census gives one class: a field more than half of its records
/// carry is filled from the request (10, 11, 20, 21, 22, 23, and 60, 61 of a
/// structure piece) or with the value at least half of its carriers hold;
/// the light block of a point light (3080 of class 4) comes from its
/// template; one every record carries that neither fills refuses the class;
/// any other is left out. A class of fewer than four records is refused
/// whatever it carries. The text is one line per field, "24 = 7f000000", "20
/// request", "3080 template", "12 out", or "refused 71".
std::vector<std::string> censusRule(const std::array<u8, 4>& flag, const ClassStat& stat)
{
    std::vector<std::string> out;
    if (stat.records < 4) {
        return {"refused"}; // too few records to settle a value
    }
    for (const auto& [id, field] : stat.fields) {
        if (field.present * 2 <= stat.records) {
            continue;
        }
        const bool structure = flag[1] == 80;
        const bool request = id == 10 || id == 11 || id == 20 || id == 21 || id == 22 || id == 23 ||
                             (structure && (id == 60 || id == 61));
        if (request) {
            out.push_back(str::format("{} request", id));
            continue;
        }
        if (flag[0] == 4 && flag[1] == 33 && id == 3080) {
            out.push_back("3080 template");
            continue;
        }
        const auto [value, count] = field.majority();
        if (count != 0 && count * 2 >= field.present) {
            out.push_back(str::format("{} = {}", id, hexOf(value)));
        } else if (field.present == stat.records) {
            out.push_back(str::format("refused {}", id));
        } else {
            out.push_back(str::format("{} out", id));
        }
    }
    return out;
}

/// The rule of the code in the same lines; a refusal as "refused <field>"
/// for the first field its message names.
std::vector<std::string> codeRule(const std::array<u8, 4>& flag)
{
    std::vector<std::string> out;
    Result<lab::EntityRecordRule> rule = lab::entityRecordRule(flag);
    if (!rule) {
        const std::string& message = rule.error().message;
        const size_t at = message.find("field");
        std::string digits;
        for (size_t i = at == std::string::npos ? message.size() : at; i < message.size(); ++i) {
            const char c = message[i];
            if (c >= '0' && c <= '9') {
                digits.push_back(c);
            } else if (!digits.empty()) {
                break;
            }
        }
        out.push_back("refused " + digits);
        return out;
    }
    for (const lab::EntityFieldRule& field : rule->fields) {
        if (field.source == lab::EntityFieldSource::Default) {
            out.push_back(str::format("{} = {}", field.id, hexOf(field.value)));
        } else if (field.source == lab::EntityFieldSource::TemplateBlock) {
            out.push_back(str::format("{} template", field.id));
        } else {
            out.push_back(str::format("{} request", field.id));
        }
    }
    for (const std::string& left : rule->leftOut) {
        out.push_back(left.substr(0, left.find(' ')) + " out");
    }
    std::sort(out.begin(), out.end(),
              [](const std::string& a, const std::string& b) { return std::stoul(a) < std::stoul(b); });
    return out;
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string out;
    for (const std::string& line : lines) {
        out += (out.empty() ? "" : "; ") + line;
    }
    return out;
}

} // namespace

TEST_CASE("the class bytes of an entity are the ones of its template but the class byte, which the template's "
          "class picks",
          "[map][record][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const map::TemplateIndex* templates = templateIndex(root);
    REQUIRE(templates != nullptr);
    size_t entities = 0;
    size_t withTemplate = 0;
    size_t resolved = 0;
    size_t sameFlag = 0;
    std::array<size_t, 4> bytesDiffer{}; // entities whose byte i differs from the template's
    std::map<std::array<u8, 4>, std::map<std::array<u8, 4>, size_t>> byTemplateClass;
    std::map<u32, size_t> oddIds; // template ids behind an entity class other than the rule gives
    for (const ContentFile& f : filesOf(root, ContentKind::Map)) {
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                ++entities;
                if (entity.templateId == 0xFFFFFFFFu) {
                    continue;
                }
                ++withTemplate;
                const map::ObjectTemplate* found = templates->find(entity.templateId);
                if (found == nullptr) {
                    continue;
                }
                ++resolved;
                sameFlag += found->flag == entity.flag ? 1 : 0;
                ++byTemplateClass[found->flag][entity.flag];
                for (size_t i = 0; i < 4; ++i) {
                    bytesDiffer[i] += found->flag[i] != entity.flag[i] ? 1 : 0;
                }
                const std::optional<std::array<u8, 4>> ruled = lab::entityClassOfTemplate(found->flag);
                if (!ruled || *ruled != entity.flag) {
                    ++oddIds[entity.templateId];
                }
            }
        }
    }
    size_t templateClasses = 0;
    size_t oneEntityClass = 0;
    size_t pairsRuled = 0; // (template class -> entity class) pairs the rule gives, by the majority
    for (const auto& [templateClass, entityClasses] : byTemplateClass) {
        ++templateClasses;
        oneEntityClass += entityClasses.size() == 1 ? 1 : 0;
        const auto majority = std::max_element(entityClasses.begin(), entityClasses.end(),
                                               [](const auto& a, const auto& b) { return a.second < b.second; });
        const std::optional<std::array<u8, 4>> ruled = lab::entityClassOfTemplate(templateClass);
        INFO(flagText(templateClass) << " -> " << flagText(majority->first));
        CHECK(ruled);
        if (ruled) {
            CHECK(*ruled == majority->first);
            pairsRuled += *ruled == majority->first ? 1 : 0;
        }
    }
    // the entities the rule names another class for: the two template ids
    // that records of two classes carry in the two packs sharing the pack id
    // 17 (71303364: Wheat_burned (23,70) and Light-Fire (97,70); 71303362:
    // Light- Normal (7,33) and owl (3,64)), which the index resolves through
    // the wrong copy
    std::string odd;
    size_t oddEntities = 0;
    for (const auto& [id, count] : oddIds) {
        odd += str::format(" {} x{};", id, count);
        oddEntities += count;
    }
    WARN("entities " << entities << ", with a template " << withTemplate << ", resolved " << resolved
                     << ", same four bytes " << sameFlag << "; byte differs: " << bytesDiffer[0] << " "
                     << bytesDiffer[1] << " " << bytesDiffer[2] << " " << bytesDiffer[3] << "; template classes "
                     << templateClasses << ", with one entity class " << oneEntityClass
                     << "; entities of another class than the rule gives, by template id:" << odd);
    CHECK(entities == 89782);
    CHECK(withTemplate == 88445);
    CHECK(resolved == 88253);
    CHECK(sameFlag == 0);
    CHECK(bytesDiffer[0] == resolved);
    CHECK(bytesDiffer[1] == 50);
    CHECK(bytesDiffer[2] == 0);
    CHECK(bytesDiffer[3] == 0);
    CHECK(templateClasses == 53);
    CHECK(oneEntityClass == 51);
    CHECK(pairsRuled == 53);
    CHECK(oddIds.size() == 2);
    CHECK(oddIds[71303364] == 220);
    CHECK(oddIds[71303362] == 50);
    CHECK(oddEntities == 270);
    // a template class no entity was placed from, and a record that is no
    // template, give no class
    CHECK_FALSE(lab::entityClassOfTemplate({28, 64, 70, 0}));
    CHECK_FALSE(lab::entityClassOfTemplate({53, 0, 65, 0}));
}

TEST_CASE("the fields every entity of a class carries settle the record of a new one", "[map][record][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::map<u8, ClassStat> families;               // by kind, the second class byte
    std::map<std::array<u8, 4>, ClassStat> classes; // by the four class bytes
    size_t maps = 0;
    size_t entities = 0;
    // field 60 of a structure piece as three i32 against its position, field
    // 61 against the turn of field 21
    size_t structures = 0;
    size_t cellMatches = 0; // (floor(x/4), floor(z/4), floor(y/3))
    size_t turnsWith21 = 0;
    size_t turnsMatch = 0; // 61 == quarterTurns(21)
    size_t turnsNo21 = 0;
    size_t turnsNo21Zero = 0;
    std::string turnsOdd; // the structures whose 61 is not the quarter turns of their 21
    for (const ContentFile& f : filesOf(root, ContentKind::Map)) {
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        INFO(f.relative.generic_string());
        REQUIRE(layout);
        ++maps;
        for (const container::Entry* groups : layout->main.findAll(map::mapItem::kObjectGroups)) {
            map::visitObjectGroups(
                bytes, *groups, [](const container::Record&) {},
                [&](const container::Record& record, const container::Entry&) {
                    ++entities;
                    families[record.flag[1]].add(bytes, record.list);
                    classes[record.flag].add(bytes, record.list);
                    if (record.flag[1] != 80) {
                        return;
                    }
                    const container::Entry* position = record.list.find(20);
                    const container::Entry* sixty = record.list.find(60);
                    const container::Entry* turns = record.list.find(61);
                    if (position == nullptr || sixty == nullptr || turns == nullptr || position->size() != 12 ||
                        sixty->size() != 12 || turns->size() != 4) {
                        return;
                    }
                    ++structures;
                    Vec3 at;
                    std::memcpy(&at, bytes.data() + position->offset(), 12);
                    std::array<i32, 3> cell{};
                    std::memcpy(cell.data(), bytes.data() + sixty->offset(), 12);
                    cellMatches += cell == lab::structureCell(at) ? 1 : 0;
                    u32 quarter = 0;
                    std::memcpy(&quarter, bytes.data() + turns->offset(), 4);
                    if (const container::Entry* rotation = record.list.find(21);
                        rotation != nullptr && rotation->size() == 16) {
                        ++turnsWith21;
                        Quat q;
                        std::memcpy(&q, bytes.data() + rotation->offset(), 16);
                        if (quarter == lab::quarterTurns(q)) {
                            ++turnsMatch;
                        } else if (turnsOdd.size() < 1500) {
                            turnsOdd += str::format("\n  {} 61 {} with 21 ({}, {}, {}, {})",
                                                    f.relative.filename().string(), quarter, q.x, q.y, q.z, q.w);
                        }
                    } else {
                        ++turnsNo21;
                        turnsNo21Zero += quarter == 0 ? 1 : 0;
                    }
                });
        }
    }
    CHECK(maps == 37);
    CHECK(entities == 89782);
    CHECK(families.size() == 7);
    CHECK(classes.size() == 59);
    CHECK(families[70].records == 41505);
    CHECK(families[80].records == 29814);
    CHECK(families[48].records == 9038);
    CHECK(families[33].records == 3905);
    CHECK(families[64].records == 3478);
    CHECK(families[32].records == 749);
    CHECK(families[0].records == 1293);
    // the structures: the cell of the position and the quarter turns
    CHECK(structures == 29814);
    CHECK(cellMatches == 29814);
    CHECK(turnsWith21 == 14211);
    CHECK(turnsMatch == 14201);
    WARN("structures whose 61 is not the quarter turns of 21:" << turnsOdd);
    CHECK(turnsNo21 == 15603);
    CHECK(turnsNo21Zero == 15603);
    // what the families carry, for the record
    std::string lines;
    for (const auto& [kind, stat] : families) {
        lines += str::format("\nfamily {}: {}", static_cast<int>(kind), statText(stat));
    }
    const auto share = [&](u8 kind, u32 id) {
        const auto found = families[kind].fields.find(id);
        return found == families[kind].fields.end() ? size_t{0} : found->second.present;
    };
    CHECK(share(70, 21) == 41361);
    CHECK(share(70, 22) == 39225);
    CHECK(share(70, 24) == 39162);
    CHECK(share(70, 40) == 41505);
    CHECK(share(70, 42) == 39231);
    CHECK(share(80, 21) == 14211);
    CHECK(share(80, 60) == 29814);
    CHECK(share(80, 61) == 29814);
    CHECK(share(80, 62) == 29814);
    CHECK(share(48, 61) == 8558);
    CHECK(share(33, 3080) == 3704);
    CHECK(share(64, 42) == 3478);
    CHECK(share(0, 60) == 1293);
    CHECK(share(0, 10) == 1290);
    // the rule of the code against the one the census gives every class
    std::string mismatches;
    size_t mismatched = 0;
    size_t refusedClasses = 0;
    size_t ruledEntities = 0;
    for (const auto& [flag, stat] : classes) {
        const std::vector<std::string> census = censusRule(flag, stat);
        const std::vector<std::string> code = codeRule(flag);
        // a refusal names one field; the census may name more, and the one
        // of the code has to be among them
        const bool refused = std::any_of(census.begin(), census.end(),
                                         [](const std::string& line) { return str::startsWith(line, "refused"); });
        bool same = false;
        if (refused) {
            same =
                !code.empty() && str::startsWith(code.front(), "refused") &&
                (census.front() == "refused" || std::any_of(census.begin(), census.end(), [&](const std::string& line) {
                     return line == code.front();
                 }));
            ++refusedClasses;
        } else {
            same = census == code;
            ruledEntities += stat.records;
        }
        if (!same) {
            ++mismatched;
            mismatches += str::format("\nclass {} ({} records): census [{}] code [{}]", flagText(flag), stat.records,
                                      joined(census), joined(code));
        }
    }
    std::string presence;
    for (const auto& [flag, stat] : classes) {
        presence += str::format("\nclass {} {}:", flagText(flag), stat.records);
        for (const auto& [id, field] : stat.fields) {
            presence += str::format(" {}:{}", id, field.present);
        }
    }
    WARN("families" << lines << presence << "\nclasses refused " << refusedClasses << " of " << classes.size()
                    << ", entities of the classes ruled " << ruledEntities << mismatches);
    CHECK(mismatched == 0);
    CHECK(refusedClasses == 26);
    CHECK(ruledEntities == 79413);
}

TEST_CASE("the fields of a record lie in one sequence per class, on the maps and in the packs", "[map][record][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::map<std::string, OrderStat> orders; // "entity", "entity kind 70", "map (100,0,70,0)", "pack (..)"
    for (const ContentFile& f : filesOf(root, ContentKind::Map)) {
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        INFO(f.relative.generic_string());
        REQUIRE(layout);
        for (const container::Entry& item : layout->main.entries) {
            if (item.id == map::mapItem::kObjectGroups) {
                map::visitObjectGroups(
                    bytes, item,
                    [&](const container::Record& group) { orders["map " + flagText(group.flag)].add(group.list); },
                    [&](const container::Record& record, const container::Entry&) {
                        orders["entity"].add(record.list);
                        orders[str::format("entity kind {}", static_cast<int>(record.flag[1]))].add(record.list);
                        orders["entity " + flagText(record.flag)].add(record.list);
                    });
                continue;
            }
            const bool layer = item.id == map::mapItem::kSpawnGroups || item.id == map::mapItem::kCameras ||
                               item.id == map::mapItem::kCutscenes || item.id == map::mapItem::kCutsceneBodies ||
                               item.id == map::mapItem::kScripts;
            if (!layer) {
                continue;
            }
            std::optional<container::List> list = wrappedList(bytes, item);
            REQUIRE(list);
            for (const container::Entry& r : list->entries) {
                std::optional<container::Record> record = container::parseRecord(bytes, r);
                REQUIRE(record);
                orders["map " + flagText(record->flag)].add(record->list);
            }
        }
    }
    size_t packRecords = 0;
    for (const ContentFile& f : filesOf(root, ContentKind::ResourcePack)) {
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        const ByteSpan bytes = pack->bytes();
        const u32 packId = pack->header().packId;
        for (const container::Entry& item : pack->topList().entries) {
            if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
                item.id == container::packItem::kTitle || item.id == container::packItem::kEditorXml ||
                (packId == 0 && item.id >= 60)) {
                continue;
            }
            for (const container::AssetRecord& record : container::recordsInItem(bytes, item)) {
                ++packRecords;
                orders["pack " + flagText(record.record.flag)].add(record.record.list);
                if (record.record.flag[2] == 70 && item.id != container::packItem::kRecords) {
                    orders["template"].add(record.record.list);
                }
            }
        }
    }
    size_t keys = 0;
    size_t keysWithContradictions = 0;
    size_t keysAscending = 0;
    size_t keysAscendingButTail = 0; // ascending once 19 and 1 are taken as the tail
    size_t packKeys = 0;
    size_t packKeysAscendingButTail = 0;
    size_t templateKeys = 0;
    size_t templateKeysOwnOrder = 0; // template classes with descents inside
    std::string lines;
    for (const auto& [key, order] : orders) {
        ++keys;
        const size_t contradictions = order.contradictions();
        const size_t descending = order.descending();
        const size_t inside = order.descendingInside();
        keysWithContradictions += contradictions != 0 ? 1 : 0;
        keysAscending += descending == 0 ? 1 : 0;
        keysAscendingButTail += descending != 0 && inside == 0 ? 1 : 0;
        if (str::startsWith(key, "pack ")) {
            ++packKeys;
            packKeysAscendingButTail += inside == 0 ? 1 : 0;
            if (key.find(",70,0)") != std::string::npos) {
                ++templateKeys;
                templateKeysOwnOrder += inside != 0 ? 1 : 0;
            }
        }
        if (str::startsWith(key, "entity kind")) {
            std::string sequence;
            for (const u32 id : order.sequence()) {
                sequence += " " + std::to_string(id);
            }
            lines += str::format("\n{}: {} records, {} contradictions, {} descents inside; sequence{}", key,
                                 order.records, contradictions, inside, sequence);
        }
    }
    WARN("keys " << keys << ", with contradictions " << keysWithContradictions << ", ascending " << keysAscending
                 << ", ascending but the tail " << keysAscendingButTail << "; pack classes " << packKeys
                 << ", of them ascending but the tail " << packKeysAscendingButTail << "; template classes "
                 << templateKeys << ", with an order of their own " << templateKeysOwnOrder << "; pack records "
                 << packRecords << lines);
    CHECK(orders["entity"].records == 89782);
    CHECK(packRecords == 65011);
    CHECK(keys == 178);
    // one sequence per class: every key of one flag agrees with itself (59
    // entity classes, 7 map record classes, 110 pack classes); the unions over
    // the entity kinds and over the template classes do not
    CHECK(keysWithContradictions == 2);
    CHECK(orders["entity"].contradictions() == 2);
    CHECK(orders["template"].contradictions() == 152);
    CHECK(packKeys == 103);
    // the records of the packs: ascending ids with 19 and 1 last on the main
    // list classes, the effects, the actions and some namespace records; most
    // template classes keep an order of their own
    CHECK(packKeysAscendingButTail == 46);
    CHECK(templateKeys == 71);
    CHECK(templateKeysOwnOrder == 54);
    // the sequence of every entity family, as the code holds it
    for (const u8 kind : {u8{0}, u8{32}, u8{33}, u8{48}, u8{64}, u8{70}, u8{80}}) {
        const OrderStat& order = orders[str::format("entity kind {}", static_cast<int>(kind))];
        const std::vector<u32> sequence = order.sequence();
        const std::span<const u32> held = lab::entityFieldSequence(kind);
        INFO("kind " << static_cast<int>(kind));
        CHECK(order.contradictions() == 0);
        CHECK(std::vector<u32>(held.begin(), held.end()) == sequence);
    }
    CHECK(orders["entity kind 70"].descendingInside() == 3);
    CHECK(orders["entity kind 48"].descendingInside() == 2);
    CHECK(orders["entity kind 80"].descendingInside() == 0);
}
