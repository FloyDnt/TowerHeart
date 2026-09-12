#pragma once

#include <th/core/result.hpp>
#include <th/export/exporter.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// Info fades on its own after kInfoLifetime; an error waits for the user to
/// close it, since a failure is worth more than a glance.
enum class ToastKind
{
    Info,
    Error
};

using ToastClock = std::chrono::steady_clock;
using ToastTime = ToastClock::time_point;

/// One notification on the stack. `count` and `expiresAt` are the queue's own
/// bookkeeping - a caller building one to push only fills kind/title/text/
/// actions/targets, the rest is overwritten by push().
struct Toast
{
    std::uint64_t id = 0;
    ToastKind kind = ToastKind::Info;
    std::string title;
    std::string text;
    std::vector<std::string> actions; // button labels, e.g. "Open folder", "Report"
    // aligned with actions - what pressing actions[i] opens. Carried by the
    // toast itself rather than read back from whatever the application holds
    // at click time, which may by then be a later export's report.
    std::vector<std::string> targets;
    int count = 1;
    ToastTime expiresAt{}; // meaningless for Error, which tick() never drops
};

/// How long an Info toast stands before tick() drops it.
inline constexpr std::chrono::seconds kInfoLifetime{8};

/// At most this many toasts show at once; the rest wait in the queue and take
/// a slot as one already showing is dismissed or expires.
inline constexpr std::size_t kMaxVisible = 3;

/// The notifications behind the toast stack widget: no Qt and no timer of its
/// own - every method that cares about time takes it as a parameter, so a test
/// can drive the queue without waiting on a clock.
class ToastQueue
{
public:
    /// Adds `toast`, or - when the most recently added one is still the same
    /// kind, title and text - folds into it instead: its count grows and, for
    /// an Info, its deadline restarts from `now`. Returns the id of the toast
    /// that carries this push, new or merged; `toast.id`, `toast.count` and
    /// `toast.expiresAt` are ignored on the way in and set by the queue.
    std::uint64_t push(Toast toast, ToastTime now);

    /// Every toast the queue holds, oldest first.
    [[nodiscard]] const std::vector<Toast>& all() const { return m_toasts; }

    /// The ones the stack widget actually draws: at most kMaxVisible, oldest
    /// first - the rest of all() are waiting their turn.
    [[nodiscard]] std::vector<Toast> visible() const;

    /// Drops every Info toast whose deadline has passed and is not held right
    /// now; an Error is never dropped this way.
    void tick(ToastTime now);

    /// Pauses (on) or resumes (off) one toast's deadline, the way the pointer
    /// resting on it should: resuming extends the deadline by exactly how long
    /// it was held. A toast the queue no longer holds is ignored.
    void hold(std::uint64_t id, bool on, ToastTime now);

    /// Removes one toast regardless of its deadline; whatever was waiting
    /// behind the visible ones moves up to fill the gap.
    void dismiss(std::uint64_t id);

private:
    struct Held
    {
        std::uint64_t id;
        ToastTime since;
    };

    std::vector<Toast> m_toasts;
    std::vector<Held> m_held;
    std::uint64_t m_nextId = 1;
};

/// What the --export switch names, once parsed: "folder=<path>[,preset=<name>]
/// [,layout=mirror|flat]". `preset` and `layout` are set only when the switch
/// named them; the caller overlays them on the settings' own preset and
/// layout the way the export dialog would.
struct ExportSwitch
{
    std::string folder;
    std::optional<std::string> preset;
    std::optional<exporter::ExportLayout> layout;
};

/// Parses the --export switch. `folder` is required; an unknown key, an
/// export preset no build carries, or a layout that is neither mirror nor
/// flat is an Error, and none of the switch applies.
[[nodiscard]] Result<ExportSwitch> parseExportSwitch(std::string_view text);

} // namespace th::app
