#include "edit_sessions.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>

namespace th::app {

Result<EditSessions::StepResult> EditSessions::step(const Session& base, const std::filesystem::path& path,
                                                    const std::filesystem::path& relative, StepKind kind,
                                                    const lab::EditRequest& request,
                                                    const lab::TemplateLookup& templates, const std::string& label,
                                                    const std::vector<lab::EditRequest>& batch)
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
    Result<lab::SessionEdit> edit = kind == StepKind::Apply && !batch.empty() ? session->applyBatch(label, batch)
                                    : kind == StepKind::Apply                 ? session->apply(request)
                                    : kind == StepKind::Undo                  ? session->undo()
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
    case lab::EditRequest::Kind::Text: return std::nullopt;
    }
    return std::nullopt;
}

std::optional<std::vector<EditSessions::MapStep>> EditSessions::mapStepsOf(const lab::SessionEdit& edit, StepKind kind)
{
    if (!edit.isBatch()) {
        std::optional<MapStep> one = mapStepOf(edit, kind);
        if (!one) {
            return std::nullopt;
        }
        return std::vector<MapStep>{*one};
    }
    std::vector<MapStep> steps;
    steps.reserve(edit.parts.size());
    for (const lab::SessionEdit& part : edit.parts) {
        std::optional<MapStep> one = mapStepOf(part, kind);
        if (!one) {
            return std::nullopt;
        }
        steps.push_back(*one);
    }
    // a batch taken back takes its last part back first
    if (kind == StepKind::Undo) {
        std::reverse(steps.begin(), steps.end());
    }
    return steps;
}

EditSessions::MapSelection EditSessions::selectionAfter(const lab::SessionEdit& edit, StepKind kind,
                                                        MapSelection selection)
{
    const std::vector<lab::SessionEdit> single{edit};
    const std::vector<lab::SessionEdit>& parts = edit.isBatch() ? edit.parts : single;
    const auto selected = [&selection](u32 id) {
        return std::find(selection.ids.begin(), selection.ids.end(), id) != selection.ids.end();
    };
    const bool undo = kind == StepKind::Undo;
    std::vector<u32> gone;
    std::vector<std::pair<u32, u32>> copies; // the copy, its original
    for (const lab::SessionEdit& part : parts) {
        const lab::EditRequest& request = part.request;
        const bool entity = request.locator.kind == lab::EditLocator::Kind::Entity;
        switch (request.kind) {
        case lab::EditRequest::Kind::Add:
            if (request.newId == 0) {
                break;
            }
            if (undo) {
                gone.push_back(request.newId);
            } else if (!edit.isBatch()) {
                // a new entity from a template takes the selection alone
                return MapSelection{{request.newId}, request.newId};
            }
            break;
        case lab::EditRequest::Kind::Copy:
            if (entity && request.newId != 0) {
                if (undo) {
                    gone.push_back(request.newId);
                } else {
                    copies.emplace_back(request.newId, request.locator.entity);
                }
            }
            break;
        case lab::EditRequest::Kind::Remove:
            if (entity && !undo) {
                gone.push_back(request.locator.entity);
            }
            break;
        case lab::EditRequest::Kind::Set:
        case lab::EditRequest::Kind::Text: break;
        }
    }
    // the copies of selected entities take the selection over
    if (std::any_of(copies.begin(), copies.end(), [&](const auto& copy) { return selected(copy.second); })) {
        MapSelection out;
        for (const auto& [copy, original] : copies) {
            out.ids.push_back(copy);
            if (original == selection.current) {
                out.current = copy;
            }
        }
        if (out.current == 0) {
            out.current = out.ids.front();
        }
        return out;
    }
    if (gone.empty()) {
        return selection;
    }
    const auto went = [&gone](u32 id) { return std::find(gone.begin(), gone.end(), id) != gone.end(); };
    // every selected entity a copy taken back: the originals come back
    if (undo && !selection.ids.empty() && std::all_of(selection.ids.begin(), selection.ids.end(), went)) {
        MapSelection out;
        for (const lab::SessionEdit& part : parts) {
            const lab::EditRequest& request = part.request;
            if (request.kind != lab::EditRequest::Kind::Copy ||
                request.locator.kind != lab::EditLocator::Kind::Entity ||
                std::find(selection.ids.begin(), selection.ids.end(), request.newId) == selection.ids.end()) {
                continue;
            }
            out.ids.push_back(request.locator.entity);
            if (request.newId == selection.current) {
                out.current = request.locator.entity;
            }
        }
        if (!out.ids.empty()) {
            if (out.current == 0) {
                out.current = out.ids.front();
            }
            return out;
        }
    }
    std::erase_if(selection.ids, went);
    if (went(selection.current)) {
        selection.current = selection.ids.empty() ? 0 : selection.ids.front();
    }
    return selection;
}

lab::EditRequest EditSessions::textRequest(const text::StringTable& table, const text::StringRow& row,
                                           text::Language language, std::string value)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Text;
    request.key = table.tag + "@" + row.scene + "@" + row.id;
    request.language = str::toLower(text::languageName(language));
    request.value.text = std::move(value);
    return request;
}

bool EditSessions::setsText(const lab::SessionEdit& edit)
{
    const auto text = [](const lab::SessionEdit& part) { return part.request.kind == lab::EditRequest::Kind::Text; };
    return text(edit) || std::any_of(edit.parts.begin(), edit.parts.end(), text);
}

Result<std::vector<text::StringTable>> EditSessions::tablesOf(const Session& session, const std::filesystem::path& path,
                                                              const std::filesystem::path& relative)
{
    if (session) {
        return text::readStringTables(session->bytes(), relative, path);
    }
    // as installed: a pack is mapped, so only the pages of its text items
    // are read; a .8ld file is small
    if (str::iequals(file::extension(relative), "8ld")) {
        Result<Bytes> data = file::readAll(path);
        if (!data) {
            return data.error();
        }
        return text::readStringTables(*data, relative, path);
    }
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return pack.error();
    }
    return text::readStringTables(pack->bytes(), relative, path);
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
    const auto sets = [&](const lab::SessionEdit& edit) {
        if (edit.isBatch() || edit.request.kind != lab::EditRequest::Kind::Set || !(edit.request.locator == locator)) {
            return false;
        }
        return locator.kind == lab::EditLocator::Kind::Walk || edit.request.field == field;
    };
    // a batch counts by its parts
    return std::any_of(session->edits().begin(), session->edits().end(), [&](const lab::SessionEdit& edit) {
        return sets(edit) || std::any_of(edit.parts.begin(), edit.parts.end(), sets);
    });
}

bool EditSessions::editedText(std::string_view file, std::string_view key, text::Language language) const
{
    return editedText(file, key, std::optional<text::Language>(language));
}

bool EditSessions::editedText(std::string_view file, std::string_view key) const
{
    return editedText(file, key, std::optional<text::Language>());
}

bool EditSessions::editedText(std::string_view file, std::string_view key, std::optional<text::Language> language) const
{
    const Session session = find(file);
    if (!session) {
        return false;
    }
    const std::string wanted = text::normalisedKey(key);
    const std::string name = language ? str::toLower(text::languageName(*language)) : std::string();
    const auto sets = [&](const lab::SessionEdit& edit) {
        return edit.request.kind == lab::EditRequest::Kind::Text && (!language || edit.request.language == name) &&
               text::normalisedKey(edit.request.key) == wanted;
    };
    return std::any_of(session->edits().begin(), session->edits().end(), [&](const lab::SessionEdit& edit) {
        return sets(edit) || std::any_of(edit.parts.begin(), edit.parts.end(), sets);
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
