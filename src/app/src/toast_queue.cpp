#include "toast_queue.hpp"

#include <th/export/export_preset.hpp>

#include <algorithm>
#include <cctype>

namespace th::app {

namespace {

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

std::optional<exporter::ExportLayout> parseLayoutName(std::string_view text)
{
    const std::string lower = toLower(trimmed(text));
    if (lower == "mirror") {
        return exporter::ExportLayout::Mirror;
    }
    if (lower == "flat") {
        return exporter::ExportLayout::Flat;
    }
    return std::nullopt;
}

/// The preset spelled the way the exporter spells it, whatever case the
/// caller used; nullopt when no preset goes by that name.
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

} // namespace

std::uint64_t ToastQueue::push(Toast toast, ToastTime now)
{
    if (!m_toasts.empty()) {
        Toast& last = m_toasts.back();
        if (last.kind == toast.kind && last.title == toast.title && last.text == toast.text) {
            ++last.count;
            last.left = last.kind == ToastKind::Info ? kInfoLifetime : ToastClock::duration{};
            last.runningSince.reset();
            settle(now);
            return last.id;
        }
    }
    toast.id = m_nextId++;
    toast.count = 1;
    toast.left = toast.kind == ToastKind::Info ? kInfoLifetime : ToastClock::duration{};
    toast.runningSince.reset();
    m_toasts.push_back(std::move(toast));
    settle(now);
    return m_toasts.back().id;
}

std::vector<Toast> ToastQueue::visible() const
{
    const std::size_t count = std::min(kMaxVisible, m_toasts.size());
    return std::vector<Toast>(m_toasts.end() - static_cast<std::ptrdiff_t>(count), m_toasts.end());
}

void ToastQueue::settle(ToastTime now)
{
    const std::size_t firstShown = m_toasts.size() > kMaxVisible ? m_toasts.size() - kMaxVisible : 0;
    for (std::size_t i = 0; i < m_toasts.size(); ++i) {
        Toast& toast = m_toasts[i];
        const bool held = std::find(m_held.begin(), m_held.end(), toast.id) != m_held.end();
        const bool runs = toast.kind == ToastKind::Info && i >= firstShown && !held;
        if (toast.runningSince && !runs) {
            toast.left -= now - *toast.runningSince;
            toast.runningSince.reset();
        } else if (!toast.runningSince && runs) {
            toast.runningSince = now;
        }
    }
}

void ToastQueue::tick(ToastTime now)
{
    std::erase_if(m_toasts, [now](const Toast& toast) {
        return toast.kind == ToastKind::Info && toast.runningSince && now - *toast.runningSince >= toast.left;
    });
    settle(now);
}

void ToastQueue::hold(std::uint64_t id, bool on, ToastTime now)
{
    const auto held = std::find(m_held.begin(), m_held.end(), id);
    if (on && held == m_held.end()) {
        m_held.push_back(id);
    } else if (!on && held != m_held.end()) {
        m_held.erase(held);
    }
    settle(now);
}

void ToastQueue::dismiss(std::uint64_t id, ToastTime now)
{
    std::erase_if(m_toasts, [id](const Toast& t) { return t.id == id; });
    std::erase(m_held, id);
    settle(now);
}

Result<ExportSwitch> parseExportSwitch(std::string_view text)
{
    ExportSwitch update;
    bool sawFolder = false;
    const std::string body(text);
    std::size_t pos = 0;
    while (pos <= body.size()) {
        const std::size_t comma = body.find(',', pos);
        const std::string token = body.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        pos = comma == std::string::npos ? body.size() + 1 : comma + 1;

        if (trimmed(token).empty()) {
            continue;
        }
        const std::size_t equals = token.find('=');
        if (equals == std::string::npos) {
            return Error("unknown export switch key: " + trimmed(token));
        }
        const std::string key = toLower(trimmed(token.substr(0, equals)));
        const std::string value = trimmed(token.substr(equals + 1));

        if (key == "folder") {
            if (value.empty()) {
                return Error("folder is empty");
            }
            update.folder = value;
            sawFolder = true;
        } else if (key == "preset") {
            const std::optional<std::string> preset = canonicalPreset(value);
            if (!preset) {
                return Error("unknown export preset: " + value);
            }
            update.preset = *preset;
        } else if (key == "layout") {
            const std::optional<exporter::ExportLayout> layout = parseLayoutName(value);
            if (!layout) {
                return Error("layout is neither mirror nor flat: " + value);
            }
            update.layout = *layout;
        } else {
            return Error("unknown export switch key: " + key);
        }
    }
    if (!sawFolder) {
        return Error("--export needs folder=<path>");
    }
    return update;
}

} // namespace th::app
