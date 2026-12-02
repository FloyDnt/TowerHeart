#pragma once

#include <th/core/log.hpp>
#include <th/core/result.hpp>
#include <th/export/exporter.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// Settings of the application, as opposed to the settings of a project
/// (output folder, pack cache limit), which belong to the .thproj file and
/// have a dialog of their own. One struct serves the dialog, the store and the
/// --settings switch; the member initialisers are the defaults a fresh
/// installation starts with.
/// Two defaults the renderer and the viewport also carry a copy of; the
/// static_asserts beside those copies hold the pairs together.
inline constexpr int kMsaaSamplesDefault = 4;
inline constexpr float kFlySpeedDefault = 15.0f;

struct AppSettings
{
    bool gridVisible = true;
    /// 0, 2, 4 or 8. 0 turns the multisampled target off altogether.
    int msaaSamples = kMsaaSamplesDefault;
    /// Clear colour of the viewport as "#rrggbb". The renderer's clear colour
    /// is a screen colour already, so the sRGB digits map straight onto it;
    /// the default is the colour the scene starts with.
    std::string background = "#1f2129";
    /// Base fly speed in world units per second, before the Shift boost.
    float flySpeed = kFlySpeedDefault;
    /// The look of the fly camera turned the other way: on the horizontal
    /// axis (a drag right turns the view left) and on the vertical one (a
    /// drag up turns it down). Off follows the hand.
    bool flyInvertHorizontal = false;
    bool flyInvertVertical = false;
    int soundVolume = 70;
    std::string exportPreset = "Custom";
    exporter::ExportLayout exportLayout = exporter::ExportLayout::Mirror;
    bool exportOverwrite = true;
    log::Level logLevel = log::Level::Info;
};

/// Range the mouse wheel steps the fly speed through, and the range the
/// setting is held to, so a stored number cannot put the camera somewhere the
/// wheel could never take it.
inline constexpr float kFlySpeedMin = 0.5f;
inline constexpr float kFlySpeedMax = 1000.0f;

inline constexpr int kVolumeMin = 0;
inline constexpr int kVolumeMax = 100;

/// The sample counts the renderer's resolve target is built for, ascending.
[[nodiscard]] std::span<const int> msaaSampleCounts();

/// Every stored setting. The enum exists so the key table below can be walked
/// (a test holds the keys unique and non-empty) instead of being retyped.
enum class SettingsField
{
    GridVisible,
    MsaaSamples,
    Background,
    FlySpeed,
    FlyInvertHorizontal,
    FlyInvertVertical,
    SoundVolume,
    ExportPreset,
    ExportLayout,
    ExportOverwrite,
    LogLevel
};

[[nodiscard]] std::span<const SettingsField> settingsFields();

/// The key a field is stored under, and the name it is reported by in the
/// lists clampSettings() and fromStore() return. "sound/volume" and
/// "export/preset" keep the names they were written under before this table
/// existed, so a value already in the store keeps applying.
[[nodiscard]] const char* settingsKey(SettingsField field);

[[nodiscard]] AppSettings settingsDefaults();

/// Pulls every field back into the range it is allowed: the volume into
/// 0..100, the sample count to the nearest of 0/2/4/8 (a tie goes to the lower
/// one), the fly speed into the wheel's range, the colour to a valid "#rrggbb"
/// (lower case) or the default, the export preset to one of the names the
/// exporter knows or "Custom". Returns the key of every field it had to
/// correct, empty when nothing was wrong.
std::vector<std::string> clampSettings(AppSettings& settings);

/// Where the settings are kept between runs. The application puts QSettings
/// behind this; a test puts a map, which is why the interface is here and not
/// in the Qt code.
class SettingsStore
{
public:
    virtual ~SettingsStore() = default;

    [[nodiscard]] virtual std::optional<std::string> get(std::string_view key) const = 0;
    virtual void set(std::string_view key, std::string_view value) = 0;
};

void toStore(const AppSettings& settings, SettingsStore& store);

/// What a store held, with a line about every key that was there but could not
/// be read. A key that is simply missing is no problem: the field keeps its
/// default, which is what a first run looks like.
struct StoredSettings
{
    AppSettings settings;
    std::vector<std::string> problems;
};

[[nodiscard]] StoredSettings fromStore(const SettingsStore& store);

/// The fields the --settings switch carries, each one there only if the switch
/// named it: the switch changes what it names and leaves the rest alone.
struct SettingsUpdate
{
    std::optional<bool> gridVisible;
    std::optional<int> msaaSamples;
    std::optional<std::string> background;
    std::optional<float> flySpeed;
    std::optional<bool> flyInvertHorizontal;
    std::optional<bool> flyInvertVertical;
    std::optional<int> soundVolume;
    std::optional<std::string> exportPreset;
    std::optional<exporter::ExportLayout> exportLayout;
    std::optional<bool> exportOverwrite;
    std::optional<log::Level> logLevel;

    [[nodiscard]] bool empty() const;
    /// Writes the fields this update carries onto `settings`.
    void applyTo(AppSettings& settings) const;
};

/// Parses the --settings switch:
/// "grid=off,msaa=8,volume=40,fly-speed=30,fly-invert-horizontal=on,
/// fly-invert-vertical=off,background=#404040,log-level=debug,
/// export-preset=Unity,export-layout=flat,export-overwrite=on". "show" is a
/// recognised key that carries no value of its own - it tells the caller to
/// open the dialog, so it is accepted and skipped here rather than rejected.
/// An empty string is an empty update; an unknown key or an unusable value is
/// an Error, and the caller changes nothing.
[[nodiscard]] Result<SettingsUpdate> parseSettingsSwitch(std::string_view settings);

/// True for "#rrggbb" with six hexadecimal digits, either case.
[[nodiscard]] bool isColorHex(std::string_view text);

} // namespace th::app
