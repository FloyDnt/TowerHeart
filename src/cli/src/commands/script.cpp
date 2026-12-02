#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// One chunk to show, with what the file keeps beside it.
struct ScriptTarget
{
    std::string name;   // script name, record chunk, the name of a chunk of a map, or the file name
    std::string title;  // display name of the record, when it carries one
    std::string source; // Lua source, kept by the maps and the records of the system pack
    ByteSpan bytecode;  // empty for a condition, which keeps its source alone
    /// A chunk of a map named by a walk: its kind and the walk; empty for the others.
    std::string kind;
    std::string selector;
    bool sourceOnly = false; // a condition of a line of a spawner
};

/// A purely numeric argument addresses a chunk by its number.
std::optional<u64> asIndex(const std::string& text)
{
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return std::nullopt;
    }
    try {
        return std::stoull(text);
    } catch (...) {
        return std::nullopt;
    }
}

/// Every chunk of `bytes` found by its signature, under one name.
void addRecordChunks(ByteSpan bytes, const std::string& name, const std::string& title, std::vector<ScriptTarget>& out)
{
    for (const Span& span : script::findChunks(bytes)) {
        ScriptTarget target;
        target.name = name;
        target.title = title;
        target.bytecode = bytes.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
        out.push_back(target);
    }
}

u64 constantCount(const script::LuaFunction& function)
{
    u64 total = function.constants.size();
    for (const script::LuaFunction& child : function.children) {
        total += constantCount(child);
    }
    return total;
}

/// The file the command reads and the chunks it shows; the chunks are spans
/// into the bytes of the file, which outlive them.
struct ScriptFile
{
    std::filesystem::path path;
    std::shared_ptr<const Bytes> data;
    container::FileKind kind = container::FileKind::Unknown;
    std::vector<ScriptTarget> targets;
    std::unique_ptr<container::Pack> pack;
};

ScriptTarget targetOf(ByteSpan bytes, const lab::FileScript& script)
{
    ScriptTarget target;
    target.name = script.name;
    target.title = script.title;
    target.source = script.stored.value_or(std::string());
    target.bytecode =
        bytes.subspan(static_cast<size_t>(script.bytecode.offset), static_cast<size_t>(script.bytecode.size()));
    if (lab::namedByWalk(script.place)) {
        target.kind = lab::scriptPlaceName(script.place);
        target.selector = script.selector;
    }
    target.sourceOnly = script.place == lab::ScriptPlace::EntityCondition;
    return target;
}

/// The chunks of the map the name names: a record of item 25 by its name or
/// its number, any other chunk by the walk to its block. Returns the exit
/// code of a failure, or -1.
int addMapScripts(ScriptFile& input, const std::string& wanted)
{
    Result<lab::EditableFile> file = lab::openEditable(input.data, file::extension(input.path));
    if (!file) {
        return fail(file.error().message);
    }
    Result<std::vector<lab::FileScript>> named = lab::scriptsNamed(*file, wanted);
    if (!named) {
        return fail(named.error().message);
    }
    for (const lab::FileScript& script : *named) {
        input.targets.push_back(targetOf(*input.data, script));
    }
    return -1;
}

/// Adds the chunks of the campaign record of the system pack the name asks for, when there is one.
void addCampaignRecordScripts(ScriptFile& input, const std::string& wanted)
{
    // a campaign record of the system pack carries no chunk of its own: it
    // is named by the field path that reaches it, or by its own name
    if (const std::optional<project::PackScriptRecord> at = project::findPackScriptRecord(*input.pack, wanted)) {
        const ByteSpan record =
            input.pack->bytes().subspan(static_cast<size_t>(at->span.offset), static_cast<size_t>(at->span.size()));
        for (const project::RecordChunk& held : project::recordChunks(record)) {
            ScriptTarget target;
            target.name = at->name.empty() ? at->path : at->name;
            target.source = held.stored;
            target.bytecode =
                record.subspan(static_cast<size_t>(held.span.offset), static_cast<size_t>(held.span.size()));
            input.targets.push_back(target);
        }
    }
}

