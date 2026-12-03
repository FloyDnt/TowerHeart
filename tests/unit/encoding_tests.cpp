// Strings of the game files as UTF-8: the editor wrote names, labels and Lua
// sources in Windows-1252, the localisation tables in UTF-8, and everything a
// reader hands out is UTF-8. The census counts the strings of the installation
// that carry a byte above 0x7F, field by field, from the raw bytes.

#include "test_env.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/schema.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using namespace th::test;

TEST_CASE("valid UTF-8 passes unchanged and anything else is read as Windows-1252", "[core][strings]")
{
    CHECK(str::utf8FromFileBytes("") == "");
    CHECK(str::utf8FromFileBytes("Cam_1") == "Cam_1");
    // the localisation tables: already UTF-8
    CHECK(str::utf8FromFileBytes("Oberon\xE2\x80\x99s blade") == "Oberon\xE2\x80\x99s blade");
    CHECK(str::utf8FromFileBytes("caf\xC3\xA9") == "caf\xC3\xA9");
    // the editor strings: Windows-1252
    CHECK(str::utf8FromFileBytes("Oberon\x92s blade") == "Oberon\xE2\x80\x99s blade");
    CHECK(str::utf8FromFileBytes("\x80") == "\xE2\x82\xAC");
    CHECK(str::utf8FromFileBytes("\x85") == "\xE2\x80\xA6");
    CHECK(str::utf8FromFileBytes("\x93quoted\x94") == "\xE2\x80\x9Cquoted\xE2\x80\x9D");
    CHECK(str::utf8FromFileBytes("\x9F") == "\xC5\xB8");
    CHECK(str::utf8FromFileBytes("caf\xE9") == "caf\xC3\xA9");
    CHECK(str::utf8FromFileBytes("\xA0\xFF") == "\xC2\xA0\xC3\xBF");
    // the five bytes the code page leaves empty
    for (const char* empty : {"\x81", "\x8D", "\x8F", "\x90", "\x9D"}) {
        CHECK(str::utf8FromFileBytes(empty) == "\xEF\xBF\xBD");
    }
    // one bad byte turns the whole string to Windows-1252, the valid pair too
    CHECK(str::utf8FromFileBytes("\xC3\xA9\x92") == "\xC3\x83\xC2\xA9\xE2\x80\x99");
    // a second pass changes nothing
    for (const char* text : {"Oberon\x92s", "caf\xE9", "\x81\x8D", "plain"}) {
        const std::string once = str::utf8FromFileBytes(text);
        CHECK(str::isUtf8(once));
        CHECK(str::utf8FromFileBytes(once) == once);
    }
    // every single byte comes out as UTF-8
    for (int byte = 0; byte < 256; ++byte) {
        const std::string one(1, static_cast<char>(byte));
        CHECK(str::isUtf8(str::utf8FromFileBytes(one)));
    }
}

TEST_CASE("text goes back to Windows-1252 byte for byte, and a character the code page lacks is refused",
          "[core][strings]")
{
    // every byte the code page has a character for comes back from its text
    size_t mapped = 0;
    for (int byte = 0; byte < 256; ++byte) {
        const std::string one(1, static_cast<char>(byte));
        const std::string text = str::utf8FromFileBytes(one);
        Result<std::string> back = str::windows1252FromUtf8(text);
        if (byte == 0x81 || byte == 0x8D || byte == 0x8F || byte == 0x90 || byte == 0x9D) {
            CHECK_FALSE(back); // read as U+FFFD, which no byte stands for
            continue;
        }
        INFO(byte);
        REQUIRE(back);
        CHECK(*back == one);
        ++mapped;
    }
    CHECK(mapped == 251);
    Result<std::string> line = str::windows1252FromUtf8("Oberon\xE2\x80\x99s caf\xC3\xA9 \xE2\x82\xAC 5");
    REQUIRE(line);
    CHECK(*line == "Oberon\x92s caf\xE9 \x80 5");
    CHECK(str::windows1252FromUtf8("")->empty());

    Result<std::string> japanese = str::windows1252FromUtf8("New \xE6\x97\xA5");
    REQUIRE_FALSE(japanese);
    CHECK(japanese.error().message.find("U+65E5 at byte 4") != std::string::npos);
    CHECK_FALSE(str::windows1252FromUtf8("\xEF\xBF\xBD"));     // the replacement character
    CHECK_FALSE(str::windows1252FromUtf8("\xC2\x81"));         // a C1 control, not the byte 0x81
    CHECK_FALSE(str::windows1252FromUtf8("\xF0\x9F\x98\x80")); // outside the plane the code page covers
    CHECK_FALSE(str::windows1252FromUtf8("caf\xE9"));          // not UTF-8 at all
}

