#include "document_tabs.hpp"

#include <algorithm>

namespace th::app {
namespace {

/// The last part of a path spelled with either slash.
std::string_view lastPart(std::string_view path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/// The file a title names a tab by: its file when it has one, else its key.
std::string_view fileOf(const DocumentTab& tab)
{
    return lastPart(tab.file.empty() ? std::string_view(tab.key).substr(0, tab.key.find('|')) : tab.file);
}

} // namespace

std::string shortTabName(std::string_view name)
{
    if (name.size() <= kTabNameLongest) {
        return std::string(name);
    }
    const std::string_view dots = "...";
    std::size_t cut = kTabNameLongest - dots.size();
    // never inside a character of UTF-8: a continuation byte is 10xxxxxx
    while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0u) == 0x80u) {
        --cut;
    }
    return std::string(name.substr(0, cut)) + std::string(dots);
}

TabOpening DocumentTabs::open(TabDocument document, TabUse use)
{
    if (document.kind != TabKind::Asset) {
        document.key.clear(); // one tab of each of the other kinds
    }
    if (use == TabUse::Step) {
        keepFrontBefore(document);
        use = TabUse::Preview;
    }
    if (const DocumentTab* existing = find(document.kind, document.key); existing != nullptr) {
        DocumentTab& tab = *findTab(existing->id);
        tab.name = std::move(document.name);
        tab.file = std::move(document.file);
        tab.dirty = isDirtyFile(tab.file);
        tab.kept = tab.kept || use != TabUse::Preview || tab.dirty;
        if (use != TabUse::Parked) {
            putInFront(tab.id);
        }
        return TabOpening{tab.id, false, std::nullopt};
    }
    DocumentTab tab;
    tab.id = m_nextId++;
    tab.kind = document.kind;
    tab.key = std::move(document.key);
    tab.name = std::move(document.name);
    tab.file = std::move(document.file);
    tab.dirty = isDirtyFile(tab.file);
    tab.kept = use != TabUse::Preview || tab.dirty;
    TabOpening opening{tab.id, true, std::nullopt};
    const auto preview = std::find_if(m_tabs.begin(), m_tabs.end(), [](const DocumentTab& each) { return !each.kept; });
    if (use == TabUse::Preview && preview != m_tabs.end()) {
        opening.dropped = preview->id;
        const std::size_t at = remove(preview->id);
        m_tabs.insert(m_tabs.begin() + static_cast<std::ptrdiff_t>(at), std::move(tab));
    } else {
        m_tabs.push_back(std::move(tab));
    }
    if (use != TabUse::Parked) {
        putInFront(opening.id);
    }
    return opening;
}

bool DocumentTabs::bringToFront(std::uint64_t id)
{
    if (findTab(id) == nullptr) {
        return false;
    }
    putInFront(id);
    return true;
}

bool DocumentTabs::keep(std::uint64_t id)
{
    DocumentTab* tab = findTab(id);
    if (tab == nullptr || tab->kept) {
        return false;
    }
    tab->kept = true;
    return true;
}

void DocumentTabs::setStatus(std::uint64_t id, std::string status)
{
    if (DocumentTab* tab = findTab(id)) {
        tab->status = std::move(status);
    }
}

bool DocumentTabs::close(std::uint64_t id)
{
    if (findTab(id) == nullptr) {
        return false;
    }
    const bool wasFront = m_front == id;
    const std::size_t at = remove(id);
    if (!wasFront) {
        return true;
    }
    m_front.reset();
    if (!m_used.empty()) {
        m_front = m_used.back();
    } else if (!m_tabs.empty()) {
        // no tab was in front before it: the one that stood beside it
        putInFront(m_tabs[std::min(at, m_tabs.size() - 1)].id);
    }
    return true;
}

std::vector<std::uint64_t> DocumentTabs::closeOthers(std::uint64_t id)
{
    std::vector<std::uint64_t> closed;
    if (findTab(id) == nullptr) {
        return closed;
    }
    for (const DocumentTab& tab : m_tabs) {
        if (tab.id != id) {
            closed.push_back(tab.id);
        }
    }
    for (const std::uint64_t each : closed) {
        remove(each);
    }
    putInFront(id);
    return closed;
}

std::vector<std::uint64_t> DocumentTabs::closeAll()
{
    std::vector<std::uint64_t> closed;
    closed.reserve(m_tabs.size());
    for (const DocumentTab& tab : m_tabs) {
        closed.push_back(tab.id);
    }
    m_tabs.clear();
    m_used.clear();
    m_front.reset();
    return closed;
}

bool DocumentTabs::move(std::size_t from, std::size_t to)
{
    if (from >= m_tabs.size() || to >= m_tabs.size()) {
        return false;
    }
    DocumentTab tab = std::move(m_tabs[from]);
    m_tabs.erase(m_tabs.begin() + static_cast<std::ptrdiff_t>(from));
    m_tabs.insert(m_tabs.begin() + static_cast<std::ptrdiff_t>(to), std::move(tab));
    return true;
}

