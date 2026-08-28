#include <th/core/strings.hpp>
#include <th/render/playback.hpp>
#include <th/render/scene.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::render {

namespace {

/// Time of a frame on the grid of that rate, in microseconds.
[[nodiscard]] u64 frameTimeUs(u32 frame, f32 fps)
{
    if (fps <= 0) {
        return 0;
    }
    return static_cast<u64>(std::llround(static_cast<f64>(frame) * 1e6 / static_cast<f64>(fps)));
}

} // namespace

f32 clipFps(const geometry::Animation& clip)
{
    if (clip.fps) {
        return *clip.fps;
    }
    for (const geometry::BoneTrack& track : clip.tracks) {
        if (track.framesPerUs > 0) {
            return track.framesPerUs * 1e6f;
        }
    }
    return 0;
}

u32 clipFrameCount(const geometry::Animation& clip)
{
    const f32 fps = clipFps(clip);
    if (fps <= 0 || clip.durationUs == 0) {
        return 1;
    }
    const i64 frames = std::llround(static_cast<f64>(clip.durationUs) * static_cast<f64>(fps) / 1e6);
    return static_cast<u32>(std::max<i64>(frames, 0) + 1);
}

void AnimationPlayer::setModel(std::shared_ptr<const ModelScene> model)
{
    m_model = std::move(model);
    m_clip = -1;
    m_bind.clear();
    m_bound = 0;
    m_time = 0;
    m_playing = false;
    m_worlds.clear();
    m_palettes.assign(m_model ? m_model->parts.size() : 0, {});
    pose();
}

size_t AnimationPlayer::clipCount() const
{
    return m_model ? m_model->animations.size() : 0;
}

const geometry::Animation* AnimationPlayer::clip(size_t index) const
{
    if (index >= clipCount()) {
        return nullptr;
    }
    return m_model->animations[index].get();
}

int AnimationPlayer::findClip(const std::string& name) const
{
    for (size_t i = 0; i < clipCount(); ++i) {
        const geometry::Animation* candidate = clip(i);
        if (candidate != nullptr && str::iequals(candidate->name, name)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const geometry::Animation* AnimationPlayer::current() const
{
    return m_clip >= 0 ? clip(static_cast<size_t>(m_clip)) : nullptr;
}

void AnimationPlayer::selectClip(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= clipCount()) {
        index = -1;
    }
    m_clip = index;
    m_bind.clear();
    m_bound = 0;
    m_time = 0;
    m_playing = false;
    const geometry::Animation* selected = current();
    const geometry::Skeleton* skeleton = m_model ? m_model->skeleton() : nullptr;
    if (selected != nullptr && skeleton != nullptr) {
        m_bind = geometry::bind(*selected, *skeleton);
        m_bound = static_cast<size_t>(std::count_if(m_bind.begin(), m_bind.end(), [](int bone) { return bone >= 0; }));
    }
    pose();
}

void AnimationPlayer::setPlaying(bool playing)
{
    if (playing && !m_looping && m_time >= static_cast<f64>(durationUs())) {
        m_time = 0;
        pose();
    }
    m_playing = playing;
}

void AnimationPlayer::setLooping(bool looping)
{
    m_looping = looping;
}

void AnimationPlayer::setSpeed(f32 speed)
{
    m_speed = std::clamp(speed, 0.0f, kMaxSpeed);
}

bool AnimationPlayer::advance(u64 dtUs)
{
    if (!m_playing || dtUs == 0 || m_speed <= 0 || current() == nullptr) {
        return false;
    }
    const f64 duration = static_cast<f64>(durationUs());
    if (duration <= 0) {
        // a clip of a single frame has nowhere to run
        m_playing = false;
        return false;
    }
    const f64 before = m_time;
    m_time += static_cast<f64>(dtUs) * static_cast<f64>(m_speed);
    if (m_time >= duration) {
        if (m_looping) {
            m_time = std::fmod(m_time, duration);
        } else {
            m_time = duration;
            m_playing = false;
        }
    }
    if (m_time == before) {
        return false;
    }
    pose();
    return true;
}

bool AnimationPlayer::seek(u64 timeUs)
{
    const f64 wanted = std::clamp(static_cast<f64>(timeUs), 0.0, static_cast<f64>(durationUs()));
    if (wanted == m_time) {
        return false;
    }
    m_time = wanted;
    pose();
    return true;
}

bool AnimationPlayer::seekFrame(u32 frame)
{
    return seek(frameTimeUs(frame, fps()));
}

u64 AnimationPlayer::timeUs() const
{
    return static_cast<u64>(std::llround(m_time));
}

u64 AnimationPlayer::durationUs() const
{
    const geometry::Animation* selected = current();
    return selected != nullptr ? selected->durationUs : 0;
}

u32 AnimationPlayer::frame() const
{
    const f32 rate = fps();
    if (rate <= 0) {
        return 0;
    }
    const i64 index = std::llround(m_time * static_cast<f64>(rate) / 1e6);
    return static_cast<u32>(std::clamp<i64>(index, 0, static_cast<i64>(frameCount()) - 1));
}

u32 AnimationPlayer::frameCount() const
{
    const geometry::Animation* selected = current();
    return selected != nullptr ? clipFrameCount(*selected) : 1;
}

f32 AnimationPlayer::fps() const
{
    const geometry::Animation* selected = current();
    return selected != nullptr ? clipFps(*selected) : 0;
}

size_t AnimationPlayer::trackCount() const
{
    const geometry::Animation* selected = current();
    return selected != nullptr ? selected->tracks.size() : 0;
}

const std::vector<glm::mat4>& AnimationPlayer::palette(size_t index) const
{
    static const std::vector<glm::mat4> none;
    return index < m_palettes.size() ? m_palettes[index] : none;
}

void AnimationPlayer::pose()
{
    if (!m_model) {
        return;
    }
    const geometry::Skeleton* skeleton = m_model->skeleton();
    if (skeleton == nullptr) {
        return;
    }
    const geometry::Animation* selected = current();
    const geometry::Animation rest;
    m_worlds = geometry::poseSkeleton(*skeleton, selected != nullptr ? *selected : rest, m_bind, timeUs());
    m_palettes.resize(m_model->parts.size());
    for (size_t i = 0; i < m_model->parts.size(); ++i) {
        const ModelPart& part = m_model->parts[i];
        if (!part.drawable || !part.skinned || !part.mesh) {
            m_palettes[i].clear();
            continue;
        }
        m_palettes[i] = skinPalette(*part.mesh, *skeleton, m_worlds);
    }
}

} // namespace th::render