TEST_CASE("the byte order mark in front of a source is left out and nothing else is", "[core][strings]")
{
    CHECK(str::withoutUtf8ByteOrderMark("") == "");
    CHECK(str::withoutUtf8ByteOrderMark("local x = 1") == "local x = 1");
    // what a text editor may write at the head of a file
    CHECK(str::withoutUtf8ByteOrderMark("\xEF\xBB\xBFlocal x = 1") == "local x = 1");
    CHECK(str::withoutUtf8ByteOrderMark("\xEF\xBB\xBF") == "");
    // one mark is taken: a second one, or one further in, is text
    CHECK(str::withoutUtf8ByteOrderMark("\xEF\xBB\xBF\xEF\xBB\xBFx") == "\xEF\xBB\xBFx");
    CHECK(str::withoutUtf8ByteOrderMark("x\xEF\xBB\xBF") == "x\xEF\xBB\xBF");
    // a cut mark is none
    CHECK(str::withoutUtf8ByteOrderMark("\xEF\xBB") == "\xEF\xBB");
    // behind the mark a source is read as one without it: with the mark kept these bytes are not UTF-8 and the
    // mark itself would be read as three characters of Windows-1252
    const std::string_view marked = "\xEF\xBB\xBFOberon\x92s blade";
    CHECK(str::utf8FromFileBytes(str::withoutUtf8ByteOrderMark(marked)) == "Oberon\xE2\x80\x99s blade");
    CHECK(str::utf8FromFileBytes(marked) == "\xC3\xAF\xC2\xBB\xC2\xBFOberon\xE2\x80\x99s blade");
}

TEST_CASE("the UTF-8 check refuses cut, overlong and out of range sequences", "[core][strings]")
{
    CHECK(str::isUtf8(""));
    CHECK(str::isUtf8("ascii"));
    CHECK(str::isUtf8("\xC2\xA0"));
    CHECK(str::isUtf8("\xE2\x80\x99"));
    CHECK(str::isUtf8("\xF0\x9F\x98\x80"));
    CHECK(str::isUtf8("\xF4\x8F\xBF\xBF")); // U+10FFFF
    CHECK_FALSE(str::isUtf8("\x92"));
    CHECK_FALSE(str::isUtf8("\xC2"));             // cut
    CHECK_FALSE(str::isUtf8("\xE2\x80"));         // cut
    CHECK_FALSE(str::isUtf8("\xC0\xAF"));         // overlong
    CHECK_FALSE(str::isUtf8("\xE0\x80\xAF"));     // overlong
    CHECK_FALSE(str::isUtf8("\xED\xA0\x80"));     // surrogate
    CHECK_FALSE(str::isUtf8("\xF4\x90\x80\x80")); // above U+10FFFF
    CHECK_FALSE(str::isUtf8("\xF5\x80\x80\x80")); // no such lead byte
    CHECK_FALSE(str::isUtf8("\xE2\x28\xA1"));     // a continuation byte missing
    CHECK_FALSE(str::isUtf8(std::string_view("\xE2\x80\x99", 2)));

    CHECK(str::utf8Sanitized("ok") == "ok");
    CHECK(str::utf8Sanitized("a\x92z") == "a\xEF\xBF\xBDz");
    CHECK(str::utf8Sanitized("\xE2\x80") == "\xEF\xBF\xBD\xEF\xBF\xBD");
    CHECK(str::utf8Sanitized("\xE2\x80\x99") == "\xE2\x80\x99");
}

#ifdef NDEBUG
// A debug build stops on the assert of the writer instead.
TEST_CASE("the JSON writer replaces bytes that are not UTF-8", "[core][json]")
{
    json::Value doc = json::Value::object();
    doc.set("label", json::Value(std::string("Oberon\x92s")));
    const std::string text = json::stringify(doc, false);
    CHECK(str::isUtf8(text));
    CHECK(text == "{\"label\":\"Oberon\xEF\xBF\xBDs\"}");
}
#endif

