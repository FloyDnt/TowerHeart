#include "edit_sessions.hpp"

#include <th/core/file.hpp>

#include <algorithm>

namespace th::app {

Result<EditSessions::StepResult> EditSessions::step(const Session& base, const std::filesystem::path& path,
                                                    const std::filesystem::path& relative, StepKind kind,
                                                    const lab::EditRequest& request,
                                                    const lab::TemplateLookup& templates)
{
    std::optional<lab::EditSession> session;
    if (base) {
        session = *base;
    } else {
        if (kind != StepKind::Apply) {
            return Error("the file holds no edit to undo or redo");
        }
        Result<Bytes> data = file::readAll(path);
        if (!data) {
            return data.error();
        }
        Result<lab::EditSession> opened = lab::EditSession::open(std::move(*data), relative);
        if (!opened) {
            return opened.error();
        }
        session = std::move(*opened);
    }
    session->setTemplateLookup(templates);
    Result<lab::SessionEdit> edit = kind == StepKind::Apply  ? session->apply(request)
                                    : kind == StepKind::Undo ? session->undo()
                                                             : session->redo();
    if (!edit) {
        return edit.error();
    }
    return StepResult{std::move(*session), std::move(*edit)};
}

std::optional<EditSessions::MapStep> EditSessions::mapStepOf(const lab::SessionEdit& edit, StepKind kind)
{
    const lab::EditRequest& request = edit.request;
    if (request.kind == lab::EditRequest::Kind::Add) {
        // taken back, the new entity's instances go; put in, the scene needs
        // its model, which the context finds among the instances or reads
        // the map again for
        if (kind == StepKind::Undo && request.newId != 0) {
            return MapStep{MapStep::Kind::Remove, request.newId, 0};
        }
        return std::nullopt;
    }
    if (request.locator.kind != lab::EditLocator::Kind::Entity) {
        return std::nullopt;
    }
    const u32 id = request.locator.entity;
    switch (request.kind) {
    case lab::EditRequest::Kind::Set:
        // the logged field is the schema path it resolved to; the position and
        // the rotation are all an instance matrix is made of besides the scale
        if (request.field == "20" || request.field == "21") {
            return MapStep{MapStep::Kind::Move, id, 0};
        }
        return std::nullopt;
    case lab::EditRequest::Kind::Copy:
        if (request.newId == 0) {
            return std::nullopt; // a logged copy always names the id it gave
        }
        if (kind == StepKind::Undo) {
            return MapStep{MapStep::Kind::Remove, request.newId, 0};
        }
        return MapStep{MapStep::Kind::Add, request.newId, id};
    case lab::EditRequest::Kind::Remove:
        if (kind == StepKind::Undo) {
            return std::nullopt;
        }
        return MapStep{MapStep::Kind::Remove, id, 0};
    case lab::EditRequest::Kind::Add: return std::nullopt; // handled above
    }
    return std::nullopt;
}

void EditSessions::adopt(const std::string& file, Session session, StepKind kind)
{
    m_sessions[file] = std::move(session);
    if (kind == StepKind::Undo) {
        const auto last = std::find(m_order.rbegin(), m_order.rend(), file);
        if (last != m_order.rend()) {
            m_order.erase(std::next(last).base());
        }
    } else {
        m_order.push_back(file);
    }
}

EditSessions::Session EditSessions::find(std::string_view file) const
{
    const auto found = m_sessions.find(file);
    return found != m_sessions.end() ? found->second : nullptr;
}

bool EditSessions::dirty() const
{
    return std::any_of(m_sessions.begin(), m_sessions.end(),
                       [](const auto& entry) { return entry.second && entry.second->dirty(); });
}

std::vector<std::string> EditSessions::dirtyFiles() const
{
    std::vector<std::string> out;
    for (const auto& [file, session] : m_sessions) {
        if (session && session->dirty()) {
            out.push_back(file);
        }
    }
    return out;
}

std::vector<EditSessions::Session> EditSessions::sessions() const
{
    std::vector<Session> out;
    out.reserve(m_sessions.size());
    for (const auto& entry : m_sessions) {
        out.push_back(entry.second);
    }
    return out;
}

bool EditSessions::edited(std::string_view file, const lab::EditLocator& locator, std::string_view field) const
{
    const Session session = find(file);
    if (!session) {
        return false;
    }
    return std::any_of(session->edits().begin(), session->edits().end(), [&](const lab::SessionEdit& edit) {
        if (edit.request.kind != lab::EditRequest::Kind::Set || !(edit.request.locator == locator)) {
            return false;
        }
        return locator.kind == lab::EditLocator::Kind::Walk || edit.request.field == field;
    });
}

std::vector<EditSessions::HistoryStep> EditSessions::history() const
{
    std::vector<HistoryStep> out;
    std::map<std::string, size_t, std::less<>> seen;
    for (const std::string& file : m_order) {
        const Session session = find(file);
        const size_t index = seen[file]++;
        if (session && index < session->edits().size()) {
            out.push_back({file, session->edits()[index].label()});
        }
    }
    return out;
}

void EditSessions::markSaved(const std::string& file)
{
    const auto found = m_sessions.find(file);
    if (found == m_sessions.end() || !found->second) {
        return;
    }
    auto saved = std::make_shared<lab::EditSession>(*found->second);
    saved->markSaved();
    found->second = std::move(saved);
}

void EditSessions::discard(std::string_view file)
{
    if (const auto found = m_sessions.find(file); found != m_sessions.end()) {
        m_sessions.erase(found);
    }
    m_order.erase(std::remove(m_order.begin(), m_order.end(), file), m_order.end());
}

void EditSessions::clear()
{
    m_sessions.clear();
    m_order.clear();
}

} // namespace th::app
