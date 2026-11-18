#pragma once

#include "edits_part.hpp"
#include "project_part.hpp"

#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <set>
#include <string>
#include <vector>

namespace th::app {

/// The text side of the installation: every string table and the quest
/// records, read once per project, and the tables of an edited file read again
/// from its session after every step of it. Both text documents and the
/// inspector read the same copy. A part of AppContext.
class TextPart : public QObject
{
    Q_OBJECT
public:
    /// The string tables and the quests, as one copy every reader shares.
    struct TextData
    {
        text::LocalizationIndex strings;
        std::vector<quest::Quest> quests;
    };

    /// The quest records, relative to the installation root. The same bytes
    /// sit in the system pack as item 70.99; this file is the one the reader
    /// and the script keys name.
    static constexpr const char* kQuestFile = "Resources/System_Quests.spf";

    TextPart(JobsPart& jobs, ProjectPart& project, const EditsPart& edits, QObject* parent = nullptr);

    /// Reads the string tables and the quests on the worker pool (a row in
    /// Jobs) and publishes them with textOpened(). Reading them means opening
    /// every pack of the installation, so a second call while one is loaded or
    /// on its way does nothing.
    void open();
    void close();

    /// The tables and quests, or null while they are not read yet. The tables
    /// of an edited file follow its session: after every step of it they are
    /// read again from the session bytes into a new copy (textEdited()).
    [[nodiscard]] const std::shared_ptr<const TextData>& data() const { return m_text; }
    /// The file of a table as the sessions name it, its path below the game
    /// root ("Language/D1_MAIN.8ld").
    [[nodiscard]] std::string tableFile(const text::StringTable& table) const;
    /// A read is under way and textOpened() is still to come.
    [[nodiscard]] bool loading() const { return m_textJob != 0; }

    /// The bytes of `file` (its key) changed with a step or a discard of its
    /// session: its tables, when the text data holds any, are read again, and
    /// so are the quests when it is the quest file.
    void followFile(const std::string& file);

signals:
    void textOpened();
    void textClosed();
    void textFailed(const QString& message);
    /// The tables of these files were read again from their sessions after a
    /// step, an undo or a discard: data() holds the new rows.
    void textEdited(const QStringList& files);

private:
    /// Result slot of the text job, read on the UI thread after the job
    /// reports itself finished.
    struct TextSlot
    {
        std::shared_ptr<TextData> text;
    };

    /// Result slot of a refresh of the tables of edited files: the text data
    /// the job copied, the copy with the files read again, and the files.
    struct TextRefreshSlot
    {
        std::shared_ptr<const TextData> base;
        std::shared_ptr<TextData> text;
        std::vector<std::string> files;
    };

    void onJobFinished(quint64 id);
    void adoptText(quint64 id);
    void adoptTextRefresh(quint64 id);
    /// Whether a table of the text data was read from the file (its key).
    [[nodiscard]] bool holdsTables(const std::string& file) const;
    /// Asks for the tables of the file to be read again from its session;
    /// startTextRefresh() runs the job when none runs.
    void refreshText(const std::string& file);
    void startTextRefresh();
    /// The quests read again from the session of the quest file (the
    /// installed file after a discard) into a new copy of the text data,
    /// published with textEdited().
    void refreshQuests();

    JobsPart& m_jobs;
    ProjectPart& m_project;
    const EditsPart& m_edits;
    std::shared_ptr<const TextData> m_text;
    std::shared_ptr<TextSlot> m_textSlot;
    u64 m_textJob = 0;
    /// Files whose tables are to be read again, and the one job that does it
    /// (refreshText()): the files asked while it runs go into the next one.
    std::set<std::string> m_textStale;
    std::shared_ptr<TextRefreshSlot> m_textRefreshSlot;
    u64 m_textRefreshJob = 0;
};

} // namespace th::app