TEST_CASE("a record with a Windows-1252 name is found by the same name read elsewhere", "[container][strings]")
{
    // chunk and name as the editor wrote them: "[CAFÉ]OBJ\1", "Oberon's blade"
    // with the right single quote
    const std::string_view chunk = "[CAF\xC9]OBJ\\1";
    const std::string_view name = "Oberon\x92s blade";

    ByteWriter record;
    const std::array<u8, 4> flag{75, 0, 65, 0};
    record.bytes(flag.data(), flag.size());
    record.bytes(ListBuilder().add(20, chunk).add(21, name).build());
    ListBuilder records;
    records.add(0, record.buffer());
    ListBuilder item26;
    item26.addList(1, records);
    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);
    // a reference to the record the way a map or another record stores one
    const Bytes reference = ListBuilder().add(20, chunk).add(21, name).build();

    ByteWriter pack;
    pack.fixedString("RPK", 4);
    pack.u16v(6);
    pack.u16v(70);
    pack.u32v(1);
    pack.u32v(0);
    pack.fixedString("Caf\xE9 Pack", container::PackHeader::kTitleSize);
    pack.bytes(top.build());
    Result<container::Pack> opened = container::Pack::fromMemory(pack.take());
    REQUIRE(opened);
    CHECK(opened->header().title == "Caf\xC3\xA9 Pack");

    // the key of the lookup comes from a second reader of other bytes
    const std::optional<container::List> list = container::parseList(reference, Span{0, reference.size()});
    REQUIRE(list);
    const std::string wanted = container::readLengthString(reference, *list->find(20));
    CHECK(wanted == "[CAF\xC3\x89]OBJ\\1");
    const container::AssetRecord* found = opened->findRecord(wanted);
    REQUIRE(found != nullptr);
    CHECK(found->chunk == wanted);
    CHECK(found->name == "Oberon\xE2\x80\x99s blade");
    CHECK(found->name == container::readLengthString(reference, *list->find(21)));
    // a key typed as UTF-8 on the command line resolves the same record
    CHECK(opened->findRecord("[CAF\xC3\x89]OBJ\\1") == found);
}

TEST_CASE("the cutscene labels with a right single quote reach JSON as UTF-8", "[encoding][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::pair<const char*, const char*> scenes[] = {
        {"Maps/domain_02/Main Domain/ElfMain.omp", "B2_CS1_OBERON_INTRO"},
        {"Maps/domain_05/Main Domain/WarriorMain.omp", "F2_CS1_JEWELSTATUE"},
    };
    for (const auto& [file, scene] : scenes) {
        INFO(file << " " << scene);
        Result<map::Map> loaded = map::loadMap(root / file);
        REQUIRE(loaded);
        const map::CutsceneBody* body = exporter::findCutsceneBody(*loaded, scene);
        REQUIRE(body != nullptr);
        // what `thcli cutscene --json` writes of each event: the strings the
        // map hands out, written and read back by the JSON code
        json::Value events = json::Value::array();
        for (const map::CutsceneTrack& track : body->tracks) {
            for (const map::CutsceneEvent& event : track.events) {
                json::Value item = json::Value::object();
                item.set("label", event.name);
                item.set("actor", event.actor);
                item.set("subject", event.subject);
                item.set("source", event.script.source);
                events.push(std::move(item));
            }
        }
        const std::string text = json::stringify(events);
        CHECK(str::isUtf8(text));
        Result<json::Value> parsed = json::parse(text);
        REQUIRE(parsed);
        size_t quoted = 0;
        for (const json::Value& item : parsed->asArray()) {
            const std::string& label = item.get("label").asString();
            CHECK(str::isUtf8(label));
            CHECK(label.find("\xEF\xBF\xBD") == std::string::npos);
            quoted += label.find("\xE2\x80\x99") != std::string::npos ? 1 : 0;
        }
        CHECK(quoted == 1);
    }
}