/// Adds the chunks of every record of the pack the name asks for; returns the exit code of a failure, or -1.
int addPackScripts(ScriptFile& input, const std::string& wanted)
{
    Result<container::Pack> opened = container::Pack::open(input.path);
    if (!opened) {
        return fail(opened.error().message);
    }
    input.pack = std::make_unique<container::Pack>(std::move(*opened));
    for (const container::Entry& item : input.pack->topList().entries) {
        for (const container::AssetRecord& record : input.pack->recordsOf(item.id)) {
            if (matches(record.chunk, wanted) || matches(record.name, wanted)) {
                addRecordChunks(input.pack->recordBytes(record), record.chunk, record.name, input.targets);
            }
        }
    }
    addCampaignRecordScripts(input, wanted);
    return -1;
}

/// The chunk of a file of no list the number names among the chunks of its bytes.
void addLooseScript(ScriptFile& input, const std::string& wanted)
{
    std::vector<ScriptTarget> all;
    addRecordChunks(*input.data, file::toUtf8(input.path.filename()), {}, all);
    if (const std::optional<u64> index = asIndex(wanted); index && *index < all.size()) {
        input.targets.push_back(all[static_cast<size_t>(*index)]);
    }
}

/// Prints the numbered lines of a source text under a title.
void printSource(const std::string& title, std::string text)
{
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    const std::vector<std::string> lines = str::split(text, '\n');
    line("");
    line("{} ({} lines):", title, lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string number = std::to_string(i + 1);
        number.insert(0, number.size() < 5 ? 5 - number.size() : 0, ' ');
        line("{}  {}", number, lines[i]);
    }
}

/// One target parsed, with its listing and the source decompiled from it.
struct ListedScript
{
    const ScriptTarget& target;
    const script::LuaChunk& chunk;
    const std::string& listing;
    const Result<std::string>& decompiled;
};

/// The kind and the walk of a chunk named by one, as members of `item`.
void addWalkMembers(json::Value& item, const ScriptTarget& target)
{
    if (!target.selector.empty()) {
        item.set("kind", target.kind);
        item.set("selector", target.selector);
    }
}

/// The counts, the listing and both sources of one script as a JSON object.
json::Value scriptJson(const ListedScript& listed)
{
    const script::LuaChunk& chunk = listed.chunk;
    const Result<std::string>& decompiled = listed.decompiled;
    json::Value item = json::Value::object();
    item.set("name", listed.target.name);
    item.set("title", listed.target.title);
    addWalkMembers(item, listed.target);
    item.set("bytecodeBytes", chunk.size);
    item.set("functions", chunk.main.functionCount());
    item.set("instructions", instructionCount(chunk.main));
    item.set("constants", constantCount(chunk.main));
    item.set("listing", listed.listing);
    item.set("source", listed.target.source);
    item.set("decompiled", decompiled ? *decompiled : std::string());
    if (!decompiled) {
        item.set("decompileError", decompiled.error().message);
    }
    return item;
}

/// The name of a script, its title or, for a chunk named by a walk, its kind.
std::string headerName(const ScriptTarget& target)
{
    if (!target.kind.empty()) {
        return target.name + "  (" + target.kind + ")";
    }
    return target.name + (target.title.empty() ? "" : "  (" + target.title + ")");
}

/// Prints the file, the name and the counts of one script.
void printScriptHeader(const std::filesystem::path& path, const ListedScript& listed)
{
    const ScriptTarget& target = listed.target;
    const script::LuaChunk& chunk = listed.chunk;
    line("file       : {}", file::toUtf8(path));
    line("script     : {}", headerName(target));
    if (!target.selector.empty()) {
        line("selector   : {}", target.selector);
    }
    line("byte code  : {} bytes, functions {}, instructions {}, constants {}", chunk.size, chunk.main.functionCount(),
         instructionCount(chunk.main), constantCount(chunk.main));
}

