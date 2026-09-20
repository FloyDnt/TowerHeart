#include <th/core/strings.hpp>
#include <th/export/cutscene_view.hpp>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace th::exporter {
namespace {

std::string position(const Vec3& v)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << "(" << v.x << ", " << v.y << ", " << v.z << ")";
    return out.str();
}

/// The colour a fade goes from or to. A record that leaves field 30 out fades
/// from black, and the whites of the game are written both ways.
std::string fadeColor(u32 color)
{
    if (color == 0) {
        return "black";
    }
    if ((color & 0xFFFFFFu) == 0xFFFFFFu) {
        return "white";
    }
    std::ostringstream out;
    out << "#" << std::hex << std::setw(6) << std::setfill('0') << (color & 0xFFFFFFu);
    return out.str();
}

/// First line of a Lua chunk, short enough for one row.
std::string firstLine(const std::string& source, size_t limit)
{
    const size_t end = source.find('\n');
    std::string line = str::trim(end == std::string::npos ? source : source.substr(0, end));
    if (line.size() > limit) {
        line = line.substr(0, limit) + "...";
    }
    return line;
}

/// The tag of a key: everything before the first '@', which is both the
/// dictionary and the folder the voice files of that scene sit in.
std::string keyTag(std::string_view key)
{
    const size_t at = key.find('@');
    return std::string(at == std::string_view::npos ? key : key.substr(0, at));
}

} // namespace

std::string cutsceneSeconds(f32 value)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << value;
    return out.str();
}

std::string cutsceneClassName(u8 recordClass)
{
    switch (recordClass) {
    case map::cutsceneEvent::kAnimation: return "animation";
    case map::cutsceneEvent::kFace: return "face";
    case map::cutsceneEvent::kShake: return "shake";
    case map::cutsceneEvent::kFadeIn: return "fade in";
    case map::cutsceneEvent::kCamera: return "camera";
    case map::cutsceneEvent::kScript: return "script";
    case map::cutsceneEvent::kDialogue: return "dialogue";
    case map::cutsceneEvent::kSound: return "sound";
    case map::cutsceneEvent::kFadeOut: return "fade out";
    case map::cutsceneEvent::kEnd: return "end";
    case map::cutsceneEvent::kSpawnMinion: return "spawn";
    case map::cutsceneEvent::kCenter: return "centre";
    case map::cutsceneEvent::kVideo: return "video";
    default: break;
    }
    return "class " + std::to_string(static_cast<unsigned>(recordClass));
}

const map::MapCamera* findMapCamera(const map::Map& map, u32 id)
{
    for (const map::MapCamera& camera : map.cameras) {
        if (camera.id == id) {
            return &camera;
        }
    }
    return nullptr;
}

const map::CutsceneBody* findCutsceneBody(const map::Map& map, std::string_view name)
{
    for (const map::CutsceneBody& body : map.cutsceneBodies) {
        if (str::iequals(body.name, name)) {
            return &body;
        }
    }
    return nullptr;
}

f32 cutsceneTrackLength(const map::CutsceneTrack& track)
{
    for (const map::CutsceneEvent& event : track.events) {
        if (event.recordClass == map::cutsceneEvent::kEnd && event.hasTime) {
            return event.time;
        }
    }
    return 0.0f;
}

std::string cutsceneEventTime(const map::CutsceneEvent& event)
{
    return event.hasTime ? cutsceneSeconds(event.time) : std::string("-");
}

std::string cutsceneVoiceFile(const std::filesystem::path& gameRoot, std::string_view key)
{
    if (gameRoot.empty() || key.find('@') == std::string_view::npos) {
        return {};
    }
    const std::string relative = "Language/ENGLISH/" + keyTag(key) + "/" + std::string(key) + ".mp3";
    std::error_code ec;
    return std::filesystem::exists(gameRoot / std::filesystem::path(relative), ec) ? relative : std::string();
}

