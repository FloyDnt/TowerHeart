#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/script_exporter.hpp>
#include <th/map/map.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace th::exporter {

namespace {

/// One chunk on its way out.
struct Chunk
{
    std::string name;      // file name of the chunk, without an extension
    std::string stored;    // the source the record keeps beside the byte code
    script::LuaChunk code; // the parsed chunk, listed and decompiled from here
};

/// Every chunk of a buffer, numbered the way `thcli script <file> <number>`
/// addresses the ones that carry no name of their own. A span of findChunks()
/// runs to the next signature and may hold slack behind the chunk, so the
/// parsed size is what says where a chunk really ends.
std::vector<Chunk> chunksOf(ByteSpan bytes, std::vector<std::string>& warnings, std::vector<u64>* offsets = nullptr)
{
    std::vector<Chunk> chunks;
    const std::vector<Span> spans = script::findChunks(bytes);
    for (size_t i = 0; i < spans.size(); ++i) {
        const ByteSpan span = bytes.subspan(static_cast<size_t>(spans[i].offset), static_cast<size_t>(spans[i].size()));
        Result<script::LuaChunk> parsed = script::parseChunk(span);
        if (!parsed) {
            warnings.push_back("chunk " + std::to_string(i) + ": " + parsed.error().message);
            continue;
        }
        Chunk chunk;
        chunk.name = "chunk" + std::to_string(i);
        chunk.code = std::move(*parsed);
        chunks.push_back(std::move(chunk));
        if (offsets != nullptr) {
            offsets->push_back(spans[i].offset);
        }
    }
    return chunks;
}

/// The chunks of one record of a pack. A record holds byte code in a block of
/// its own - {21 source, 22 size, 23 byte code} - so the field the block sits
/// in names the chunk, and the source the editor compiled comes out beside it.
std::vector<Chunk> recordChunksOf(ByteSpan record, std::vector<std::string>& warnings)
{
    std::vector<Chunk> chunks;
    const std::vector<project::RecordChunk> found = project::recordChunks(record);
    for (size_t i = 0; i < found.size(); ++i) {
        const ByteSpan span =
            record.subspan(static_cast<size_t>(found[i].span.offset), static_cast<size_t>(found[i].span.size()));
        Result<script::LuaChunk> parsed = script::parseChunk(span);
        if (!parsed) {
            warnings.push_back("chunk " + std::to_string(i) + ": " + parsed.error().message);
            continue;
        }
        Chunk chunk;
        // "115/13" is a field of a field, and a file name holds no slash
        std::string path = found[i].path;
        std::replace(path.begin(), path.end(), '/', '_');
        chunk.name = path.empty() ? "chunk" + std::to_string(i) : "field" + path;
        chunk.stored = found[i].stored;
        chunk.code = std::move(*parsed);
        chunks.push_back(std::move(chunk));
    }
    return chunks;
}

/// Bytes of a chunk as they lie in the buffer it was found in.
ByteSpan chunkBytes(ByteSpan file, u64 offset, const script::LuaChunk& code)
{
    return file.subspan(static_cast<size_t>(offset), static_cast<size_t>(code.size));
}

/// How much of a chunk goes into the lookup below. The head of a chunk holds
/// its fixed header, so it takes a few bytes of the function behind it to tell
/// two chunks apart; the candidates it turns up are compared in full anyway.
constexpr size_t kMatchPrefix = 32;

std::string_view matchKey(ByteSpan bytes)
{
    return asText(bytes.first(std::min(bytes.size(), kMatchPrefix)));
}

/// Lays the names and the sources of the script records of a map over the
/// chunks found in its bytes. A record keeps a copy of its byte code but not
/// where in the file it sits, so a record is matched to a chunk by those
/// bytes; the scripts of the map itself and the bodies of its cutscenes are no
/// records and keep the number they were found under.
void nameMapChunks(const map::Map& parsed, ByteSpan file, const std::vector<u64>& offsets, std::vector<Chunk>& chunks)
{
    std::unordered_multimap<std::string_view, const map::ScriptEntry*> byBytes;
    for (const map::ScriptEntry& entry : parsed.scripts) {
        if (!entry.bytecode.empty()) {
            byBytes.emplace(matchKey(ByteSpan(entry.bytecode.data(), entry.bytecode.size())), &entry);
        }
    }
    for (size_t i = 0; i < chunks.size(); ++i) {
        const ByteSpan chunk = chunkBytes(file, offsets[i], chunks[i].code);
        const std::string_view bytes = asText(chunk);
        const auto [begin, end] = byBytes.equal_range(matchKey(chunk));
        auto found = end;
        for (auto candidate = begin; candidate != end; ++candidate) {
            // the copy of the record begins with the chunk and may carry
            // slack of the field behind it
            const map::ScriptEntry* entry = candidate->second;
            if (entry->bytecode.size() >= bytes.size() &&
                asText(ByteSpan(entry->bytecode.data(), bytes.size())) == bytes) {
                found = candidate;
                break;
            }
        }
        if (found == end) {
            continue;
        }
        if (!found->second->name.empty()) {
            chunks[i].name = found->second->name;
        }
        chunks[i].stored = found->second->source;
        // two records may hold the same byte code; each keeps its own chunk
        byBytes.erase(found);
    }
}

/// Names the chunks of the quest file after the quests that carry them: field
/// 48 of a quest record is its OnCompleted script, and the record is the only
/// thing that names it.
void nameQuestChunks(ByteSpan file, const std::vector<u64>& offsets, std::vector<Chunk>& chunks,
                     std::vector<std::string>& warnings)
{
    const Result<std::vector<quest::Quest>> quests = quest::parseQuests(file);
    if (!quests) {
        warnings.push_back("the quest records could not be read, so the chunks keep their numbers: " +
                           quests.error().message);
        return;
    }
    std::unordered_map<u64, const quest::Quest*> byOffset;
    for (const quest::Quest& record : *quests) {
        const quest::Field* script = record.field(48);
        if (script != nullptr && script->kind == quest::ValueKind::Script) {
            byOffset.emplace(script->data.offset, &record);
        }
    }
    for (size_t i = 0; i < chunks.size(); ++i) {
        const auto found = byOffset.find(offsets[i]);
        if (found == byOffset.end()) {
            continue;
        }
        if (!found->second->name.empty()) {
            chunks[i].name = found->second->name;
        }
        // the block around the byte code keeps the source the editor
        // compiled, the same way a map record and a template do
        const Span record = found->second->span;
        const ByteSpan bytes = file.subspan(static_cast<size_t>(record.offset), static_cast<size_t>(record.size()));
        for (const project::RecordChunk& held : project::recordChunks(bytes)) {
            if (record.offset + held.span.offset == offsets[i]) {
                chunks[i].stored = held.stored;
                break;
            }
        }
    }
}

/// Makes every name of the list a file name, and a file name no other chunk of
/// the same asset took: two records of one map may carry the same name, and
/// the number the chunk was found under is what tells the files apart.
void makeNamesUnique(std::vector<Chunk>& chunks, std::vector<std::string>& warnings)
{
    std::unordered_set<std::string> taken;
    for (size_t i = 0; i < chunks.size(); ++i) {
        std::string name = file::safeFileName(chunks[i].name);
        if (!taken.emplace(str::toLower(name)).second) {
            const std::string unique = name + "_chunk" + std::to_string(i);
            warnings.push_back("renamed " + name + " to " + unique + ": another chunk of this asset carries the name");
            name = unique;
            taken.emplace(str::toLower(name));
        }
        chunks[i].name = std::move(name);
    }
}

Status writeFile(const std::filesystem::path& out, std::string_view text, const ExportOptions& options,
                 ExportOutput& output)
{
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return {};
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status;
    }
    if (const Status status = file::writeText(out, text); !status) {
        return status;
    }
    output.written.push_back(out);
    output.bytes += text.size();
    return {};
}