void DocumentTabs::setDirtyFiles(const std::vector<std::string>& files)
{
    m_dirtyFiles = files;
    for (DocumentTab& tab : m_tabs) {
        tab.dirty = isDirtyFile(tab.file);
        tab.kept = tab.kept || tab.dirty;
    }
}

std::string DocumentTabs::title(std::uint64_t id) const
{
    const DocumentTab* tab = find(id);
    if (tab == nullptr) {
        return {};
    }
    bool sameName = false;
    bool sameFile = false;
    for (const DocumentTab& other : m_tabs) {
        if (other.id == tab->id || other.name != tab->name) {
            continue;
        }
        sameName = true;
        sameFile = sameFile || fileOf(other) == fileOf(*tab);
    }
    if (!sameName) {
        return tab->name;
    }
    const std::string_view which = sameFile && !tab->key.empty() ? std::string_view(tab->key) : fileOf(*tab);
    return tab->name + " (" + std::string(which) + ")";
}

std::string DocumentTabs::spokenTitle(std::uint64_t id) const
{
    const DocumentTab* tab = find(id);
    if (tab == nullptr) {
        return {};
    }
    std::string spoken = title(id);
    if (tab->dirty) {
        spoken += " *";
    }
    if (!tab->kept) {
        spoken += ", preview";
    }
    return spoken;
}

const DocumentTab* DocumentTabs::find(std::uint64_t id) const
{
    const auto found =
        std::find_if(m_tabs.begin(), m_tabs.end(), [id](const DocumentTab& tab) { return tab.id == id; });
    return found == m_tabs.end() ? nullptr : &*found;
}

const DocumentTab* DocumentTabs::find(TabKind kind, std::string_view key) const
{
    const auto found = std::find_if(m_tabs.begin(), m_tabs.end(), [kind, key](const DocumentTab& tab) {
        return tab.kind == kind && (kind != TabKind::Asset || tab.key == key);
    });
    return found == m_tabs.end() ? nullptr : &*found;
}

std::optional<std::size_t> DocumentTabs::indexOf(std::uint64_t id) const
{
    const auto found =
        std::find_if(m_tabs.begin(), m_tabs.end(), [id](const DocumentTab& tab) { return tab.id == id; });
    if (found == m_tabs.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - m_tabs.begin());
}

std::optional<std::uint64_t> DocumentTabs::neighbour(std::uint64_t id, int step) const
{
    const std::optional<std::size_t> at = indexOf(id);
    if (!at) {
        return std::nullopt;
    }
    const auto count = static_cast<std::ptrdiff_t>(m_tabs.size());
    const std::ptrdiff_t moved = (static_cast<std::ptrdiff_t>(*at) + step % count + count) % count;
    return m_tabs[static_cast<std::size_t>(moved)].id;
}

const DocumentTab* DocumentTabs::lastUsedOf(std::string_view file) const
{
    if (file.empty()) {
        return nullptr;
    }
    for (auto used = m_used.rbegin(); used != m_used.rend(); ++used) {
        if (const DocumentTab* tab = find(*used); tab != nullptr && tab->file == file) {
            return tab;
        }
    }
    const auto found =
        std::find_if(m_tabs.begin(), m_tabs.end(), [file](const DocumentTab& tab) { return tab.file == file; });
    return found == m_tabs.end() ? nullptr : &*found;
}

DocumentTab* DocumentTabs::findTab(std::uint64_t id)
{
    const auto found =
        std::find_if(m_tabs.begin(), m_tabs.end(), [id](const DocumentTab& tab) { return tab.id == id; });
    return found == m_tabs.end() ? nullptr : &*found;
}

void DocumentTabs::keepFrontBefore(const TabDocument& document)
{
    const DocumentTab* own = find(document.kind, document.key);
    if (m_front && (own == nullptr || own->id != *m_front)) {
        keep(*m_front);
    }
}

void DocumentTabs::putInFront(std::uint64_t id)
{
    std::erase(m_used, id);
    m_used.push_back(id);
    m_front = id;
}

std::size_t DocumentTabs::remove(std::uint64_t id)
{
    std::erase(m_used, id);
    const std::size_t at = indexOf(id).value_or(m_tabs.size());
    if (at < m_tabs.size()) {
        m_tabs.erase(m_tabs.begin() + static_cast<std::ptrdiff_t>(at));
    }
    if (m_front == id) {
        m_front.reset();
    }
    return at;
}

bool DocumentTabs::isDirtyFile(const std::string& file) const
{
    return !file.empty() && std::find(m_dirtyFiles.begin(), m_dirtyFiles.end(), file) != m_dirtyFiles.end();
}

} // namespace th::app