/// Prints the decompiled source of one script, or why it failed, and the stored source when there is one.
void printScriptSources(const ListedScript& listed)
{
    if (listed.decompiled) {
        printSource("decompiled source", *listed.decompiled);
    } else {
        line("");
        line("decompiled : {}", listed.decompiled.error().message);
    }
    if (!listed.target.source.empty()) {
        printSource("stored source", listed.target.source);
    }
}

/// Prints the byte code listing of one script and its stored source when there is one.
void printScriptListing(const ListedScript& listed)
{
    line("");
    print(listed.listing);
    if (!listed.target.source.empty()) {
        printSource("source", listed.target.source);
    }
}

/// A condition: the file keeps its source alone and no byte code; whether the
/// source compiles is said, since the game compiles it.
std::string conditionNote(const ScriptTarget& target)
{
    const script::Compiled compiled = script::compile(target.source);
    return compiled
               ? str::format("none kept: the file keeps the source alone, which compiles to {} bytes", compiled->size())
               : "none kept: the file keeps the source alone, which is no Lua: " + compiled.error->text();
}

json::Value conditionJson(const ScriptTarget& target)
{
    json::Value item = json::Value::object();
    item.set("name", target.name);
    item.set("title", target.title);
    addWalkMembers(item, target);
    item.set("sourceOnly", true);
    item.set("bytecode", conditionNote(target));
    item.set("source", target.source);
    return item;
}

void printCondition(const std::filesystem::path& path, const ScriptTarget& target)
{
    line("file       : {}", file::toUtf8(path));
    line("script     : {}", headerName(target));
    line("selector   : {}", target.selector);
    line("byte code  : {}", conditionNote(target));
    printSource("source", target.source);
}

/// One target as text or into the JSON array; returns the exit code of a failure, or -1.
int showTarget(const Args& args, const ScriptFile& input, const ScriptTarget& target, json::Value& scripts)
{
    if (target.sourceOnly) {
        if (args.has("json")) {
            scripts.push(conditionJson(target));
        } else {
            printCondition(input.path, target);
        }
        return -1;
    }
    Result<script::LuaChunk> chunk = script::parseChunk(target.bytecode);
    if (!chunk) {
        return fail(target.name + ": " + chunk.error().message);
    }
    const std::string listing = script::disassemble(*chunk);
    // The source rebuilt from the byte code: on a map it stands beside the
    // stored one, in a pack or the quest file it is the only one.
    const Result<std::string> decompiled = script::decompile(*chunk);
    const ListedScript listed{target, *chunk, listing, decompiled};
    if (args.has("json")) {
        scripts.push(scriptJson(listed));
        return -1;
    }
    printScriptHeader(input.path, listed);
    if (args.has("source")) {
        printScriptSources(listed);
    } else {
        printScriptListing(listed);
    }
    return -1;
}

/// Prints every target as text, or all of them as one JSON object; returns the exit code of the command.
int listScripts(const Args& args, const ScriptFile& input)
{
    json::Value scripts = json::Value::array();
    for (size_t i = 0; i < input.targets.size(); ++i) {
        if (i != 0 && !args.has("json")) {
            line("");
        }
        if (const int code = showTarget(args, input, input.targets[i], scripts); code >= 0) {
            return code;
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(input.path));
        out.set("scripts", std::move(scripts));
        printJson(out);
    }
    return 0;
}

/// The file of a line read whole; returns the exit code of a failure, or -1.
int readScriptFile(const Args& args, ScriptFile& input)
{
    input.path = file::fromUtf8(args.positional[0]);
    Result<Bytes> data = file::readAll(input.path);
    if (!data) {
        return fail(data.error().message);
    }
    input.data = std::make_shared<const Bytes>(std::move(*data));
    input.kind = container::detectFileKind(*input.data, input.data->size());
    return -1;
}

