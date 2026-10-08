#include <th/core/file.hpp>
#include <th/export/cutscene_clock.hpp>
#include <th/export/cutscene_view.hpp>

#include <algorithm>
#include <cmath>

namespace th::exporter {
namespace {

/// Of two cues started by now, the one that started later; the file order
/// breaks a tie, the way the editor lists two cuts at the same time.
bool later(const CutsceneCue& a, const CutsceneCue* b)
{
    return b == nullptr || a.start > b->start || (a.start == b->start && a.index > b->index);
}

/// How far a cue of `length` seconds started at `start` has run at `time`,
/// 0..1; a cue of no length is over the moment it starts.
f32 progress(const CutsceneCue& cue, f32 time)
{
    if (cue.length <= 0.0f) {
        return 1.0f;
    }
    return std::clamp((time - cue.start) / cue.length, 0.0f, 1.0f);
}

} // namespace

CutsceneClock::CutsceneClock(const map::CutsceneTrack& track, const map::Map* map, const LineLength& lineLength)
{
    m_cues.reserve(track.events.size());
    m_cameraUsable.reserve(track.events.size());
    f32 end = 0.0f;
    bool hasEnd = false;
    for (size_t i = 0; i < track.events.size(); ++i) {
        const map::CutsceneEvent& event = track.events[i];
        CutsceneCue cue;
        cue.event = &event;
        cue.index = i;
        cue.start = event.hasTime ? std::max(event.time, 0.0f) : 0.0f;
        bool usable = false;
        switch (event.recordClass) {
        case map::cutsceneEvent::kDialogue: {
            const f32 spoken = lineLength ? lineLength(event) : 0.0f;
            cue.length = spoken > 0.0f ? spoken : kCutsceneLineSeconds;
            break;
        }
        case map::cutsceneEvent::kFadeIn:
        case map::cutsceneEvent::kFadeOut: cue.length = std::max(event.duration, 0.0f); break;
        case map::cutsceneEvent::kShake:
            cue.length = event.duration > 0.0f ? event.duration : kCutsceneShakeSeconds;
            break;
        case map::cutsceneEvent::kCamera: {
            const map::MapCamera* camera = map != nullptr ? findMapCamera(*map, event.cameraId) : nullptr;
            usable = event.cameraId != 0 && (map == nullptr || (camera != nullptr && camera->hasTransform));
            break;
        }
        case map::cutsceneEvent::kEnd:
            if (event.hasTime && event.time > 0.0f && event.time < kCutsceneNoEnd) {
                end = event.time;
                hasEnd = true;
            }
            break;
        default: break;
        }
        m_cues.push_back(cue);
        m_cameraUsable.push_back(usable);
    }
    if (hasEnd) {
        m_length = end;
        return;
    }
    for (const CutsceneCue& cue : m_cues) {
        if (cue.event->recordClass != map::cutsceneEvent::kEnd) {
            m_length = std::max(m_length, cue.start + cue.length);
        }
    }
}

CutsceneMoment CutsceneClock::at(f32 time) const
{
    CutsceneMoment moment;
    moment.time = time;
    for (size_t i = 0; i < m_cues.size(); ++i) {
        const CutsceneCue& cue = m_cues[i];
        if (cue.start > time) {
            continue;
        }
        if (later(cue, moment.current)) {
            moment.current = &cue;
        }
        switch (cue.event->recordClass) {
        case map::cutsceneEvent::kCamera:
            if (m_cameraUsable[i] && later(cue, moment.camera)) {
                moment.camera = &cue;
            }
            break;
        case map::cutsceneEvent::kDialogue:
            if (time < cue.start + cue.length && later(cue, moment.line)) {
                moment.line = &cue;
            }
            break;
        case map::cutsceneEvent::kFadeIn:
        case map::cutsceneEvent::kFadeOut:
            if (later(cue, moment.fade)) {
                moment.fade = &cue;
            }
            break;
        case map::cutsceneEvent::kShake:
            if (time < cue.start + cue.length && later(cue, moment.shake)) {
                moment.shake = &cue;
            }
            break;
        default: break;
        }
    }
    if (moment.camera != nullptr) {
        // the next camera event at a later time: the earliest such time, and
        // the first event of the file at it
        for (size_t i = 0; i < m_cues.size(); ++i) {
            const CutsceneCue& cue = m_cues[i];
            if (!m_cameraUsable[i] || cue.start <= moment.camera->start) {
                continue;
            }
            if (moment.nextCamera == nullptr || cue.start < moment.nextCamera->start) {
                moment.nextCamera = &cue;
            }
        }
        if (moment.nextCamera != nullptr) {
            const f32 span = moment.nextCamera->start - moment.camera->start;
            moment.glide = std::clamp((time - moment.camera->start) / span, 0.0f, 1.0f);
        }
    }
    if (moment.fade != nullptr) {
        // a fade out covers the picture over its length and leaves it covered
        // until the next fade; a fade in starts covered and clears it
        const f32 done = progress(*moment.fade, time);
        const bool out = moment.fade->event->recordClass == map::cutsceneEvent::kFadeOut;
        moment.cover = out ? done : 1.0f - done;
        moment.coverColor = moment.fade->event->color & 0xFFFFFFu;
    }
    if (moment.shake != nullptr) {
        moment.shakeStrength = 1.0f - progress(*moment.shake, time);
    }
    return moment;
}

std::vector<const CutsceneCue*> CutsceneClock::firedBetween(f32 from, f32 to) const
{
    std::vector<const CutsceneCue*> fired;
    for (const CutsceneCue& cue : m_cues) {
        if (cue.start >= from && cue.start < to) {
            fired.push_back(&cue);
        }
    }
    return fired;
}

Vec3 cutsceneShakeOffset(const CutsceneMoment& moment)
{
    if (moment.shakeStrength <= 0.0f) {
        return {};
    }
    // a tenth of a unit at the start of a shake: enough to read as a jolt,
    // little enough that the shot stays the shot of the camera record
    const f32 amplitude = 0.1f * moment.shakeStrength;
    const f32 t = moment.time;
    return {amplitude * std::sin(t * 41.0f), amplitude * std::sin(t * 53.0f + 1.0f),
            amplitude * std::sin(t * 37.0f + 2.0f)};
}

CutsceneEye cutsceneEye(const map::Map& map, const CutsceneMoment& moment, bool glide)
{
    CutsceneEye eye;
    if (moment.camera == nullptr) {
        return eye;
    }
    eye.camera = findMapCamera(map, moment.camera->event->cameraId);
    if (eye.camera == nullptr) {
        return eye;
    }
    eye.position = eye.camera->position;
    eye.forward = eye.camera->forward;
    if (glide && moment.nextCamera != nullptr) {
        eye.toward = findMapCamera(map, moment.nextCamera->event->cameraId);
    }
    if (eye.toward != nullptr && eye.toward != eye.camera) {
        const f32 k = moment.glide;
        const Vec3& a = eye.camera->position;
        const Vec3& b = eye.toward->position;
        eye.position = {a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k};
        const Vec3& u = eye.camera->forward;
        const Vec3& v = eye.toward->forward;
        const Vec3 mixed{u.x + (v.x - u.x) * k, u.y + (v.y - u.y) * k, u.z + (v.z - u.z) * k};
        const f32 size = std::sqrt(mixed.x * mixed.x + mixed.y * mixed.y + mixed.z * mixed.z);
        // two opposite directions mix to nothing halfway; the first one holds
        if (size > 1e-4f) {
            eye.forward = {mixed.x / size, mixed.y / size, mixed.z / size};
        }
    }
    const Vec3 shake = cutsceneShakeOffset(moment);
    eye.position = {eye.position.x + shake.x, eye.position.y + shake.y, eye.position.z + shake.z};
    return eye;
}

Result<audio::AudioClip> cutsceneVoice(const std::filesystem::path& gameRoot, std::string_view key)
{
    const std::string relative = cutsceneVoiceFile(gameRoot, key);
    if (relative.empty()) {
        return Error("no voice file for " + std::string(key));
    }
    Result<Bytes> data = file::readAll(gameRoot / file::fromUtf8(relative));
    if (!data) {
        return data.error();
    }
    return audio::decodeMp3(*data, relative);
}

} // namespace th::exporter