/// A text file ends on a line break, whatever the source it was rebuilt from
/// did. Nothing is added to an empty one: nine chunks of the game hold no
/// statement at all, and an empty file says that better than a blank line.
std::string withFinalNewline(std::string text)
{
    if (!text.empty() && text.back() != '\n') {
        text += '\n';
    }
    return text;
}

/// The bytes of the record the asset names, cut out of the pack. The catalog
/// records the span of every record it indexes, which is the only way to reach
/// one of a namespace: the lookup by chunk of a pack knows the main asset list
/// alone.
Result<ByteSpan> recordBytes(const AssetRef& asset, const container::Pack& pack, const ExportContext& context)
{
    const project::AssetEntry* entry = context.catalog != nullptr ? context.catalog->find(asset) : nullptr;
    // a pack shown with the pictures of an edit session may lay out otherwise
    // than the file the catalog read, so the span is checked against the chunk
    const std::optional<container::AssetRecord> found =
        entry != nullptr && !asset.chunk.empty()
            ? container::recordAtOrByChunk(pack, Span{entry->offset, entry->offset + entry->size}, asset.chunk)
            : std::nullopt;
    if (found) {
        return pack.recordBytes(*found);
    }
    if (entry != nullptr && entry->size > 0 && entry->offset + entry->size <= pack.bytes().size()) {
        return pack.bytes().subspan(static_cast<size_t>(entry->offset), static_cast<size_t>(entry->size));
    }
    if (const container::AssetRecord* record = pack.findRecord(asset.chunk); record != nullptr) {
        return pack.recordBytes(*record);
    }
    // a campaign record carries no chunk of its own: its key is the field
    // path down to it, which reaches the same bytes without the catalog
    if (const std::string_view path = project::scriptChunkPath(asset.chunk); !path.empty()) {
        if (const Span span = project::packSpanAt(pack, path); !span.empty()) {
            return pack.bytes().subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
        }
    }
    return Error("no record " + asset.chunk + " in " + file::toUtf8(pack.path()));
}

} // namespace

