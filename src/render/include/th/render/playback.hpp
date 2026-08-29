#pragma once

#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/render/model_scene.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <vector>

namespace th::render {

/// Rate a clip is sampled on: the fps of the record, or the scale of its first
/// timed track when the record stores none (96 records of the game do not).
/// Zero when neither is known, which leaves the clip on a single frame. This
/// mirrors the fallback of geometry::poseSkeleton.
[[nodiscard]] f32 clipFps(const geometry::Animation& clip);

/// Frames a clip spans: round(duration * fps / 1e6) + 1, the count the frame
/// blocks of its tracks follow, and never less than one. A track recorded
/// shorter than that holds its last frame for the rest of the clip.
[[nodiscard]] u32 clipFrameCount(const geometry::Animation& clip);

/// Plays one clip of an open model: it owns the clock, samples the pose out of
/// it and keeps the bone palette of every part ready for the draw items.
/// Touches neither OpenGL nor Qt, so a viewport, a test or a batch job drive it
/// the same way: set a model, pick a clip, call advance() once per frame and
/// copy the palettes that come out.
class AnimationPlayer
{
public:
    /// Fastest playback the speed may be set to.
    static constexpr f32 kMaxSpeed = 8.0f;

    /// Shows that model in its rest pose and drops the clip. Null empties the
    /// player.
    void setModel(std::shared_ptr<const ModelScene> model);
    [[nodiscard]] const std::shared_ptr<const ModelScene>& model() const { return m_model; }

    /// Clips of the open model, in the order the record names them.
    [[nodiscard]] size_t clipCount() const;
    [[nodiscard]] const geometry::Animation* clip(size_t index) const;
    /// Index of the clip of that name, -1 when the model names none. The
    /// comparison ignores case: the name comes from a command line as often as
    /// from a list.
    [[nodiscard]] int findClip(const std::string& name) const;

    /// Plays clip `index`, binding its tracks to the skeleton by bone name;
    /// -1 goes back to the rest pose. The clock rewinds and playback stops.
    void selectClip(int index);
    [[nodiscard]] int selectedClip() const { return m_clip; }
    /// The clip that is selected, or null in the rest pose.
    [[nodiscard]] const geometry::Animation* current() const;

    /// Starts or stops the clock. Starting at the end of a clip that does not
    /// loop rewinds it first, so the button always plays something.
    void setPlaying(bool playing);
    [[nodiscard]] bool playing() const { return m_playing; }
    void setLooping(bool looping);
    [[nodiscard]] bool looping() const { return m_looping; }
    /// Playback rate, clamped to [0, kMaxSpeed].
    void setSpeed(f32 speed);
    [[nodiscard]] f32 speed() const { return m_speed; }

    /// Moves the clock by `dtUs` of wall time taken at the current speed and
    /// resamples the pose. Returns true when the pose moved, so that a paused
    /// player and a standing clock cost nothing. A looping clip wraps at its
    /// duration; one that does not loop stops on its last frame.
    bool advance(u64 dtUs);

    /// Puts the clock on that time, clamped into the clip, and resamples.
    /// Returns true when the pose moved.
    bool seek(u64 timeUs);
    /// The same by rotation frame: the clock lands on frame / fps.
    bool seekFrame(u32 frame);

    [[nodiscard]] u64 timeUs() const;
    [[nodiscard]] u64 durationUs() const;
    /// Frame the clock sits on, round(t * fps / 1e6), the way the rotations of
    /// a track are sampled.
    [[nodiscard]] u32 frame() const;
    [[nodiscard]] u32 frameCount() const;
    [[nodiscard]] f32 fps() const;

    /// Tracks of the clip that found a bone, out of the tracks it holds. A clip
    /// shared between characters drives bones a smaller skeleton does not own;
    /// those tracks are ignored, which is ordinary and not an error.
    [[nodiscard]] size_t boundTracks() const { return m_bound; }
    [[nodiscard]] size_t trackCount() const;

    /// Pose of the clock: world matrices of the skeleton, empty without one.
    [[nodiscard]] const std::vector<Mat4>& worlds() const { return m_worlds; }
    /// Bone palette of part `index` for DrawItem::skinMatrices, empty on a part
    /// no palette deforms.
    [[nodiscard]] const std::vector<glm::mat4>& palette(size_t index) const;

private:
    /// Samples the skeleton and every palette at the current time.
    void pose();

    std::shared_ptr<const ModelScene> m_model;
    int m_clip = -1;
    /// Bone of every track of the selected clip, -1 for the ones with none.
    std::vector<int> m_bind;
    size_t m_bound = 0;
    /// Microseconds, kept as a double so that a fractional speed does not lose
    /// a part of every frame to rounding.
    f64 m_time = 0;
    f32 m_speed = 1.0f;
    bool m_playing = false;
    bool m_looping = true;
    std::vector<Mat4> m_worlds;
    std::vector<std::vector<glm::mat4>> m_palettes;
};

} // namespace th::render
