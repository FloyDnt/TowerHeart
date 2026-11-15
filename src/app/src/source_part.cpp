#include "source_part.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>

#include <exception>
#include <optional>
#include <vector>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// One Lua chunk of a file, addressed the way a script key spells it: the
/// selector is a record name on a map, a record chunk or name in a pack, or
/// the number of the chunk among the ones the file carries; `which` picks one
/// chunk of a record holding several.
struct FoundScript
{
    std::string name;
    std::string title;
    std::string storedSource;
    Bytes bytecode;
};

/// The chunks a record keeps: a pack holds byte code as a field of an entity
/// template, and the field id depends on the class of the record, so the
/// chunks are found in the bytes rather than looked up by field.
void addRecordChunks(ByteSpan bytes, const std::string& name, const std::string& title, std::vector<FoundScript>& out)
{
    for (const Span& span : script::findChunks(bytes)) {
        FoundScript found;
        found.name = name;
        found.title = title;
        const auto begin = bytes.begin() + static_cast<ptrdiff_t>(span.offset);
        found.bytecode.assign(begin, begin + static_cast<ptrdiff_t>(span.size()));
        out.push_back(std::move(found));
    }
}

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

/// The scripts of a map file the selector names: by record name, or by the
/// number of the script among the ones the map carries.
Status addMapScripts(const Bytes& data, const std::filesystem::path& path, const std::string& selector,
                     std::vector<FoundScript>& found)
{
    const std::optional<u64> index = asIndex(selector);
    Result<map::Map> parsed = map::parseMap(data, path);
    if (!parsed) {
        return Status(parsed.error());
    }
    for (size_t i = 0; i < parsed->scripts.size(); ++i) {
        map::ScriptEntry& entry = parsed->scripts[i];
        const bool wanted = (!selector.empty() && str::iequals(entry.name, selector)) || (index && *index == i);
        if (entry.bytecode.empty() || !wanted) {
            continue;
        }
        FoundScript one;
        one.name = entry.name;
        one.storedSource = std::move(entry.source);
        one.bytecode = std::move(entry.bytecode);
        found.push_back(std::move(one));
    }
    return Status::success();
}

/// The chunks of a pack the selector names: a campaign record of the system
/// pack, or the records of that chunk or name.
Status addPackScripts(const std::filesystem::path& path, const std::string& selector, std::vector<FoundScript>& found)
{
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return Status(opened.error());
    }
    // a campaign record of the system pack is addressed by the field path
    // that reaches it, since it carries no chunk of its own
    if (const std::optional<project::PackScriptRecord> at = project::findPackScriptRecord(*opened, selector)) {
        const ByteSpan record =
            opened->bytes().subspan(static_cast<size_t>(at->span.offset), static_cast<size_t>(at->span.size()));
        for (const project::RecordChunk& held : project::recordChunks(record)) {
            FoundScript one;
            one.name = selector;
            one.title = at->name;
            one.storedSource = held.stored;
            const auto begin = record.begin() + static_cast<ptrdiff_t>(held.span.offset);
            one.bytecode.assign(begin, begin + static_cast<ptrdiff_t>(held.span.size()));
            found.push_back(std::move(one));
        }
    }
    for (const container::Entry& item : opened->topList().entries) {
        for (const container::AssetRecord& record : opened->recordsOf(item.id)) {
            if (str::iequals(record.chunk, selector) || (!record.name.empty() && str::iequals(record.name, selector))) {
                addRecordChunks(opened->recordBytes(record), record.chunk, record.name, found);
            }
        }
    }
    return Status::success();
}

/// A loose byte code file, the quest file, or a name nothing carried: the
/// chunks of the raw bytes, addressed by number.
void addLooseScript(const Bytes& data, const std::filesystem::path& path, const std::string& selector,
                    std::vector<FoundScript>& found)
{
    const std::optional<u64> index = asIndex(selector);
    std::vector<FoundScript> all;
    addRecordChunks(data, file::toUtf8(path.filename()), {}, all);
    if (selector.empty() && all.size() == 1) {
        found.push_back(std::move(all.front()));
    } else if (index && *index < all.size()) {
        found.push_back(std::move(all[static_cast<size_t>(*index)]));
    }
}

Result<FoundScript> findScript(const std::filesystem::path& path, const std::string& selector, size_t which)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    const container::FileKind kind = container::detectFileKind(*data, data->size());
    std::vector<FoundScript> found;
    if (kind == container::FileKind::MapFile) {
        if (Status read = addMapScripts(*data, path, selector, found); !read) {
            return read.error();
        }
    } else if (kind == container::FileKind::ResourcePack) {
        if (Status read = addPackScripts(path, selector, found); !read) {
            return read.error();
        }
    }
    if (found.empty()) {
        addLooseScript(*data, path, selector, found);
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
    const std::filesystem::path path = m_project.file()->gameRoot / ref.file;
    m_scriptJob = m_jobs.runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(selector.empty() ? ref.toString() : selector)),
        [path, ref, selector, which, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            progress(0.1f, "reading the chunk");
            Result<FoundScript> found = findScript(path, selector, which);
            if (!found) {
                return Status(found.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            Result<script::LuaChunk> chunk = script::parseChunk(found->bytecode);
            if (!chunk) {
                return Status(chunk.error());
            }
            auto open = std::make_shared<OpenScript>();
            open->ref = ref;
            open->name = std::move(found->name);
            open->title = std::move(found->title);
            open->storedSource = std::move(found->storedSource);
            progress(0.5f, "listing the byte code");
            open->listing = script::disassemble(*chunk);
            progress(0.7f, "rebuilding the source");
            // the two records the decompiler refuses are named in the note of
            // the format; the document shows the listing and says why
            if (Result<std::string> source = script::decompile(*chunk)) {
                open->source = std::move(*source);
            } else {
                open->sourceError = source.error().message;
            }
            open->chunk = std::move(*chunk);
            slot->script = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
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