bool ScriptExporter::accepts(AssetKind kind) const
{
    switch (kind) {
    // the places byte code lives: the records of a map, the fields of an
    // entity template, a file that is one chunk and the quest file
    case AssetKind::Map:
    case AssetKind::Template:
    case AssetKind::Script:
    case AssetKind::Text: return true;
    default: return false;
    }
}

bool ScriptExporter::accepts(const AssetRef& asset) const
{
    if (asset.kind == AssetKind::Text) {
        // the quest file itself, whose records carry a script apiece - not
        // one of the keys the text of the installation goes out under, which
        // name the same file without being it
        return asset.chunk.empty() && file::extension(asset.file) == "spf";
    }
    return accepts(asset.kind);
}

Result<ExportOutput> ScriptExporter::run(const AssetRef& asset, const ExportTarget& target,
                                         const ExportOptions& options, const ExportContext& context,
                                         const ProgressCallback& progress, const CancelToken& cancel)
{
    const std::filesystem::path source = context.resolve(asset);
    ExportOutput output;
    std::vector<Chunk> chunks;

    progress({0.05f, "reading"});
    // a record of a pack: an entity template, or one of the campaign records
    // of the system pack, whose key is the field path that reaches it
    if (asset.kind == AssetKind::Template || (asset.kind == AssetKind::Script && !asset.chunk.empty())) {
        const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
        if (!pack) {
            return pack.error();
        }
        const Result<ByteSpan> bytes = recordBytes(asset, **pack, context);
        if (!bytes) {
            return bytes.error();
        }
        chunks = recordChunksOf(*bytes, output.warnings);
        if (chunks.empty()) {
            // the common case by far: a template carries a script only where
            // its class has a field for one, and most classes have none
            return output;
        }
    } else {
        const Result<Bytes> data = file::readAll(source);
        if (!data) {
            return data.error();
        }
        const ByteSpan bytes(data->data(), data->size());
        std::vector<u64> offsets;
        chunks = chunksOf(bytes, output.warnings, &offsets);
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        if (asset.kind == AssetKind::Map) {
            progress({0.2f, "reading the map"});
            Result<map::Map> parsed = map::parseMap(bytes, source);
            if (!parsed) {
                return parsed.error();
            }
            nameMapChunks(*parsed, bytes, offsets, chunks);
        } else if (file::extension(source) == "spf") {
            nameQuestChunks(bytes, offsets, chunks, output.warnings);
        }
        if (chunks.empty()) {
            output.warnings.push_back("no Lua byte code in " + file::toUtf8(source));
            return output;
        }
    }

    makeNamesUnique(chunks, output.warnings);
    // one chunk lands on the name the plan handed out, several share a folder
    // of that name - a map holds hundreds
    const bool single = chunks.size() == 1;
    const std::filesystem::path directory =
        single ? target.directory : target.directory / file::fromUtf8(target.baseName);

    for (size_t i = 0; i < chunks.size(); ++i) {
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const Chunk& chunk = chunks[i];
        const auto stem = [&](std::string_view extension) {
            return single ? target.file(extension)
                          : directory / file::fromUtf8(chunk.name + "." + std::string(extension));
        };
        progress({0.3f + 0.7f * (static_cast<float>(i) / static_cast<float>(chunks.size())), chunk.name});

        const Result<std::string> decompiled = script::decompile(chunk.code);
        if (decompiled) {
            if (const Status status = writeFile(stem(kScriptExtension), withFinalNewline(*decompiled), options, output);
                !status) {
                return status.error();
            }
        }
        if (!decompiled || options.scriptListing) {
            std::string listing;
            if (!decompiled) {
                // the listing stands in for the source, and says so in the
                // only place a reader of the file will look
                listing = "-- the decompiler refused this chunk: " + decompiled.error().message + "\n";
                listing += "-- what follows is the byte code listing, not source\n\n";
                output.warnings.push_back(chunk.name + ": " + decompiled.error().message +
                                          "; written as a byte code listing instead of source");
            }
            listing += script::disassemble(chunk.code);
            if (const Status status =
                    writeFile(stem(kScriptListingExtension), withFinalNewline(std::move(listing)), options, output);
                !status) {
                return status.error();
            }
        }
        if (!chunk.stored.empty()) {
            if (const Status status =
                    writeFile(stem(kStoredScriptExtension), withFinalNewline(chunk.stored), options, output);
                !status) {
                return status.error();
            }
        }
    }
    return output;
}

} // namespace th::exporter
