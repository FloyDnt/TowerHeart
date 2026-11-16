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
#include <th/script/lua50.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// One byte code chunk to list, with what the file keeps beside it.
struct ScriptTarget
{
    std::string name;   // script name, record chunk, or the file name
    std::string title;  // display name of the record, when it carries one
    std::string source; // Lua source, kept by the maps only
    ByteSpan bytecode;
};

/// A purely numeric argument addresses a script by its number.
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

/// Every chunk of `record`, which is where a pack keeps its byte code: the
/// chunk is a field of an entity template, and the field id depends on the
/// class of the record.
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

/// The file the command reads, the script it asks for, and the targets found in the file.
struct ScriptFile
{
    std::filesystem::path path;
    Bytes data;
    std::string wanted;
    std::optional<u64> index;
    // The chunks are spans into the map or the pack, so both outlive the loop.
    std::vector<ScriptTarget> targets;
    std::optional<map::Map> loadedMap;
    std::unique_ptr<container::Pack> pack;
};

/// Adds every script of the map the name or number asks for; returns the exit code of a failure, or -1.
int addMapScripts(ScriptFile& input)
{
    Result<map::Map> parsed = map::parseMap(input.data, input.path);
    if (!parsed) {
        return fail(parsed.error().message);
    }
    input.loadedMap = std::move(*parsed);
    if (input.wanted.empty()) {
        return fail("this map holds " + std::to_string(input.loadedMap->scripts.size()) +
                    " scripts; name one, or give its number");
    }
    for (u64 i = 0; i < input.loadedMap->scripts.size(); ++i) {
        const map::ScriptEntry& entry = input.loadedMap->scripts[static_cast<size_t>(i)];
        if (entry.bytecode.empty() || !(matches(entry.name, input.wanted) || (input.index && *input.index == i))) {
            continue;
        }
        ScriptTarget target;
        target.name = entry.name;
        target.source = entry.source;
        target.bytecode = ByteSpan(entry.bytecode.data(), entry.bytecode.size());
        input.targets.push_back(target);
    }
    return -1;
}