/// thcli script <file> <name>: the chunks the name names, a record of item 25
/// by its name or number, any other chunk of a map by the walk to its block,
/// a record of a pack by its chunk or name, a campaign record by its path, a
/// chunk of any other file by its number among the chunks of its bytes.
int showScripts(const Args& args)
{
    ScriptFile input;
    if (const int code = readScriptFile(args, input); code >= 0) {
        return code;
    }
    const std::string& wanted = args.positional[1];
    int code = -1;
    if (input.kind == container::FileKind::MapFile) {
        code = addMapScripts(input, wanted);
    } else if (input.kind == container::FileKind::ResourcePack) {
        code = addPackScripts(input, wanted);
    } else {
        addLooseScript(input, wanted);
    }
    if (code >= 0) {
        return code;
    }
    if (input.targets.empty()) {
        return fail("no such script: " + wanted);
    }
    return listScripts(args, input);
}

/// One chunk of the listing of a file.
struct ListedChunk
{
    std::string name;
    std::string title;
    std::string kind;
    std::string selector;
    std::optional<size_t> lines;
    u64 bytes = 0;
};

/// Every chunk of the file: of a map or a pack as lab::scriptsOf() lists
/// them, of any other file every chunk of its bytes by its number.
Result<std::vector<ListedChunk>> chunksOfFile(const ScriptFile& input)
{
    std::vector<ListedChunk> out;
    if (input.kind != container::FileKind::MapFile && input.kind != container::FileKind::ResourcePack) {
        const std::vector<Span> spans = script::findChunks(*input.data);
        for (size_t i = 0; i < spans.size(); ++i) {
            out.push_back(ListedChunk{
                file::toUtf8(input.path.filename()), {}, "chunk", std::to_string(i), std::nullopt, spans[i].size()});
        }
        return out;
    }
    Result<lab::EditableFile> file = lab::openEditable(input.data, file::extension(input.path));
    if (!file) {
        return file.error();
    }
    for (const lab::FileScript& script : lab::scriptsOf(*file)) {
        std::optional<size_t> lines;
        if (script.stored) {
            lines = lab::sourceLines(*script.stored).size();
        }
        out.push_back(ListedChunk{script.name, script.title, lab::scriptPlaceName(script.place), script.selector, lines,
                                  script.bytecode.size()});
    }
    return out;
}

json::Value listingJson(const ScriptFile& input, const std::vector<ListedChunk>& chunks)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(input.path));
    json::Value array = json::Value::array();
    json::Value byKind = json::Value::object();
    std::map<std::string, u64> kinds;
    for (const ListedChunk& chunk : chunks) {
        json::Value one = json::Value::object();
        one.set("name", chunk.name);
        one.set("title", chunk.title);
        one.set("kind", chunk.kind);
        one.set("selector", chunk.selector);
        one.set("lines", chunk.lines ? json::Value(static_cast<u64>(*chunk.lines)) : json::Value());
        one.set("bytecodeBytes", chunk.bytes);
        array.push(std::move(one));
        kinds[chunk.kind] += 1;
    }
    for (const auto& [kind, count] : kinds) {
        byKind.set(kind, count);
    }
    doc.set("chunks", std::move(array));
    doc.set("byKind", std::move(byKind));
    return doc;
}

void printListing(const ScriptFile& input, const std::vector<ListedChunk>& chunks)
{
    line("file       : {}", file::toUtf8(input.path));
    line("chunks     : {}", chunks.size());
    for (const ListedChunk& chunk : chunks) {
        const std::string lines = chunk.lines ? std::to_string(*chunk.lines) + " lines" : std::string("no source");
        const std::string code = chunk.bytes != 0 ? std::to_string(chunk.bytes) + " bytes" : std::string("no code");
        const std::string name = chunk.name + (chunk.title.empty() ? "" : "  (" + chunk.title + ")");
        // the selector stands behind the name where it is not the name itself
        line("  {} {} {}  {}{}", padRight(chunk.kind, 16), padLeft(lines, 11), padLeft(code, 12), name,
             chunk.selector == chunk.name ? std::string() : "  " + chunk.selector);
    }
}

