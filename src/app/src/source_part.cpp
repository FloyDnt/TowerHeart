#include "source_part.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/script/compile.hpp>

#include <exception>
#include <optional>
#include <vector>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// One Lua chunk of a file, addressed the way a script key spells it: on a
/// map or a pack a selector as `thcli script` takes it (a record name or
/// number on a map, the walk to the block of any other chunk of a map, a
/// record chunk or name in a pack, the path of a campaign record), in any
/// other file the number of the chunk among the ones its bytes carry; `which`
/// picks one chunk of a record holding several.
struct FoundScript
{
    std::string name;
    std::string title;
    std::string storedSource;
    Bytes bytecode; // empty for a condition, which keeps its source alone
    /// What a script request names the chunk by, and why its place is not
    /// written; empty for a chunk of a file that is no map and no pack.
    std::string requestName;
    std::optional<std::string> refusal;
    std::string kind; // a chunk of a map named by a walk: its kind
    bool sourceOnly = false;
};

/// The number a purely numeric selector stands for.
std::optional<u64> asIndex(const std::string& text)
{
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return std::nullopt;
    }
    try {
        return std::stoull(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

FoundScript foundOf(ByteSpan file, const lab::FileScript& script)
{
    FoundScript one;
    one.name = script.name;
    one.title = script.title;
    one.storedSource = script.stored.value_or(std::string());
    const ByteSpan code =
        file.subspan(static_cast<size_t>(script.bytecode.offset), static_cast<size_t>(script.bytecode.size()));
    one.bytecode.assign(code.begin(), code.end());
    one.requestName = script.selector;
    one.refusal = lab::scriptPlaceRefusal(script.place);
    if (lab::namedByWalk(script.place)) {
        one.kind = lab::scriptPlaceName(script.place);
    }
    one.sourceOnly = script.place == lab::ScriptPlace::EntityCondition;
    return one;
}

/// The chunks of a map or a pack the selector names (lab::scriptsNamed()).
Result<std::vector<FoundScript>> namedScripts(const std::shared_ptr<const Bytes>& data,
                                              const std::filesystem::path& path, const std::string& selector)
{
    Result<lab::EditableFile> file = lab::openEditable(data, file::extension(path));
    if (!file) {
        return file.error();
    }
    Result<std::vector<lab::FileScript>> named = lab::scriptsNamed(*file, selector);
    if (!named) {
        return named.error();
    }
    std::vector<FoundScript> out;
    for (const lab::FileScript& script : *named) {
        out.push_back(foundOf(file->bytes(), script));
    }
    return out;
}

/// A loose byte code file or the quest file: the chunk of the raw bytes the
/// number names, or the one chunk a file of one holds.
std::vector<FoundScript> looseScript(const Bytes& data, const std::filesystem::path& path, const std::string& selector)
{
    const std::vector<Span> spans = script::findChunks(data);
    const std::optional<u64> index = asIndex(selector);
    const std::optional<size_t> picked = selector.empty() && spans.size() == 1 ? std::optional<size_t>(0)
                                         : index && *index < spans.size()      ? std::optional<size_t>(*index)
                                                                               : std::nullopt;
    if (!picked) {
        return {};
    }
    FoundScript one;
    one.name = file::toUtf8(path.filename());
    const auto begin = data.begin() + static_cast<ptrdiff_t>(spans[*picked].offset);
    one.bytecode.assign(begin, begin + static_cast<ptrdiff_t>(spans[*picked].size()));
    return {std::move(one)};
}

/// The chunk the selector names in the bytes of the file at `path`, those a
/// session holds or the file as installed.
Result<FoundScript> findScript(const std::shared_ptr<const Bytes>& data, const std::filesystem::path& path,
                               const std::string& selector, size_t which)
{
    const container::FileKind kind = container::detectFileKind(*data, data->size());
    std::vector<FoundScript> found;
    if (kind == container::FileKind::MapFile || kind == container::FileKind::ResourcePack) {
        Result<std::vector<FoundScript>> named = namedScripts(data, path, selector);
        if (!named) {
            return named.error();
        }
        found = std::move(*named);
    } else {
        found = looseScript(*data, path, selector);
    }
    if (found.empty()) {
        return Error("no script " + (selector.empty() ? std::string("in ") + file::toUtf8(path) : selector) + " in " +
                     file::toUtf8(path));
    }
    if (which >= found.size()) {
        return Error("chunk " + std::to_string(which) + " of " + selector + ": the record carries " +
                     std::to_string(found.size()));
    }
    return std::move(found[which]);
}

/// The chunk a key names: the file, the bytes it is read from (those of its
/// session, or none to read the file as installed), the selector and which
/// chunk of the record it names.
struct ScriptAt
{
    std::filesystem::path path;
    std::shared_ptr<const Bytes> data;
    std::string selector;
    size_t which = 0;
};

/// What a script request of the open chunk needs (OpenScript): the name that
/// gives it in its file, its numerals, whether its stored source compiles to
/// it, and why it cannot be written.
void noteEditFacts(SourcePart::OpenScript& open, const FoundScript& found)
{
    open.numerals = script::numeralsOf(open.chunk);
    if (!open.storedSource.empty()) {
        const script::Compiled stored = script::compile(open.storedSource, open.numerals);
        open.storedCompiles = stored && *stored == found.bytecode;
    }
    if (found.requestName.empty()) {
        open.editRefusal = "a script of this file is not written: only the chunks of a map and of a pack are";
        return;
    }
    open.requestName = found.requestName;
    if (found.refusal) {
        open.editRefusal = *found.refusal;
    }
}

/// A condition: no byte code to list or decompile; the chunk its source
/// compiles to stands in for the mentions, none when it is no Lua.
void readCondition(SourcePart::OpenScript& open, const FoundScript& found)
{
    open.sourceOnly = true;
    open.requestName = found.requestName;
    open.sourceError = "the file keeps no byte code for a condition, only its source";
    const script::Compiled compiled = script::compile(open.storedSource);
    open.storedCompiles = static_cast<bool>(compiled);
    if (!compiled) {
        return;
    }
    if (Result<script::LuaChunk> chunk = script::parseChunk(*compiled)) {
        open.chunk = std::move(*chunk);
    }
}

/// The byte code listed and decompiled.
Status readByteCode(SourcePart::OpenScript& open, const FoundScript& found, const JobsPart::JobProgress& progress)
{
    Result<script::LuaChunk> chunk = script::parseChunk(found.bytecode);
    if (!chunk) {
        return chunk.error();
    }
    progress(0.5f, "listing the byte code");
    open.listing = script::disassemble(*chunk);
    progress(0.7f, "rebuilding the source");
    // the two records the decompiler refuses are named in the note of the
    // format; the document shows the listing and says why
    if (Result<std::string> source = script::decompile(*chunk)) {
        open.source = std::move(*source);
    } else {
        open.sourceError = source.error().message;
    }
    open.chunk = std::move(*chunk);
    noteEditFacts(open, found);
    return Status::success();
}

/// The chunk read, listed and decompiled on the worker, with what an edit of it needs.
Result<std::shared_ptr<SourcePart::OpenScript>>
readScript(ScriptAt at, const AssetRef& ref, const JobsPart::JobProgress& progress, const CancelToken& cancel)
{
    progress(0.1f, "reading the chunk");
    if (!at.data) {
        Result<Bytes> read = file::readAll(at.path);
        if (!read) {
            return read.error();
        }
        at.data = std::make_shared<const Bytes>(std::move(*read));
    }
    Result<FoundScript> found = findScript(at.data, at.path, at.selector, at.which);
    if (!found) {
        return found.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }
    auto open = std::make_shared<SourcePart::OpenScript>();
    open->ref = ref;
    open->name = found->name;
    open->title = found->title;
    open->storedSource = found->storedSource;
    open->kind = found->kind;
    if (found->sourceOnly) {
        readCondition(*open, *found);
        return open;
    }
    if (Status read = readByteCode(*open, *found, progress); !read) {
        return read.error();
    }
    return open;
}

} // namespace

SourcePart::SourcePart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &SourcePart::onJobFinished);
}