namespace {

/// How a field holds its text: `i32 length` + bytes, `i32 count` and that
/// many such strings, or bytes whose size another field gives (the XML text
/// of a pack, 28/12 beside the size in 28/11).
enum class Shape
{
    Single,
    Several,
    Raw
};

/// How the strings of one field of the census split.
struct Tally
{
    size_t strings = 0;
    size_t high = 0;   // carry a byte above 0x7F
    size_t utf8 = 0;   // of those, valid UTF-8
    size_t cp1252 = 0; // of those, not UTF-8: Windows-1252
    std::string example;
    std::set<std::string> files; // the files the strings with a byte above 0x7F lie in
};

/// The census of the strings with a byte above 0x7F. Every string is read
/// from the raw bytes of its field and counted once, by its offset in its
/// file, whichever walk reaches it first.
class Census
{
public:
    /// The console packs store every number big endian, string lengths too.
    void setFile(size_t index, const std::filesystem::path& path, bool bigEndian = false)
    {
        m_file = index;
        m_fileName = file::toUtf8(path.filename());
        m_bigEndian = bigEndian;
    }

    void add(const std::string& key, std::string_view raw)
    {
        while (!raw.empty() && raw.back() == '\0') {
            raw.remove_suffix(1);
        }
        Tally& tally = m_tallies[key];
        ++tally.strings;
        bool high = false;
        for (const char c : raw) {
            high = high || static_cast<u8>(c) >= 0x80;
        }
        if (!high) {
            return;
        }
        ++tally.high;
        if (str::isUtf8(raw)) {
            ++tally.utf8;
        } else {
            ++tally.cp1252;
            for (const char c : raw) {
                if (static_cast<u8>(c) >= 0x80) {
                    m_windows1252Bytes.insert(static_cast<u8>(c));
                }
            }
        }
        tally.files.insert(m_fileName);
        if (tally.example.empty()) {
            tally.example = str::utf8FromFileBytes(raw.substr(0, 80));
            for (char& c : tally.example) {
                c = c == '\r' || c == '\n' || c == '|' ? ' ' : c;
            }
        }
    }

    /// A field the schema types `string` or `strings`, read off its entry.
    /// Bytes that do not have the shape (a walk that reaches a field of the
    /// same id in a list of another kind) are counted apart.
    void addField(ByteSpan file, const std::string& key, const container::Entry& entry, Shape shape)
    {
        if (!m_seen.insert({m_file, entry.offset()}).second) {
            return;
        }
        if (shape == Shape::Raw) {
            if (entry.data.end <= file.size()) {
                add(key, asText(file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()))));
            }
            return;
        }
        std::vector<std::string_view> strings;
        if (!readStrings(file, entry, shape == Shape::Several, m_bigEndian, strings)) {
            ++m_misshapen[key];
            return;
        }
        for (const std::string_view text : strings) {
            add(key, text);
        }
    }

    /// `i32 length` + bytes filling the entry, or `i32 count` and that many
    /// such strings filling it.
    static bool readStrings(ByteSpan file, const container::Entry& entry, bool several, bool bigEndian,
                            std::vector<std::string_view>& out)
    {
        if (entry.data.end > file.size() || entry.size() < 4) {
            return false;
        }
        const ByteSpan bytes = file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
        size_t at = 0;
        const auto i32At = [&](size_t offset) {
            i32 value = 0;
            std::memcpy(&value, bytes.data() + offset, 4);
            if (bigEndian) {
                const auto u = static_cast<u32>(value);
                value = static_cast<i32>((u >> 24) | ((u >> 8) & 0xFF00U) | ((u << 8) & 0xFF0000U) | (u << 24));
            }
            return value;
        };
        i32 count = 1;
        if (several) {
            count = i32At(0);
            at = 4;
            if (count < 0) {
                return false;
            }
        }
        for (i32 i = 0; i < count; ++i) {
            if (bytes.size() - at < 4) {
                return false;
            }
            const i32 length = i32At(at);
            at += 4;
            if (length < 0 || static_cast<size_t>(length) > bytes.size() - at) {
                return false;
            }
            out.push_back(asText(bytes.subspan(at, static_cast<size_t>(length))));
            at += static_cast<size_t>(length);
        }
        return at == bytes.size();
    }

    [[nodiscard]] const std::map<std::string, Tally>& tallies() const { return m_tallies; }
    [[nodiscard]] const std::map<std::string, size_t>& misshapen() const { return m_misshapen; }
    /// The bytes above 0x7F the strings that are not UTF-8 hold.
    [[nodiscard]] const std::set<u8>& windows1252Bytes() const { return m_windows1252Bytes; }

