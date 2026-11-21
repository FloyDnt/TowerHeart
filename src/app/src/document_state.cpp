#include "document_state.hpp"

#include <th/text/localisation.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace th::app {
namespace {

/// One entry of a comma separated switch: the entry as given (trimmed), its key
/// in lower case and its value as given, both trimmed.
struct Entry
{
    std::string raw;
    std::string key;
    std::string value;
    bool hasValue = false;
};

std::string trimmed(std::string_view text)
{
    const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    while (!text.empty() && space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && space(text.back())) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return text;
}

std::vector<Entry> entriesOf(std::string_view settings)
{
    std::vector<Entry> entries;
    size_t start = 0;
    while (start <= settings.size()) {
        const size_t comma = std::min(settings.find(',', start), settings.size());
        Entry entry;
        entry.raw = trimmed(settings.substr(start, comma - start));
        start = comma + 1;
        if (entry.raw.empty()) {
            continue;
        }
        const size_t equals = entry.raw.find('=');
        entry.hasValue = equals != std::string::npos;
        entry.key = lower(trimmed(std::string_view(entry.raw).substr(0, equals)));
        entry.value = entry.hasValue ? trimmed(std::string_view(entry.raw).substr(equals + 1)) : std::string();
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::optional<int> intOf(std::string_view text)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

std::optional<double> doubleOf(std::string_view text)
{
    double value = 0.0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

/// The channel the buttons of the texture document name: RGB, R, G, B, A.
std::optional<TextureChannels> channelNamed(std::string_view name)
{
    constexpr std::array<std::pair<std::string_view, TextureChannels>, 5> names{{
        {"rgb", TextureChannels::Rgb},
        {"r", TextureChannels::Red},
        {"g", TextureChannels::Green},
        {"b", TextureChannels::Blue},
        {"a", TextureChannels::Alpha},
    }};
    const auto found =
        std::find_if(names.begin(), names.end(), [name](const auto& each) { return each.first == name; });
    if (found == names.end()) {
        return std::nullopt;
    }
    return found->second;
}

/// The entries both transports read: play, pause and stop, the volume and the
/// seek. False when the entry is none of them.
bool readTransport(const std::string& key, const std::string& value, ReadState<PlaybackState>& read)
{
    if (key == "play" || key == "pause" || key == "stop") {
        read.state.play = key == "play";
    } else if (key == "volume") {
        read.state.volume = intOf(value);
        if (!read.state.volume) {
            read.problems.push_back("volume is not a number: " + value);
        }
    } else if (key == "seek") {
        read.state.seekSeconds = doubleOf(value);
        if (!read.state.seekSeconds) {
            read.problems.push_back("seek is not a number of seconds: " + value);
        }
    } else {
        return false;
    }
    return true;
}

} // namespace

std::optional<Viewer> viewerOf(AssetKind kind)
{
    switch (kind) {
    case AssetKind::Model:
    case AssetKind::Map: return Viewer::Viewport;
    case AssetKind::Texture: return Viewer::Texture;
    case AssetKind::Sound:
    case AssetKind::Voice:
    case AssetKind::Speech:
    case AssetKind::Action: return Viewer::Sound;
    case AssetKind::Video: return Viewer::Video;
    case AssetKind::Layout: return Viewer::Window;
    default: return std::nullopt;
    }
}

namespace {

/// A word of the --texture switch that shapes a replace: the words of a form
/// and the name of a texture added; false for any other word.
bool readTextureEdit(const Entry& entry, ReadState<TextureState>& read)
{
    if (entry.key == "add" && !entry.value.empty()) {
        read.state.add = entry.value; // a name keeps its case
        return true;
    }
    if (entry.key != "size" && entry.key != "format" && entry.key != "levels" && entry.key != "normal") {
        return false;
    }
    if (Status status = lab::addFormWord(read.state.form, entry.key + "=" + lower(entry.value)); !status) {
        read.problems.push_back(status.error().message);
    }
    return true;
}

} // namespace

ReadState<TextureState> readTextureSwitch(std::string_view settings)
{
    ReadState<TextureState> read;
    for (const Entry& entry : entriesOf(settings)) {
        const std::string value = lower(entry.value);
        const std::optional<int> amount = intOf(value);
        if (entry.key == "channel") {
            read.state.channel = channelNamed(value);
            if (!read.state.channel) {
                read.problems.push_back("unknown channel: " + value);
            }
        } else if (entry.key == "face" && amount) {
            read.state.face = amount;
        } else if (entry.key == "mip" && amount) {
            read.state.mip = amount;
        } else if (entry.key == "zoom" && value == "fit") {
            read.state.zoom.reset(); // what an opened picture does anyway
        } else if (entry.key == "zoom" && amount) {
            read.state.zoom = static_cast<float>(*amount) / 100.0f;
        } else if (entry.key == "replace" && !entry.value.empty()) {
            read.state.replace = entry.value; // a path keeps its case
        } else if (entry.key == "confirm" && (value == "1" || value == "yes")) {
            read.state.confirm = true;
        } else if (!readTextureEdit(entry, read)) {
            read.problems.push_back("unknown texture view setting: " + lower(entry.raw));
        }
    }
    return read;
}

/// An edit of the --window switch, or a select behind one: a step of its
/// own, in order; the values keep their case.
bool readWindowStep(const Entry& entry, WindowState& state)
{
    const bool edit = entry.key == "move" || entry.key == "size" || entry.key == "picture" || entry.key == "key" ||
                      entry.key == "field" || entry.key == "save";
    const bool bare = (entry.key == "undo" || entry.key == "redo") && !entry.hasValue;
    const bool later = entry.key == "select" && !state.steps.empty();
    if (((edit || later) && !entry.value.empty()) || bare) {
        state.steps.push_back(WindowState::Step{entry.key, entry.value});
        return true;
    }
    return false;
}

ReadState<WindowState> readWindowSwitch(std::string_view settings)
{
    ReadState<WindowState> read;
    for (const Entry& entry : entriesOf(settings)) {
        const std::string value = lower(entry.value);
        if (readWindowStep(entry, read.state)) {
            continue;
        }
        if (entry.key == "select" && !entry.value.empty()) {
            read.state.select = entry.value; // a name keeps its case
        } else if (entry.key == "language" && text::languageFromName(value)) {
            read.state.language = static_cast<int>(*text::languageFromName(value));
        } else if (entry.key == "hidden" && (value == "on" || value == "off")) {
            read.state.hidden = value == "on";
        } else if (entry.key == "zoom" && value == "fit") {
            read.state.zoom.reset();
        } else if (entry.key == "zoom" && intOf(value) && *intOf(value) > 0) {
            read.state.zoom = static_cast<float>(*intOf(value)) / 100.0f;
        } else if (entry.key == "backdrop" && !entry.value.empty()) {
            read.state.backdrop = entry.value; // a path keeps its case
        } else {
            read.problems.push_back("unknown window view setting: " + lower(entry.raw));
        }
    }
    return read;
}

ReadState<PlaybackState> readSoundSwitch(std::string_view settings)
{
    ReadState<PlaybackState> read;
    for (const Entry& entry : entriesOf(settings)) {
        const std::string value = lower(entry.value);
        if (readTransport(entry.key, value, read)) {
            continue;
        }
        if (entry.key == "loop" && (value == "on" || value == "off")) {
            read.state.loop = value == "on";
        } else if (entry.key == "variant" || entry.key == "all") {
            read.state.plan = entry.key;
        } else {
            read.problems.push_back("unknown sound setting: " + lower(entry.raw));
        }
    }
    return read;
}

ReadState<PlaybackState> readVideoSwitch(std::string_view settings)
{
    ReadState<PlaybackState> read;
    for (const Entry& entry : entriesOf(settings)) {
        const std::string value = lower(entry.value);
        if (readTransport(entry.key, value, read)) {
            continue;
        }
        if (entry.key == "step") {
            const std::optional<int> steps = intOf(value);
            if (steps) {
                read.state.steps = std::max(0, *steps);
            } else {
                read.problems.push_back("step is not a number of pictures: " + value);
            }
        } else {
            read.problems.push_back("unknown video setting: " + lower(entry.raw));
        }
    }
    return read;
}

ReadState<SourceState> readScriptSwitch(std::string_view settings)
{
    ReadState<SourceState> read;
    for (const Entry& entry : entriesOf(settings)) {
        if (!entry.hasValue) {
            continue; // the record that names the script
        }
        if (entry.key == "view") {
            read.state.view = entry.value;
        } else if (entry.key == "find") {
            read.state.find = entry.value;
        } else if (entry.key == "mention") {
            read.state.mention = entry.value;
        } else if (entry.key == "line" && intOf(entry.value).value_or(0) > 0) {
            read.state.line = intOf(entry.value);
        } else if (entry.key == "edit" && (entry.value == "start" || entry.value.starts_with("@"))) {
            read.state.edit = entry.value;
        } else if (entry.key == "apply" && entry.value == "1") {
            read.state.apply = true;
        } else {
            read.problems.push_back("unknown script setting: " + entry.raw);
        }
    }
    return read;
}

ScriptApply scriptApplyOf(std::string_view started, std::string_view text)
{
    return text == started ? ScriptApply::Nothing : ScriptApply::Request;
}

ReadState<SourceState> readXmlSwitch(std::string_view settings)
{
    ReadState<SourceState> read;
    for (const Entry& entry : entriesOf(settings)) {
        if (entry.key == "view") {
            read.state.view = entry.value;
        } else if (entry.key == "find") {
            read.state.find = entry.value;
        } else {
            read.problems.push_back("unknown xml setting: " + entry.raw);
        }
    }
    return read;
}

} // namespace th::app