void SourcePart::onJobFinished(quint64 id)
{
    if (id == m_scriptJob) {
        adoptScript(id);
    } else if (id == m_xmlJob) {
        adoptXml(id);
    }
}

bool SourcePart::isScriptRef(const AssetRef& ref)
{
    return ref.chunk.rfind(std::string(kScriptChunkPrefix), 0) == 0;
}

AssetRef SourcePart::scriptRef(const std::filesystem::path& file, std::string_view selector)
{
    AssetRef ref;
    ref.kind = AssetKind::Script;
    ref.file = file;
    ref.chunk = std::string(kScriptChunkPrefix) + std::string(selector);
    ref.name = std::string(selector);
    return ref;
}

std::string SourcePart::mapSelector(const std::shared_ptr<const Bytes>& map, const std::string& walk)
{
    if (!map) {
        return walk;
    }
    const Result<lab::EditableFile> file = lab::openEditable(map, "omp");
    const std::optional<std::string> listed = file ? lab::listedSelector(*file, walk) : std::nullopt;
    return listed.value_or(walk);
}

bool SourcePart::isXmlRef(const AssetRef& ref)
{
    const std::string prefix(kXmlChunkPrefix);
    return ref.chunk == prefix || ref.chunk.rfind(prefix + ":", 0) == 0;
}

