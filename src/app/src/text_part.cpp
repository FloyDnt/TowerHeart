#include "text_part.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <filesystem>
#include <tuple>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

} // namespace

TextPart::TextPart(JobsPart& jobs, ProjectPart& project, const EditsPart& edits, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project), m_edits(edits)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &TextPart::onJobFinished);
}

void TextPart::onJobFinished(quint64 id)
{
    if (id == m_textJob) {
        adoptText(id);
    } else if (id == m_textRefreshJob) {
        adoptTextRefresh(id);
    }
}

void TextPart::open()
{
    if (!m_project.file() || m_text || m_textJob != 0) {
        return; // read once per project
    }
    const std::filesystem::path root = m_project.file()->gameRoot;
    auto slot = std::make_shared<TextSlot>();
    m_textSlot = slot;
    m_textJob =
        m_jobs.runTracked(QStringLiteral("Reading the string tables"),
                          [root, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              auto data = std::make_shared<TextData>();
                              Result<text::LocalizationIndex> strings = text::LocalizationIndex::build(
                                  root, std::nullopt, [&progress, &cancel](float fraction, const std::string& what) {
                                      if (!cancel.cancelled()) {
                                          progress(fraction * 0.95f, what);
                                      }
                                  });
                              if (cancel.cancelled()) {
                                  return Status(Error(kCancelledMessage));
                              }
                              if (!strings) {
                                  return Status(strings.error());
                              }
                              data->strings = std::move(*strings);
                              progress(0.97f, "reading the quests");
                              Result<std::vector<quest::Quest>> quests =
                                  quest::loadQuests(root / file::fromUtf8(kQuestFile));
                              if (!quests) {
                                  return Status(quests.error());
                              }
                              data->quests = std::move(*quests);
                              slot->text = std::move(data);
                              progress(1.0f, "done");
                              return Status::success();
                          });
}

void TextPart::close()
{
    m_jobs.cancel(m_textJob);
    m_textJob = 0;
    m_textSlot.reset();
    m_jobs.cancel(m_textRefreshJob);
    m_textRefreshJob = 0;
    m_textRefreshSlot.reset();
    m_textStale.clear();
    if (m_text) {
        m_text.reset();
        emit textClosed();
    }
}

void TextPart::adoptText(quint64 id)
{
    m_textJob = 0;
    const std::shared_ptr<TextSlot> slot = std::move(m_textSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->text) {
        emit textFailed(info->message.empty() ? QStringLiteral("the string tables produced nothing")
                                              : QString::fromStdString(info->message));
        return;
    }
    m_text = slot->text;
    emit textOpened();
    // the tables were read from the installation: a file edited meanwhile is
    // read again from its session
    for (const EditSessions::Session& session : m_edits.sessions().sessions()) {
        if (session) {
            const std::string file = file::toUtf8(session->relativePath());
            if (str::iequals(file, kQuestFile)) {
                refreshQuests();
            }
            if (holdsTables(file)) {
                refreshText(file);
            }
        }
    }
}

std::string TextPart::tableFile(const text::StringTable& table) const
{
    return m_project.editKey(table.path);
}

bool TextPart::holdsTables(const std::string& file) const
{
    if (!m_text) {
        return false;
    }
    const std::vector<text::StringTable>& tables = m_text->strings.tables();
    return std::any_of(tables.begin(), tables.end(),
                       [&](const text::StringTable& table) { return str::iequals(tableFile(table), file); });
}

void TextPart::followFile(const std::string& file)
{
    if (str::iequals(file, kQuestFile)) {
        refreshQuests();
    }
    if (holdsTables(file)) {
        refreshText(file);
    }
}

void TextPart::refreshQuests()
{
    if (!m_text || !m_project.file()) {
        return;
    }
    // 82 records of 24 KB: read here, on the interface thread
    const EditSessions::Session session = m_edits.sessions().find(kQuestFile);
    Result<std::vector<quest::Quest>> quests =
        session ? quest::parseQuests(session->bytes())
                : quest::loadQuests(m_project.file()->gameRoot / file::fromUtf8(kQuestFile));
    if (!quests) {
        log::error("text", "the edited quest file does not read: {}", quests.error().message);
        return;
    }
    auto data = std::make_shared<TextData>(*m_text);
    data->quests = std::move(*quests);
    m_text = std::move(data);
    log::info("text", "the quests read again from the edits");
    emit textEdited({QString::fromUtf8(kQuestFile)});
}

void TextPart::refreshText(const std::string& file)
{
    m_textStale.insert(file);
    startTextRefresh();
}

void TextPart::startTextRefresh()
{
    if (m_textRefreshJob != 0 || m_textStale.empty() || !m_text || !m_project.file()) {
        return;
    }
    auto slot = std::make_shared<TextRefreshSlot>();
    slot->base = m_text;
    slot->files.assign(m_textStale.begin(), m_textStale.end());
    m_textStale.clear();
    std::vector<std::tuple<std::string, EditSessions::Session, std::filesystem::path>> files;
    for (const std::string& file : slot->files) {
        files.emplace_back(file, m_edits.sessions().find(file), m_project.file()->gameRoot / file::fromUtf8(file));
    }
    m_textRefreshSlot = slot;
    // a copy of the tables of the installation and a parse of the edited
    // ones: work for a worker, not for the interface thread
    m_textRefreshJob =
        m_jobs.runTracked(QStringLiteral("Reading the edited string tables"),
                          [slot, files](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              auto data = std::make_shared<TextData>(*slot->base);
                              for (size_t i = 0; i < files.size(); ++i) {
                                  if (cancel.cancelled()) {
                                      return Status(Error(kCancelledMessage));
                                  }
                                  const auto& [file, session, path] = files[i];
                                  progress(static_cast<float>(i) / static_cast<float>(files.size()), file);
                                  Result<std::vector<text::StringTable>> tables =
                                      EditSessions::tablesOf(session, path, file::fromUtf8(file));
                                  if (!tables) {
                                      return Status(Error(file + ": " + tables.error().message));
                                  }
                                  data->strings.replaceTables(path, std::move(*tables));
                              }
                              slot->text = std::move(data);
                              progress(1.0f, "done");
                              return Status::success();
                          });
}

void TextPart::adoptTextRefresh(quint64 id)
{
    m_textRefreshJob = 0;
    const std::shared_ptr<TextRefreshSlot> slot = std::move(m_textRefreshSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (info && info->state == JobState::Finished && slot && slot->text) {
        if (m_text == slot->base) {
            m_text = slot->text;
            QStringList files;
            for (const std::string& file : slot->files) {
                files << QString::fromStdString(file);
            }
            log::info("text", "the tables of {} read again from the edits",
                      files.join(QStringLiteral(", ")).toStdString());
            emit textEdited(files);
        } else if (m_text) {
            // the tables were read again from the installation meanwhile
            m_textStale.insert(slot->files.begin(), slot->files.end());
        }
    } else if (info && info->state == JobState::Failed) {
        log::error("text", "the edited string tables do not read: {}", info->message);
    }
    startTextRefresh();
}

} // namespace th::app