private:
    std::map<std::string, Tally> m_tallies;
    std::set<std::pair<size_t, u64>> m_seen;
    size_t m_file = 0;
    std::string m_fileName;
    bool m_bigEndian = false;
    std::map<std::string, size_t> m_misshapen;
    std::set<u8> m_windows1252Bytes;
};

void visitSchema(Census& census, ByteSpan file, const std::string& scope, const lab::ClassSchema& root,
                 const container::List& list)
{
    lab::visitFields(file, root, list,
                     [&](const lab::ClassSchema& schema, const lab::FieldEntry& field, const container::Entry& entry) {
                         if (field.type != lab::FieldType::String && field.type != lab::FieldType::Strings) {
                             return;
                         }
                         Shape shape = field.type == lab::FieldType::Strings ? Shape::Several : Shape::Single;
                         // the text blocks of item 28 and of the string tables of the
                         // system pack fill their field with no length in front
                         if (lab::codecOf(schema, field).textBlock) {
                             shape = Shape::Raw;
                         }
                         census.addField(file,
                                         scope + " " + std::string(schema.name) + "." + std::string(field.name) + " (" +
                                             std::string(field.path) + ")",
                                         entry, shape);
                     });
}

/// Whether the byte code stores `raw` as a string: `u32 size` counting the
/// NUL, the bytes, the NUL.
bool storesString(ByteSpan code, std::string_view raw)
{
    std::string stored(4, '\0');
    const auto size = static_cast<u32>(raw.size() + 1);
    std::memcpy(stored.data(), &size, 4);
    stored += raw;
    stored += '\0';
    return asText(code).find(stored) != std::string_view::npos;
}

/// The bytes the compiler of the game read for `utf8`: the Windows-1252 form,
/// or the text itself when the code page lacks one of its characters.
std::string windows1252Of(std::string_view utf8)
{
    Result<std::string> bytes = str::windows1252FromUtf8(utf8);
    return bytes ? std::move(*bytes) : std::string(utf8);
}

/// The parser hands the constants out as UTF-8; the census wants the bytes
/// the chunk stores, which are the Windows-1252 form when the chunk holds
/// that and the text itself otherwise.
void addConstants(Census& census, const std::string& key, ByteSpan code, const script::LuaFunction& function)
{
    for (const script::LuaConstant& constant : function.constants) {
        if (constant.type != script::LuaType::String) {
            continue;
        }
        const std::string raw = windows1252Of(constant.string);
        census.add(key, raw != constant.string && storesString(code, raw) ? raw : constant.string);
    }
    for (const script::LuaFunction& child : function.children) {
        addConstants(census, key, code, child);
    }
}

/// The string constants of every chunk the bytes hold.
void addChunks(Census& census, const std::string& key, ByteSpan bytes)
{
    for (const Span& found : script::findChunks(bytes)) {
        const ByteSpan code = bytes.subspan(static_cast<size_t>(found.offset));
        Result<script::LuaChunk> chunk = script::parseChunk(code);
        if (chunk) {
            addConstants(census, key, code.first(std::min<size_t>(code.size(), chunk->size)), chunk->main);
        }
    }
}

/// The source a record keeps beside each chunk, and the constants of the chunk.
void addRecordScripts(Census& census, ByteSpan record)
{
    for (const project::RecordChunk& chunk : project::recordChunks(record)) {
        if (!chunk.storedSpan.empty()) {
            const container::Entry entry{21, chunk.storedSpan};
            std::vector<std::string_view> lines;
            if (Census::readStrings(record, entry, true, false, lines)) {
                for (const std::string_view line : lines) {
                    census.add("pack lua.source", line);
                }
            }
        }
        const ByteSpan code = record.subspan(static_cast<size_t>(chunk.span.offset));
        Result<script::LuaChunk> parsed = script::parseChunk(code);
        if (parsed) {
            addConstants(census, "pack lua.constants", code.first(std::min<size_t>(code.size(), parsed->size)),
                         parsed->main);
        }
    }
}

} // namespace