void SourcePart::openScript(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    std::string selector = ref.chunk.substr(kScriptChunkPrefix.size());
    size_t which = 0;
    if (const size_t hash = selector.rfind('#'); hash != std::string::npos) {
        if (const std::optional<u64> number = asIndex(selector.substr(hash + 1))) {
            which = static_cast<size_t>(*number);
            selector.resize(hash);
        }
    }
    m_jobs.cancel(m_scriptJob);
    auto slot = std::make_shared<ScriptSlot>();
    m_scriptSlot = slot;
    // an edited file is read through its session, taken here on the UI thread
    ScriptAt at{m_project.file()->gameRoot / ref.file, m_sessionBytes ? m_sessionBytes(ref.file) : nullptr, selector,
                which};
    m_scriptJob = m_jobs.runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(selector.empty() ? ref.toString() : selector)),
        [at = std::move(at), ref, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            Result<std::shared_ptr<OpenScript>> open = readScript(at, ref, progress, cancel);
            if (!open) {
                return Status(open.error());
            }
            slot->script = std::move(*open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void SourcePart::followFile(const std::string& file)
{
    if (m_script && m_project.editKey(m_script->ref.file) == file) {
        openScript(m_script->ref);
    }
}

void SourcePart::cancelScript()
{
    m_jobs.cancel(m_scriptJob);
    m_scriptJob = 0;
    m_scriptSlot.reset();
}

void SourcePart::closeScript()
{
    cancelScript();
    if (!m_script) {
        return;
    }
    emit scriptLeaving();
    m_script.reset();
    emit scriptClosed();
}

void SourcePart::adoptScript(quint64 id)
{
    m_scriptJob = 0;
    const std::shared_ptr<ScriptSlot> slot = std::move(m_scriptSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->script) {
        emit scriptFailed(info->message.empty() ? QStringLiteral("the script produced nothing")
                                                : QString::fromStdString(info->message));
        return;
    }
    if (m_script) {
        emit scriptLeaving();
    }
    m_script = slot->script;
    emit scriptOpened(QString::fromStdString(m_script->name));
}

void SourcePart::openXml(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    u32 item = container::packItem::kEditorXml;
    if (const size_t colon = ref.chunk.find(':'); colon != std::string::npos) {
        if (const std::optional<u64> number = asIndex(ref.chunk.substr(colon + 1))) {
            item = static_cast<u32>(*number);
        }
    }
    m_jobs.cancel(m_xmlJob);
    auto slot = std::make_shared<XmlSlot>();
    m_xmlSlot = slot;
    const std::filesystem::path path = m_project.file()->gameRoot / ref.file;
    m_xmlJob = m_jobs.runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(ref.name.empty() ? ref.toString() : ref.name)),
        [this, path, ref, item, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            progress(0.2f, "reading the pack");
            const Result<std::shared_ptr<const container::Pack>> pack = m_project.packs().open(path);
            if (!pack) {
                return Status(pack.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            auto open = std::make_shared<OpenXml>();
            open->ref = ref;
            open->block = readXmlBlock(**pack, item);
            if (!open->block.present) {
                return Status(Error("no item " + std::to_string(item) + " in " + file::toUtf8(path.filename())));
            }
            slot->xml = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void SourcePart::cancelXml()
{
    m_jobs.cancel(m_xmlJob);
    m_xmlJob = 0;
    m_xmlSlot.reset();
}

void SourcePart::closeXml()
{
    cancelXml();
    if (!m_xml) {
        return;
    }
    emit xmlLeaving();
    m_xml.reset();
    emit xmlClosed();
}

void SourcePart::adoptXml(quint64 id)
{
    m_xmlJob = 0;
    const std::shared_ptr<XmlSlot> slot = std::move(m_xmlSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->xml) {
        emit xmlFailed(info->message.empty() ? QStringLiteral("the XML block produced nothing")
                                             : QString::fromStdString(info->message));
        return;
    }
    if (m_xml) {
        emit xmlLeaving();
    }
    m_xml = slot->xml;
    emit xmlOpened(QString::fromStdString(m_xml->ref.name.empty() ? m_xml->ref.toString() : m_xml->ref.name));
}

} // namespace th::app