/// thcli script <file>: every chunk of the file with its kind, its selector,
/// the lines of its source and the bytes of its code.
int listChunks(const Args& args)
{
    ScriptFile input;
    if (const int code = readScriptFile(args, input); code >= 0) {
        return code;
    }
    Result<std::vector<ListedChunk>> chunks = chunksOfFile(input);
    if (!chunks) {
        return fail(chunks.error().message);
    }
    if (args.has("json")) {
        printJson(listingJson(input, *chunks));
        return 0;
    }
    printListing(input, *chunks);
    return 0;
}

/// The copy as the request left it read again: the chunk the name gives,
/// parsed, and the lines its block keeps; a condition its lines alone.
struct ScriptReadBack
{
    u64 bytecodeBytes = 0;
    u64 instructions = 0;
    std::optional<size_t> lines;
};

Result<ScriptReadBack> readBackScript(const std::filesystem::path& out, const std::string& name)
{
    Result<Bytes> written = file::readAll(out);
    if (!written) {
        return written.error();
    }
    Result<lab::EditableFile> copy = lab::openEditable(std::move(*written), file::extension(out));
    if (!copy) {
        return Error("the copy does not open again: " + copy.error().message);
    }
    Result<lab::FileScript> found = lab::findScript(*copy, name);
    if (!found) {
        return Error("the copy does not read back: " + found.error().message);
    }
    ScriptReadBack back;
    if (found->stored) {
        back.lines = lab::sourceLines(*found->stored).size();
    }
    if (found->place == lab::ScriptPlace::EntityCondition) {
        return back;
    }
    const ByteSpan code =
        copy->bytes().subspan(static_cast<size_t>(found->bytecode.offset), static_cast<size_t>(found->bytecode.size()));
    Result<script::LuaChunk> chunk = script::parseChunk(code);
    if (!chunk) {
        return Error("the chunk of the copy does not parse: " + chunk.error().message);
    }
    back.bytecodeBytes = chunk->size;
    back.instructions = instructionCount(chunk->main);
    return back;
}

json::Value scriptSetJson(const std::filesystem::path& path, const lab::SessionEdit& edit,
                          const std::filesystem::path& out, const ScriptReadBack& readBack)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(path));
    addScriptEdit(doc, edit);
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    json::Value back = json::Value::object();
    back.set("bytecodeBytes", readBack.bytecodeBytes);
    back.set("instructions", readBack.instructions);
    if (readBack.lines) {
        back.set("lines", static_cast<u64>(*readBack.lines));
    }
    doc.set("readBack", std::move(back));
    return doc;
}

/// The read back of a copy as one line of text.
std::string readBackText(const ScriptReadBack& back)
{
    const std::string lines = back.lines ? str::format(", {} lines of source", *back.lines) : std::string();
    if (back.bytecodeBytes == 0 && back.lines) {
        return str::format("{} lines of source, no byte code (a condition)", *back.lines);
    }
    return str::format("{} bytes of byte code, {} instructions{}", back.bytecodeBytes, back.instructions, lines);
}