/// Adds the chunks of the campaign record of the system pack the name asks for, when there is one.
void addCampaignRecordScripts(ScriptFile& input)
{
    // a campaign record of the system pack carries no chunk of its own: it
    // is named by the field path that reaches it, or by its own name
    if (const std::optional<project::PackScriptRecord> at = project::findPackScriptRecord(*input.pack, input.wanted)) {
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
int addPackScripts(ScriptFile& input)
{
    Result<container::Pack> opened = container::Pack::open(input.path);
    if (!opened) {
        return fail(opened.error().message);
    }
    input.pack = std::make_unique<container::Pack>(std::move(*opened));
    for (const container::Entry& item : input.pack->topList().entries) {
        for (const container::AssetRecord& record : input.pack->recordsOf(item.id)) {
            if (matches(record.chunk, input.wanted) || matches(record.name, input.wanted)) {
                addRecordChunks(input.pack->recordBytes(record), record.chunk, record.name, input.targets);
            }
        }
    }
    addCampaignRecordScripts(input);
    return -1;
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

/// The counts, the listing and both sources of one script as a JSON object.
json::Value scriptJson(const ListedScript& listed)
{
    const script::LuaChunk& chunk = listed.chunk;
    const Result<std::string>& decompiled = listed.decompiled;
    json::Value item = json::Value::object();
    item.set("name", listed.target.name);
    item.set("title", listed.target.title);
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

/// Prints the file, the name and the counts of one script.
void printScriptHeader(const std::filesystem::path& path, const ListedScript& listed)
{
    const ScriptTarget& target = listed.target;
    const script::LuaChunk& chunk = listed.chunk;
    line("file       : {}", file::toUtf8(path));
    line("script     : {}{}", target.name, target.title.empty() ? "" : "  (" + target.title + ")");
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

/// Prints every target as text, or all of them as one JSON object; returns the exit code of the command.
int listScripts(const Args& args, const ScriptFile& input)
{
    const bool wantSource = args.has("source");
    json::Value scripts = json::Value::array();
    bool first = true;
    for (const ScriptTarget& target : input.targets) {
        Result<script::LuaChunk> chunk = script::parseChunk(target.bytecode);
        if (!chunk) {
            return fail(target.name + ": " + chunk.error().message);
        }
        const std::string listing = script::disassemble(*chunk);
        // The source rebuilt from the byte code: on a map it stands beside
        // the stored one, in a pack or the quest file it is the only one.
        Result<std::string> decompiled = script::decompile(*chunk);
        const ListedScript listed{target, *chunk, listing, decompiled};
        if (args.has("json")) {
            scripts.push(scriptJson(listed));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        printScriptHeader(input.path, listed);
        if (wantSource) {
            printScriptSources(listed);
            continue;
        }
        printScriptListing(listed);
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(input.path));
        out.set("scripts", std::move(scripts));
        printJson(out);
    }
    return 0;
}

/// The copy as the request left it read again: the chunk the name gives,
/// parsed, and the lines its block keeps.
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
    const ByteSpan code =
        copy->bytes().subspan(static_cast<size_t>(found->bytecode.offset), static_cast<size_t>(found->bytecode.size()));
    Result<script::LuaChunk> chunk = script::parseChunk(code);
    if (!chunk) {
        return Error("the chunk of the copy does not parse: " + chunk.error().message);
    }
    ScriptReadBack back;
    back.bytecodeBytes = chunk->size;
    back.instructions = instructionCount(chunk->main);
    if (found->stored) {
        back.lines = lab::sourceLines(*found->stored).size();
    }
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
    // a source that is not UTF-8 is read as the editor wrote its scripts
    request.value.text = str::utf8FromFileBytes(asText(*source));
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
    line("read back  : {} bytes of byte code, {} instructions{}", readBack->bytecodeBytes, readBack->instructions,
         readBack->lines ? str::format(", {} lines of source", *readBack->lines) : std::string());
    return 0;
}

constexpr Argument kScriptArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map, a pack, the quest file or a loose byte code file"},
    {.name = "name",
     .required = false,
     .meaning = "a script name or its number on a map, a record chunk or name in a pack, the field path of a "
                "campaign record of the system pack"},
};
constexpr Option kScriptOptions[] = {
    kJsonOption,
    {.name = "source", .meaning = "print the source decompiled from the byte code instead of the listing"},
};
constexpr Argument kScriptSetArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map or a pack"},
    {.name = "name",
     .meaning = "the script as the listing names it; #<n> behind the name picks one chunk of a record that holds "
                "several"},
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
    {.id = "script",
     .usage = "thcli script <file> [<name>] [--json] [--source]",
     .description = "Lua 5.0 byte code listing, with the source when the file keeps one; --source prints the "
                    "source decompiled from the byte code instead. <name> is a script name or its number on a map, "
                    "a record chunk or name in a pack, the field path of a campaign record of the system pack "
                    "(70/92/1/0), and may be left out for a one chunk file",
     .arguments = kScriptArguments,
     .options = kScriptOptions},
    {.id = "script.set",
     .usage = "thcli script <file> <name> --source-file <file.lua> --out <copy> [--json]",
     .description = "the source compiled by Lua 5.0.3 the way the stored chunk was and written into a copy of the "
                    "file: the byte code, its size and, where the block keeps it, the source; a record of item 25 "
                    "of a map, a template of a pack, a buyable or a debug command of System.psp; a compile error, a "
                    "character Windows-1252 lacks and a quest script are refused with the line; --out inside the "
                    "game is refused",
     .arguments = kScriptSetArguments,
     .options = kScriptSetOptions,
     .writes = true},
};

} // namespace

const Description kScriptDescription{.summary = "Lua 5.0 byte code listing of the scripts of a file, and a script "
                                                "written from its source",
                                     .forms = kScriptForms};

int runScript(const Args& args)
{
    if (args.fits("script.set")) {
        return setScript(args);
    }
    ScriptFile input;
    input.path = file::fromUtf8(args.positional[0]);
    Result<Bytes> data = file::readAll(input.path);
    if (!data) {
        return fail(data.error().message);
    }
    input.data = std::move(*data);
    input.wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    input.index = asIndex(input.wanted);
    const container::FileKind kind = container::detectFileKind(input.data, input.data.size());

    if (kind == container::FileKind::MapFile) {
        if (const int code = addMapScripts(input); code >= 0) {
            return code;
        }
    } else if (kind == container::FileKind::ResourcePack) {
        if (const int code = addPackScripts(input); code >= 0) {
            return code;
        }
    } else {
        // A loose byte code file, or any other file: every chunk it holds.
        addRecordChunks(input.data, file::toUtf8(input.path.filename()), {}, input.targets);
    }

    if (input.targets.empty() && input.index) {
        // Nothing carried that name: fall back to the chunks of the raw file.
        std::vector<ScriptTarget> all;
        addRecordChunks(input.data, file::toUtf8(input.path.filename()), {}, all);
        if (*input.index < all.size()) {
            input.targets.push_back(all[static_cast<size_t>(*input.index)]);
        }
    }
    if (input.targets.empty()) {
        return fail(input.wanted.empty() ? "no Lua byte code in " + file::toUtf8(input.path)
                                         : "no such script: " + input.wanted);
    }
    return listScripts(args, input);
}

} // namespace th::cli
