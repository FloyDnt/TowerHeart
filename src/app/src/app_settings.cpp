#include "app_settings.hpp"

#include <th/export/export_preset.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <system_error>

namespace th::app {

namespace {

constexpr std::array<int, 4> kMsaaCounts{0, 2, 4, 8};

constexpr std::array<SettingsField, 11> kFields{SettingsField::GridVisible,
                                                SettingsField::MsaaSamples,
                                                SettingsField::Background,
                                                SettingsField::FlySpeed,
                                                SettingsField::FlyInvertHorizontal,
                                                SettingsField::FlyInvertVertical,
                                                SettingsField::SoundVolume,
                                                SettingsField::ExportPreset,
                                                SettingsField::ExportLayout,
                                                SettingsField::ExportOverwrite,
                                                SettingsField::LogLevel};

/// A setting that is on or off: the field it is stored under, its key in the
/// --settings switch, and where it sits in the settings and in an update.
struct OnOffSetting
{
    SettingsField field;
    std::string_view switchKey;
    bool AppSettings::* setting;
    std::optional<bool> SettingsUpdate::* update;
};

constexpr std::array<OnOffSetting, 4> kOnOffSettings{{
    {SettingsField::GridVisible, "grid", &AppSettings::gridVisible, &SettingsUpdate::gridVisible},
    {SettingsField::FlyInvertHorizontal, "fly-invert-horizontal", &AppSettings::flyInvertHorizontal,
     &SettingsUpdate::flyInvertHorizontal},
    {SettingsField::FlyInvertVertical, "fly-invert-vertical", &AppSettings::flyInvertVertical,
     &SettingsUpdate::flyInvertVertical},
    {SettingsField::ExportOverwrite, "export-overwrite", &AppSettings::exportOverwrite,
     &SettingsUpdate::exportOverwrite},
}};

/// The on/off setting a key of the switch names, or null.
const OnOffSetting* onOffSetting(std::string_view switchKey)
{
    const auto found = std::find_if(kOnOffSettings.begin(), kOnOffSettings.end(),
                                    [switchKey](const OnOffSetting& entry) { return entry.switchKey == switchKey; });
    return found == kOnOffSettings.end() ? nullptr : &*found;
}

std::string toLower(std::string_view text)
{
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

std::string trimmed(std::string_view text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::optional<bool> parseBool(std::string_view text)
{
    const std::string lower = toLower(trimmed(text));
    if (lower == "on" || lower == "true" || lower == "yes" || lower == "1") {
        return true;
    }
    if (lower == "off" || lower == "false" || lower == "no" || lower == "0") {
        return false;
    }
    return std::nullopt;
}

std::optional<int> parseInt(std::string_view text)
{
    const std::string value = trimmed(text);
    int number = 0;
    const char* end = value.data() + value.size();
    const std::from_chars_result read = std::from_chars(value.data(), end, number);
    if (read.ec != std::errc() || read.ptr != end) {
        return std::nullopt;
    }
    return number;
}

// from_chars rather than strtof: the store and the switch carry the same digits
// on every machine, whatever decimal point the locale would ask for
std::optional<float> parseFloat(std::string_view text)
{
    const std::string value = trimmed(text);
    float number = 0.0f;
    const char* end = value.data() + value.size();
    const std::from_chars_result read = std::from_chars(value.data(), end, number);
    if (read.ec != std::errc() || read.ptr != end || !std::isfinite(number)) {
        return std::nullopt;
    }
    return number;
}

std::string floatText(float value)
{
    std::array<char, 32> buffer{};
    const std::to_chars_result written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    return std::string(buffer.data(), written.ptr);
}

std::optional<log::Level> parseLevelName(std::string_view text)
{
    const std::string lower = toLower(trimmed(text));
    if (lower == "trace")
        return log::Level::Trace;
    if (lower == "debug")
        return log::Level::Debug;
    if (lower == "info")
        return log::Level::Info;
    if (lower == "warning")
        return log::Level::Warning;
    if (lower == "error")
        return log::Level::Error;
    return std::nullopt;
}

std::optional<exporter::ExportLayout> parseLayoutName(std::string_view text)
{
    const std::string lower = toLower(trimmed(text));
    if (lower == "mirror")
        return exporter::ExportLayout::Mirror;
    if (lower == "flat")
        return exporter::ExportLayout::Flat;
    return std::nullopt;
}

/// The preset spelled the way the exporter spells it, whatever case the caller
/// used; nullopt when no preset goes by that name.
std::optional<std::string> canonicalPreset(std::string_view name)
{
    const std::string lower = toLower(trimmed(name));
    for (const std::string& known : exporter::exportPresetNames()) {
        if (toLower(known) == lower) {
            return known;
        }
    }
    return std::nullopt;
}

std::string problem(SettingsField field, std::string_view reason, std::string_view value)
{
    return std::string(settingsKey(field)) + ": " + std::string(reason) + " (" + std::string(value) + ")";
}

} // namespace

std::span<const int> msaaSampleCounts()
{
    return kMsaaCounts;
}

std::span<const SettingsField> settingsFields()
{
    return kFields;
}

const char* settingsKey(SettingsField field)
{
    switch (field) {
    case SettingsField::GridVisible: return "viewport/grid";
    case SettingsField::MsaaSamples: return "viewport/msaa";
    case SettingsField::Background: return "viewport/background";
    case SettingsField::FlySpeed: return "viewport/flySpeed";
    case SettingsField::FlyInvertHorizontal: return "viewport/flyInvertHorizontal";
    case SettingsField::FlyInvertVertical: return "viewport/flyInvertVertical";
    case SettingsField::SoundVolume: return "sound/volume";
    case SettingsField::ExportPreset: return "export/preset";
    case SettingsField::ExportLayout: return "export/layout";
    case SettingsField::ExportOverwrite: return "export/overwrite";
    case SettingsField::LogLevel: return "log/level";
    }
    return "";
}

AppSettings settingsDefaults()
{
    return AppSettings{};
}

bool isColorHex(std::string_view text)
{
    if (text.size() != 7 || text.front() != '#') {
        return false;
    }
    return std::all_of(text.begin() + 1, text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

std::vector<std::string> clampSettings(AppSettings& settings)
{
    const AppSettings defaults;
    std::vector<std::string> corrected;

    if (settings.soundVolume < kVolumeMin || settings.soundVolume > kVolumeMax) {
        settings.soundVolume = std::clamp(settings.soundVolume, kVolumeMin, kVolumeMax);
        corrected.emplace_back(settingsKey(SettingsField::SoundVolume));
    }

    if (std::find(kMsaaCounts.begin(), kMsaaCounts.end(), settings.msaaSamples) == kMsaaCounts.end()) {
        // the counts ascend and the first of two equally close ones wins, so a
        // number between two steps settles on the cheaper of them
        int nearest = kMsaaCounts.front();
        for (const int count : kMsaaCounts) {
            if (std::abs(count - settings.msaaSamples) < std::abs(nearest - settings.msaaSamples)) {
                nearest = count;
            }
        }
        settings.msaaSamples = nearest;
        corrected.emplace_back(settingsKey(SettingsField::MsaaSamples));
    }

    if (!std::isfinite(settings.flySpeed) || settings.flySpeed < kFlySpeedMin || settings.flySpeed > kFlySpeedMax) {
        settings.flySpeed = std::isfinite(settings.flySpeed) ? std::clamp(settings.flySpeed, kFlySpeedMin, kFlySpeedMax)
                                                             : defaults.flySpeed;
        corrected.emplace_back(settingsKey(SettingsField::FlySpeed));
    }

    if (!isColorHex(settings.background)) {
        settings.background = defaults.background;
        corrected.emplace_back(settingsKey(SettingsField::Background));
    } else {
        settings.background = toLower(settings.background); // one spelling in the store
    }

    if (const std::optional<std::string> preset = canonicalPreset(settings.exportPreset)) {
        settings.exportPreset = *preset;
    } else {
        settings.exportPreset = defaults.exportPreset;
        corrected.emplace_back(settingsKey(SettingsField::ExportPreset));
    }

    return corrected;
}

void toStore(const AppSettings& settings, SettingsStore& store)
{
    for (const OnOffSetting& entry : kOnOffSettings) {
        store.set(settingsKey(entry.field), settings.*entry.setting ? "true" : "false");
    }
    store.set(settingsKey(SettingsField::MsaaSamples), std::to_string(settings.msaaSamples));
    store.set(settingsKey(SettingsField::Background), settings.background);
    store.set(settingsKey(SettingsField::FlySpeed), floatText(settings.flySpeed));
    store.set(settingsKey(SettingsField::SoundVolume), std::to_string(settings.soundVolume));
    store.set(settingsKey(SettingsField::ExportPreset), settings.exportPreset);
    store.set(settingsKey(SettingsField::ExportLayout), exporter::exportLayoutName(settings.exportLayout));
    store.set(settingsKey(SettingsField::LogLevel), log::levelName(settings.logLevel));
}

StoredSettings fromStore(const SettingsStore& store)
{
    StoredSettings result;
    AppSettings& settings = result.settings;

    const auto read = [&store](SettingsField field) { return store.get(settingsKey(field)); };

    for (const OnOffSetting& entry : kOnOffSettings) {
        if (const std::optional<std::string> raw = read(entry.field)) {
            if (const std::optional<bool> value = parseBool(*raw)) {
                settings.*entry.setting = *value;
            } else {
                result.problems.push_back(problem(entry.field, "not a yes or a no", *raw));
            }
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::MsaaSamples)) {
        if (const std::optional<int> value = parseInt(*raw)) {
            settings.msaaSamples = *value;
        } else {
            result.problems.push_back(problem(SettingsField::MsaaSamples, "not a number", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::Background)) {
        if (isColorHex(*raw)) {
            settings.background = *raw;
        } else {
            result.problems.push_back(problem(SettingsField::Background, "not a colour of the form #rrggbb", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::FlySpeed)) {
        if (const std::optional<float> value = parseFloat(*raw)) {
            settings.flySpeed = *value;
        } else {
            result.problems.push_back(problem(SettingsField::FlySpeed, "not a number", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::SoundVolume)) {
        if (const std::optional<int> value = parseInt(*raw)) {
            settings.soundVolume = *value;
        } else {
            result.problems.push_back(problem(SettingsField::SoundVolume, "not a number", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::ExportPreset)) {
        if (const std::optional<std::string> value = canonicalPreset(*raw)) {
            settings.exportPreset = *value;
        } else {
            result.problems.push_back(problem(SettingsField::ExportPreset, "no export preset goes by that name", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::ExportLayout)) {
        if (const std::optional<exporter::ExportLayout> value = parseLayoutName(*raw)) {
            settings.exportLayout = *value;
        } else {
            result.problems.push_back(problem(SettingsField::ExportLayout, "neither mirror nor flat", *raw));
        }
    }
    if (const std::optional<std::string> raw = read(SettingsField::LogLevel)) {
        if (const std::optional<log::Level> value = parseLevelName(*raw)) {
            settings.logLevel = *value;
        } else {
            result.problems.push_back(problem(SettingsField::LogLevel, "not a log level", *raw));
        }
    }

    // a number that was read but sits outside its range is a problem of its
    // own, and the field it names keeps a usable value either way
    for (const std::string& key : clampSettings(settings)) {
        result.problems.push_back(key + ": outside the range it is allowed");
    }
    return result;
}

bool SettingsUpdate::empty() const
{
    const bool noOnOff = std::none_of(kOnOffSettings.begin(), kOnOffSettings.end(),
                                      [this](const OnOffSetting& entry) { return (this->*entry.update).has_value(); });
    return noOnOff && !msaaSamples && !background && !flySpeed && !soundVolume && !exportPreset && !exportLayout &&
           !logLevel;
}

void SettingsUpdate::applyTo(AppSettings& settings) const
{
    for (const OnOffSetting& entry : kOnOffSettings) {
        if (const std::optional<bool>& value = this->*entry.update) {
            settings.*entry.setting = *value;
        }
    }
    if (msaaSamples) {
        settings.msaaSamples = *msaaSamples;
    }
    if (background) {
        settings.background = *background;
    }
    if (flySpeed) {
        settings.flySpeed = *flySpeed;
    }
    if (soundVolume) {
        settings.soundVolume = *soundVolume;
    }
    if (exportPreset) {
        settings.exportPreset = *exportPreset;
    }
    if (exportLayout) {
        settings.exportLayout = *exportLayout;
    }
    if (logLevel) {
        settings.logLevel = *logLevel;
    }
}

Result<SettingsUpdate> parseSettingsSwitch(std::string_view settings)
{
    SettingsUpdate update;
    const std::string text(settings);
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t comma = text.find(',', pos);
        const std::string token = text.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        pos = comma == std::string::npos ? text.size() + 1 : comma + 1;

        if (trimmed(token).empty()) {
            continue;
        }
        const std::size_t equals = token.find('=');
        const std::string key = toLower(trimmed(token.substr(0, equals)));

        if (key == "show") {
            continue; // handled by the caller: it opens the dialog, it is no field
        }
        if (equals == std::string::npos) {
            return Error("unknown settings key: " + trimmed(token));
        }
        const std::string value = trimmed(token.substr(equals + 1));

        if (const OnOffSetting* entry = onOffSetting(key)) {
            const std::optional<bool> on = parseBool(value);
            if (!on) {
                return Error(key + " is neither on nor off: " + value);
            }
            update.*entry->update = *on;
        } else if (key == "msaa") {
            const std::optional<int> samples = parseInt(value);
            if (!samples || std::find(kMsaaCounts.begin(), kMsaaCounts.end(), *samples) == kMsaaCounts.end()) {
                return Error("msaa is not one of 0, 2, 4, 8: " + value);
            }
            update.msaaSamples = *samples;
        } else if (key == "background") {
            if (!isColorHex(value)) {
                return Error("background is not a colour of the form #rrggbb: " + value);
            }
            update.background = toLower(value);
        } else if (key == "fly-speed") {
            const std::optional<float> speed = parseFloat(value);
            if (!speed || *speed < kFlySpeedMin || *speed > kFlySpeedMax) {
                return Error("fly-speed is outside " + floatText(kFlySpeedMin) + ".." + floatText(kFlySpeedMax) + ": " +
                             value);
            }
            update.flySpeed = *speed;
        } else if (key == "volume") {
            const std::optional<int> percent = parseInt(value);
            if (!percent || *percent < kVolumeMin || *percent > kVolumeMax) {
                return Error("volume is outside 0..100: " + value);
            }
            update.soundVolume = *percent;
        } else if (key == "export-preset") {
            const std::optional<std::string> preset = canonicalPreset(value);
            if (!preset) {
                return Error("unknown export preset: " + value);
            }
            update.exportPreset = *preset;
        } else if (key == "export-layout") {
            const std::optional<exporter::ExportLayout> layout = parseLayoutName(value);
            if (!layout) {
                return Error("export-layout is neither mirror nor flat: " + value);
            }
            update.exportLayout = *layout;
        } else if (key == "log-level") {
            const std::optional<log::Level> level = parseLevelName(value);
            if (!level) {
                return Error("unknown log level: " + value);
            }
            update.logLevel = *level;
        } else {
            return Error("unknown settings key: " + key);
        }
    }
    return update;
}

} // namespace th::app