/// thcli script <file> <name> --source-file <f> --out <copy>: the source
/// compiled and written into the block of the script through a session of one
/// request; the copy is read back.
int setScript(const Args& args)
{
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[0]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status checked = checkCopyPath(out, gameRoot, path); !checked) {
        return fail(checked.error().message);
    }
    Result<Bytes> source = file::readAll(file::fromUtf8(args.get("source-file")));
    if (!source) {
        return fail(source.error().message);
    }
    Result<lab::EditSession> session = copySession(path, gameRoot);
    if (!session) {
        return fail(session.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Script;
    request.script = args.positional[1];
    // a source that is not UTF-8 is read as the editor wrote its scripts; the
    // byte order mark an editor may write in front is no part of the source
    request.value.text = str::utf8FromFileBytes(str::withoutUtf8ByteOrderMark(asText(*source)));
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    const Result<ScriptReadBack> readBack = readBackScript(out, request.script);
    if (!readBack) {
        return fail(readBack.error().message);
    }
    if (args.has("json")) {
        printJson(scriptSetJson(path, *edit, out, *readBack));
        return 0;
    }
    line("file       : {}", file::toUtf8(path));
    printScriptEdit(*edit);
    line("written    : {}", file::toUtf8(out));
    line("read back  : {}", readBackText(*readBack));
    return 0;
}

constexpr Argument kScriptListArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map, a pack, the quest file or a loose byte code file"},
};
constexpr Option kScriptListOptions[] = {kJsonOption};
constexpr Argument kScriptArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map, a pack, the quest file or a loose byte code file"},
    {.name = "name",
     .meaning = "a script name or its number on a map, any other chunk of a map by the walk to its block; a record "
                "chunk or name in a pack, the field path of a campaign record of the system pack; the number of a "
                "chunk of any other file"},
};
constexpr Option kScriptOptions[] = {
    kJsonOption,
    {.name = "source", .meaning = "print the source decompiled from the byte code instead of the listing"},
};
constexpr Argument kScriptSetArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map or a pack"},
    {.name = "name",
     .meaning = "the script as the listing names it (its selector); #<n> behind the name picks one chunk of a record "
                "that holds several"},
};
constexpr Option kScriptSetOptions[] = {
    {.name = "source-file",
     .kind = Kind::File,
     .placeholder = "<file.lua>",
     .required = true,
     .meaning = "the new source: UTF-8, or Windows-1252 when it is not UTF-8"},
    {.name = "out",
     .kind = Kind::OutFile,
     .placeholder = "<copy>",
     .required = true,
     .meaning = "the copy of the file with the script; refused inside the game and on the file itself"},
    kJsonOption,
};
constexpr Form kScriptForms[] = {
    {.id = "script.list",
     .usage = "thcli script <file> [--json]",
     .description = "every chunk of the file: its name, its kind, the selector the other forms take, the lines of its "
                    "source and the bytes of its code. On a map the records of item 25, the scripts of the map itself "
                    "(items 33, 36, 45, 122, 123, 127), the script events of the cutscenes and the conditions of the "
                    "lines of the spawners, these three named by the walk to their block (120/#'CS1'/20/#@0/34/30/"
                    "#'Script'/30)",
     .arguments = kScriptListArguments,
     .options = kScriptListOptions},
    {.id = "script",
     .usage = "thcli script <file> <name> [--json] [--source]",
     .description = "Lua 5.0 byte code listing, with the source when the file keeps one; --source prints the "
                    "source decompiled from the byte code instead. <name> is a selector of the listing: a script name "
                    "or its number on a map, the walk to the block of any other chunk of a map, a record chunk or "
                    "name in a pack, the field path of a campaign record of the system pack (70/92/1/0); a condition "
                    "keeps its source alone, which is printed",
     .arguments = kScriptArguments,
     .options = kScriptOptions},
    {.id = "script.set",
     .usage = "thcli script <file> <name> --source-file <file.lua> --out <copy> [--json]",
     .description = "the source compiled by Lua 5.0.3 the way the stored chunk was and written into a copy of the "
                    "file: the byte code, its size and, where the block keeps it, the source; a record of item 25 "
                    "of a map or any other chunk of a map by its walk, a template of a pack, a buyable or a debug "
                    "command of System.psp; a condition is compiled to be checked and its source alone written; a "
                    "compile error, a character Windows-1252 lacks and a quest script are refused with the line; "
                    "--out inside the game is refused",
     .arguments = kScriptSetArguments,
     .options = kScriptSetOptions,
     .writes = true},
};

} // namespace

const Description kScriptDescription{.summary = "the Lua chunks of a file, a Lua 5.0 byte code listing of one, and a "
                                                "script written from its source",
                                     .forms = kScriptForms};

int runScript(const Args& args)
{
    if (args.fits("script.set")) {
        return setScript(args);
    }
    if (args.fits("script.list")) {
        return listChunks(args);
    }
    return showScripts(args);
}

} // namespace th::cli
