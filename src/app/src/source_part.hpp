#pragma once

#include "project_part.hpp"
#include "xml_block.hpp"

#include <th/core/asset.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>

#include <QObject>
#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace th::app {

/// The documents of the text a pack or a map carries as a field rather than as
/// a record of the catalog: a Lua chunk with its listing and decompiled source,
/// and an editor XML block. Each is read on a worker (a row in Jobs) and
/// published with its opened() signal. A part of AppContext.
class SourcePart : public QObject
{
    Q_OBJECT
public:
    /// Chunk half of the key of a script: "<file>|script:<selector>". A Lua
    /// chunk is no record of the catalog - a map keeps its scripts in records
    /// of item 25, which carry no chunk, and a pack keeps them inside the
    /// record of an entity template - so the key names the file plus the
    /// selector the CLI takes: a record name on a map, a record chunk or name
    /// in a pack, the field path of a campaign record of the system pack, or
    /// the number of the chunk among the ones the file carries. "#N" behind
    /// the selector picks one chunk of a record holding several.
    static constexpr std::string_view kScriptChunkPrefix = project::kScriptChunkPrefix;
    [[nodiscard]] static bool isScriptRef(const AssetRef& ref);
    /// Builds such a key. `file` is relative to the installation root.
    [[nodiscard]] static AssetRef scriptRef(const std::filesystem::path& file, std::string_view selector);
    /// The selector the listing gives the chunk `walk` leads to in the bytes
    /// of a map (lab::scriptsNamed): by names where the names tell the records
    /// apart. `walk` itself where the bytes hold no such chunk.
    [[nodiscard]] static std::string mapSelector(const std::shared_ptr<const Bytes>& map, const std::string& walk);

    /// Chunk half of the key of an XML block: "<file>|xml[:<item>]". Item 28
    /// of any pack (the XML its editor tables were built from) is the short
    /// form "xml"; the extra text items only System.psp carries - 82 quests,
    /// 83 tower messages, 84/85 tutorial mouse/gamepad, 90 credits - spell the
    /// item number, "xml:83". Like a script chunk this names no record of the
    /// catalog, so it is checked before the catalog is asked.
    static constexpr std::string_view kXmlChunkPrefix = "xml";
    [[nodiscard]] static bool isXmlRef(const AssetRef& ref);

    /// One Lua chunk read for the script document, with everything the
    /// document shows of it.
    struct OpenScript
    {
        AssetRef ref;
        std::string name;         // record name, record chunk or file name
        std::string title;        // display name of the record, when it has one
        std::string storedSource; // field 21 of a map record; empty elsewhere
        script::LuaChunk chunk;
        std::string listing;
        std::string source;      // decompiled, empty when the decompiler refused
        std::string sourceError; // what it refused with
        /// What a script request of the chunk needs: the name that gives it in
        /// its file (the selector, with "#<n>" behind it for one chunk of a
        /// record holding several), the numerals it was compiled with, whether
        /// the stored source compiles to its byte code, and why it cannot be
        /// written (empty when it can).
        std::string requestName;
        script::Numerals numerals = script::Numerals::Game;
        bool storedCompiles = false;
        std::string editRefusal;
        /// A chunk of a map outside item 25: what it is ("map chunk", "cutscene
        /// event", "entity condition"); empty for a record.
        std::string kind;
        /// The condition of a line of a spawner: the file keeps its source
        /// alone and no byte code; `chunk` is what the source compiles to,
        /// for the mentions, empty when it is no Lua.
        bool sourceOnly = false;
    };

    /// One editor XML block read for the XML document.
    struct OpenXml
    {
        AssetRef ref;
        XmlBlock block;
    };

    SourcePart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    /// The bytes a session holds for a file (its path below the game root),
    /// null while it reads as installed: a script is read from them.
    using SessionBytes = std::function<std::shared_ptr<const Bytes>(const std::filesystem::path& file)>;
    void setSessionBytes(SessionBytes bytes) { m_sessionBytes = std::move(bytes); }
    /// The bytes of `file` (its key) changed with a step or a discard: the open
    /// chunk of that file is read again, so its three views show what it holds.
    void followFile(const std::string& file);

    /// Reads the chunk that key names on the worker pool (a row in Jobs) and
    /// publishes it with scriptOpened(): the listing and the decompiled source
    /// are built there, not on the UI thread.
    void openScript(const AssetRef& ref);
    void closeScript();
    /// Drops the chunk on its way, if one is: the open chunk stays.
    void cancelScript();
    [[nodiscard]] const std::shared_ptr<const OpenScript>& script() const { return m_script; }

    /// Reads the block that key names on the worker pool (a row in Jobs) and
    /// publishes it with xmlOpened(). An item present but not shaped like a
    /// block - 74 of the 192 packs carry item 28 as an empty list - opens as
    /// an empty template rather than failing; an item the pack does not carry
    /// at all fails.
    void openXml(const AssetRef& ref);
    void closeXml();
    void cancelXml();
    [[nodiscard]] const std::shared_ptr<const OpenXml>& xml() const { return m_xml; }

signals:
    /// The open chunk or block is about to be closed or replaced by another
    /// one, its document still the one it showed.
    void scriptLeaving();
    void xmlLeaving();
    void scriptOpened(const QString& name);
    void scriptClosed();
    void scriptFailed(const QString& message);
    void xmlOpened(const QString& name);
    void xmlClosed();
    void xmlFailed(const QString& message);

private:
    /// Result slots of the jobs, read on the UI thread after the job reports
    /// itself finished.
    struct ScriptSlot
    {
        std::shared_ptr<OpenScript> script;
    };

    struct XmlSlot
    {
        std::shared_ptr<OpenXml> xml;
    };

    void onJobFinished(quint64 id);
    void adoptScript(quint64 id);
    void adoptXml(quint64 id);

    JobsPart& m_jobs;
    ProjectPart& m_project;
    SessionBytes m_sessionBytes;
    std::shared_ptr<const OpenScript> m_script;
    std::shared_ptr<ScriptSlot> m_scriptSlot;
    u64 m_scriptJob = 0;
    std::shared_ptr<const OpenXml> m_xml;
    std::shared_ptr<XmlSlot> m_xmlSlot;
    u64 m_xmlJob = 0;
};

} // namespace th::app