CutsceneEventView viewCutsceneEvent(const CutsceneContext& context, const map::CutsceneEvent& event)
{
    CutsceneEventView view;
    view.event = &event;
    view.kind = cutsceneClassName(event.recordClass);
    view.actor = event.actor;

    switch (event.recordClass) {
    case map::cutsceneEvent::kCamera: {
        if (event.cameraId == 0) {
            view.unresolved = "no camera";
            break;
        }
        view.camera = context.map ? findMapCamera(*context.map, event.cameraId) : nullptr;
        if (!view.camera) {
            view.unresolved = "camera " + std::to_string(event.cameraId) + " is in no record of the map";
            break;
        }
        view.detail = (view.camera->name.empty() ? "camera " + std::to_string(view.camera->id) : view.camera->name);
        if (view.camera->hasTransform) {
            view.detail += " at " + position(view.camera->position);
        }
        break;
    }
    case map::cutsceneEvent::kDialogue:
    case map::cutsceneEvent::kFace: {
        const bool spoken = event.recordClass == map::cutsceneEvent::kDialogue;
        view.textKey = event.subject;
        if (view.textKey.empty()) {
            view.unresolved = spoken ? "no line" : "no clip";
            break;
        }
        const text::StringRow* row = context.strings ? context.strings->find(view.textKey) : nullptr;
        if (context.strings && !row) {
            view.unresolved = "no table carries the key";
        }
        if (row) {
            view.text = row->in(context.language);
            if (view.actor.empty()) {
                view.actor = row->actor;
            }
        }
        view.voice = cutsceneVoiceFile(context.gameRoot, view.textKey);
        if (spoken) {
            if (!view.text.empty()) {
                view.detail = view.actor.empty() ? "\"" + view.text + "\"" : view.actor + ": \"" + view.text + "\"";
            } else {
                view.detail = view.textKey;
                if (!view.unresolved.empty()) {
                    view.detail += " - " + view.unresolved;
                }
            }
        } else {
            view.detail = view.actor.empty() ? "clip " + view.textKey : view.actor + " plays clip " + view.textKey;
            if (!view.unresolved.empty()) {
                view.detail += " - " + view.unresolved;
            }
        }
        break;
    }
    case map::cutsceneEvent::kAnimation: {
        if (event.subject.empty()) {
            view.unresolved = "no animation";
            break;
        }
        view.detail = view.actor.empty() ? "plays " + event.subject : view.actor + " plays " + event.subject;
        if (!event.chunk.empty()) {
            view.detail += " " + event.chunk;
        }
        break;
    }
    case map::cutsceneEvent::kSound: {
        if (event.subject.empty()) {
            view.unresolved = "no sound";
            break;
        }
        view.detail = event.subject;
        if (!event.chunk.empty()) {
            view.detail += " " + event.chunk;
        }
        if (!view.actor.empty()) {
            view.detail += " at " + view.actor;
        }
        break;
    }
    case map::cutsceneEvent::kScript: {
        if (event.script.source.empty()) {
            view.detail = event.script.bytecode.empty()
                              ? "no chunk"
                              : std::to_string(event.script.bytecode.size()) + " bytes of byte code, no source";
            break;
        }
        view.detail = firstLine(event.script.source, 60);
        break;
    }
    case map::cutsceneEvent::kFadeIn:
    case map::cutsceneEvent::kFadeOut: {
        const bool in = event.recordClass == map::cutsceneEvent::kFadeIn;
        view.detail = (in ? "from " : "to ") + fadeColor(event.color);
        if (event.duration != 0.0f) {
            view.detail += " over " + cutsceneSeconds(event.duration) + " s";
        }
        break;
    }
    case map::cutsceneEvent::kShake: {
        view.detail = event.duration != 0.0f ? "shakes for " + cutsceneSeconds(event.duration) + " s" : "shakes";
        break;
    }
    case map::cutsceneEvent::kEnd: {
        view.detail = "end of the track";
        break;
    }
    case map::cutsceneEvent::kSpawnMinion: {
        view.detail = event.subject.empty() ? "spawns minions" : "spawns at " + event.subject;
        if (event.count != 0) {
            // field 33, named "how many" by its range alone
            view.detail += ", " + std::to_string(event.count) + " of them (a guess)";
        }
        if (!view.actor.empty()) {
            view.detail += ", to " + view.actor;
        }
        break;
    }
    case map::cutsceneEvent::kCenter: {
        view.detail = event.subject.empty() ? "centres on nothing" : "centres on " + event.subject;
        break;
    }
    case map::cutsceneEvent::kVideo: {
        view.detail = event.subject.empty() ? "no file" : "plays " + event.subject;
        break;
    }
    default: break;
    }

    if (view.detail.empty()) {
        view.detail = view.unresolved;
    }
    return view;
}

CutsceneBodyView viewCutsceneBody(const CutsceneContext& context, const map::CutsceneBody& body)
{
    CutsceneBodyView view;
    view.body = &body;
    view.tracks = body.tracks.size();
    view.events = body.eventCount();
    view.hooks = body.hooks.size();
    view.centre = body.centerEntity;
    for (const map::CutsceneTrack& track : body.tracks) {
        view.length = std::max(view.length, cutsceneTrackLength(track));
    }
    if (body.cameraId != 0) {
        view.camera = context.map ? findMapCamera(*context.map, body.cameraId) : nullptr;
        if (!view.camera) {
            view.unresolved = "camera " + std::to_string(body.cameraId) + " is in no record of the map";
        }
    }
    return view;
}

} // namespace th::exporter
