#include "cutscene_part.hpp"

#include <algorithm>

namespace th::app {

CutscenePart::CutscenePart(const ProjectPart& project, const MapPart& map, const TextPart& text, QObject* parent)
    : QObject(parent), m_project(project), m_map(map), m_text(text)
{}

void CutscenePart::select(const CutsceneSelection& selection)
{
    const std::shared_ptr<const map::Map>& file = m_map.file();
    CutsceneSelection wanted = selection;
    const size_t bodies = file ? file->cutsceneBodies.size() : 0;
    if (wanted.body < 0 || static_cast<size_t>(wanted.body) >= bodies) {
        wanted = {};
    } else {
        const map::CutsceneBody& body = file->cutsceneBodies[static_cast<size_t>(wanted.body)];
        if (wanted.track < 0 || static_cast<size_t>(wanted.track) >= body.tracks.size()) {
            wanted.track = -1;
            wanted.event = -1;
        } else {
            const map::CutsceneTrack& track = body.tracks[static_cast<size_t>(wanted.track)];
            if (wanted.event < 0 || static_cast<size_t>(wanted.event) >= track.events.size()) {
                wanted.event = -1;
            }
        }
    }
    if (wanted == m_cutscene) {
        return;
    }
    m_cutscene = wanted;
    emit cutsceneSelected();
}

const map::CutsceneBody* CutscenePart::body() const
{
    const std::shared_ptr<const map::Map>& file = m_map.file();
    if (!file || m_cutscene.body < 0 || static_cast<size_t>(m_cutscene.body) >= file->cutsceneBodies.size()) {
        return nullptr;
    }
    return &file->cutsceneBodies[static_cast<size_t>(m_cutscene.body)];
}

const map::CutsceneTrack* CutscenePart::track() const
{
    const map::CutsceneBody* body = this->body();
    if (body == nullptr || m_cutscene.track < 0 || static_cast<size_t>(m_cutscene.track) >= body->tracks.size()) {
        return nullptr;
    }
    return &body->tracks[static_cast<size_t>(m_cutscene.track)];
}

const map::CutsceneEvent* CutscenePart::event() const
{
    const map::CutsceneTrack* track = this->track();
    if (track == nullptr || m_cutscene.event < 0 || static_cast<size_t>(m_cutscene.event) >= track->events.size()) {
        return nullptr;
    }
    return &track->events[static_cast<size_t>(m_cutscene.event)];
}

std::vector<u32> CutscenePart::bodyCameras() const
{
    std::vector<u32> ids;
    const map::CutsceneBody* body = this->body();
    if (body == nullptr) {
        return ids;
    }
    if (body->cameraId != 0) {
        ids.push_back(body->cameraId);
    }
    for (const map::CutsceneTrack& track : body->tracks) {
        for (const map::CutsceneEvent& event : track.events) {
            if (event.cameraId != 0 && std::find(ids.begin(), ids.end(), event.cameraId) == ids.end()) {
                ids.push_back(event.cameraId);
            }
        }
    }
    return ids;
}

exporter::CutsceneContext CutscenePart::context() const
{
    exporter::CutsceneContext context;
    context.map = m_map.file().get();
    if (const std::shared_ptr<const TextPart::TextData>& text = m_text.data()) {
        context.strings = &text->strings;
        context.language = text->strings.language();
    }
    if (m_project.file()) {
        context.gameRoot = m_project.file()->gameRoot;
    }
    return context;
}

} // namespace th::app