TEST_CASE("census of the strings of the installation that are not ASCII", "[encoding][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    std::map<std::filesystem::path, std::vector<const project::AssetEntry*>> recordsByFile;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (!asset.chunk.empty()) {
            recordsByFile[asset.file].push_back(&asset);
        }
    }

    std::vector<std::filesystem::path> packs;
    std::vector<std::filesystem::path> maps;
    std::vector<std::filesystem::path> bareLists;
    std::vector<std::filesystem::path> luaFiles;
    std::set<std::filesystem::path> consolePacks;
    std::vector<std::filesystem::path> textFiles;
    for (const auto& item : std::filesystem::recursive_directory_iterator(root)) {
        if (!item.is_regular_file()) {
            continue;
        }
        if (str::iequals(file::extension(item.path()), "8ld")) {
            textFiles.push_back(item.path());
            continue;
        }
        Bytes head(512);
        std::ifstream in(item.path(), std::ios::binary);
        in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
        head.resize(static_cast<size_t>(in.gcount()));
        switch (container::detectFileKind(head, item.file_size())) {
        case container::FileKind::ResourcePack: packs.push_back(item.path()); break;
        case container::FileKind::PackedPack:
            packs.push_back(item.path());
            consolePacks.insert(item.path());
            break;
        case container::FileKind::MapFile: maps.push_back(item.path()); break;
        case container::FileKind::BareList: bareLists.push_back(item.path()); break;
        case container::FileKind::LuaBytecode: luaFiles.push_back(item.path()); break;
        default: break;
        }
    }
    CHECK(packs.size() == 204); // 192 packs, the five diffuse2..6.clr stubs, seven console packs
    CHECK(maps.size() == 37);
    CHECK(bareLists.size() == 2);
    CHECK(luaFiles.size() == 20);
    CHECK(textFiles.size() == 110);

    Census census;
    size_t fileIndex = 0;
    for (const std::filesystem::path& path : packs) {
        census.setFile(fileIndex++, path, consolePacks.count(path) != 0);
        Result<container::Pack> pack = container::Pack::open(path);
        REQUIRE(pack);
        const ByteSpan bytes = pack->bytes();
        const ByteSpan title = bytes.subspan(container::PackHeader::kTitleOffset, container::PackHeader::kTitleSize);
        census.add("pack header.title", asText(title.subspan(0, asText(title).find('\0'))));
        visitSchema(census, bytes, "pack", *lab::classSchema("pack"), pack->topList());
        if (path.filename() == "System.psp") {
            // the string tables the system pack keeps beside its item 28 among them
            visitSchema(census, bytes, "pack", *lab::classSchema("systemTables"), pack->topList());
            for (const project::PackScriptRecord& record : project::packScriptRecords(*pack)) {
                addRecordScripts(census, bytes.subspan(static_cast<size_t>(record.span.offset),
                                                       static_cast<size_t>(record.span.size())));
            }
        }
        const auto records = recordsByFile.find(path);
        if (records == recordsByFile.end()) {
            continue;
        }
        for (const project::AssetEntry* asset : records->second) {
            if (asset->offset + asset->size > bytes.size()) {
                continue;
            }
            const Span span{asset->offset, asset->offset + asset->size};
            addRecordScripts(census, bytes.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size())));
            const lab::ClassSchema* schema = lab::classSchema(asset->flag, lab::Scope::Pack);
            if (schema == nullptr || !schema->outer.empty()) {
                continue;
            }
            std::optional<container::Record> record = container::parseRecord(bytes, span);
            if (record) {
                visitSchema(census, bytes, "pack", *schema, record->list);
            }
        }
    }

    for (const std::filesystem::path& path : maps) {
        census.setFile(fileIndex++, path);
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<u64> main = map::mainListOffset(bytes);
        REQUIRE(main);
        std::optional<container::List> list = container::parseList(bytes, Span{*main, bytes.size()});
        REQUIRE(list);
        visitSchema(census, bytes, "map", *lab::classSchema("map"), *list);
        std::optional<container::List> header = container::parseList(bytes, Span{0x2B, *main});
        REQUIRE(header);
        visitSchema(census, bytes, "map", *lab::classSchema("mapHeader"), *header);
        addChunks(census, "map lua.constants", bytes);
    }

    for (const std::filesystem::path& path : bareLists) {
        census.setFile(fileIndex++, path);
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        const lab::ClassSchema* schema = lab::fileSchema(container::FileKind::BareList, file::extension(path));
        REQUIRE(schema != nullptr);
        std::optional<container::List> list = container::parseList(bytes, Span{0, bytes.size()});
        REQUIRE(list);
        visitSchema(census, bytes, "loose", *schema, *list);
    }
    for (const std::filesystem::path& path : textFiles) {
        census.setFile(fileIndex++, path);
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        Result<Bytes> plain = text::decrypt8ld(ByteSpan(*data));
        REQUIRE(plain);
        census.add("loose 8ld.text", asText(ByteSpan(*plain)));
    }
    for (const std::filesystem::path& path : luaFiles) {
        census.setFile(fileIndex++, path);
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        addChunks(census, "loose lua.constants", ByteSpan(*data));
    }

    Tally total;
    for (const auto& [key, tally] : census.tallies()) {
        total.strings += tally.strings;
        total.high += tally.high;
        total.utf8 += tally.utf8;
        total.cp1252 += tally.cp1252;
    }
    if (const char* out = std::getenv("TH_CENSUS_OUT")) {
        std::ofstream report(out, std::ios::binary);
        report << "| field | strings | non-ASCII | valid UTF-8 | Windows-1252 | files | example |\n"
               << "|---|---|---|---|---|---|---|\n";
        for (const auto& [key, tally] : census.tallies()) {
            if (tally.high != 0) {
                report << "| " << key << " | " << tally.strings << " | " << tally.high << " | " << tally.utf8 << " | "
                       << tally.cp1252 << " | ";
                for (const std::string& name : tally.files) {
                    report << name << (name == *tally.files.rbegin() ? "" : ", ");
                }
                report << " | " << tally.example << " |\n";
            }
        }
        report << "| total | " << total.strings << " | " << total.high << " | " << total.utf8 << " | " << total.cp1252
               << " | |\n";
        for (const auto& [key, count] : census.misshapen()) {
            report << "misshapen " << key << ": " << count << "\n";
        }
    }
    // a piece's cell (60, three int32) is no string, though 20 of 29 814 read as one; 13.9a named five source paths of
    // System.psp (82-85, 90 field 10), 13.9b its domains (27), sub maps (30), story variables (12), the sets of 60/51
    // (34), the multiplayer maps (1), quests-1 the 88 source lines of the 28 OnCompleted scripts (48/21), scripts-2
    // the 2 386 lines of the 390 conditions of the spawners (20/25/21 of a line): all ASCII
    CHECK(total.strings == 516496);
    CHECK(total.high == 74);
    CHECK(total.utf8 == 50);
    CHECK(total.cp1252 == 24);
    // the localisation tables are UTF-8; every other string with a byte above
    // 0x7F was typed in the editor and is Windows-1252, none of them valid
    // UTF-8 by accident
    const std::map<std::string, Tally>& tallies = census.tallies();
    for (const auto& [key, tally] : tallies) {
        INFO(key);
        if (key.find(".text") != std::string::npos || key.find("Text (") != std::string::npos) {
            CHECK(tally.cp1252 == 0);
        } else {
            CHECK(tally.utf8 == 0);
        }
    }
    CHECK(tallies.at("loose 8ld.text").utf8 == 42);
    CHECK(tallies.at("pack pack.text (28/12)").utf8 == 3);
    CHECK(tallies.at("map cutsceneDialogue.name (21)").cp1252 == 2);
    CHECK(tallies.at("map mapScript.source (30/21)").cp1252 == 20);
    CHECK(tallies.at("map lua.constants").cp1252 == 1);
    CHECK(tallies.at("pack lua.source").cp1252 == 1);
    // all of them for one character, the right single quote
    CHECK(census.windows1252Bytes() == std::set<u8>{0x92});
    // field 60 of an entity holds a vector unless the entity is a logic one;
    // the 29 794 other cells of the structure pieces left this count
    CHECK(census.misshapen().size() == 1);
    CHECK(census.misshapen().at("map entity.displayName (60)") == 5476);
}
