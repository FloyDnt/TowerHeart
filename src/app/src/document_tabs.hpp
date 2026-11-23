#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// What a tab of the centre of the window holds: one asset, or one of the four
/// documents that have at most one tab (the text of the whole installation, the
/// quests, the System tables, the Format Lab).
enum class TabKind
{
    Asset,
    Localization,
    Quests,
    Tables,
    Lab
};

/// How a document comes into the tabs. Preview: opened by browsing, it takes the
/// preview tab and replaces what that tab showed. Kept: a tab of its own,
/// brought to the front. Parked: a tab of its own left behind the one in front,
/// its document read once it comes to the front (the --open switches before the
/// last one). Step: opened from the document in front (a link of the
/// Inspector): the tab in front is kept first, then the document opens as a
/// preview, so it never takes the place of the document it came from.
enum class TabUse
{
    Preview,
    Kept,
    Parked,
    Step
};

/// What a document is called in the tabs: its kind, the key of an asset (empty
/// for the other kinds), the name its title shows and the file below the game
/// root its edits go to (empty when it has none).
struct TabDocument
{
    TabKind kind = TabKind::Asset;
    std::string key;
    std::string name;
    std::string file;
};

/// One tab of the strip.
struct DocumentTab
{
    std::uint64_t id = 0;
    TabKind kind = TabKind::Asset;
    /// "<file>|<chunk>" of an asset; empty for the other kinds, which have one
    /// tab each.
    std::string key;
    /// What the title shows: the name of the asset, "Localization".
    std::string name;
    /// The file below the game root the edits of the document go to; empty when
    /// it has none.
    std::string file;
    /// False for the preview tab, the one the next browse replaces.
    bool kept = false;
    /// Its file holds edits no mod folder holds.
    bool dirty = false;
    /// What the status line of the window said when the tab last left the
    /// front; shown again when it comes back without its document read again.
    std::string status;
};

/// What DocumentTabs::open() did.
struct TabOpening
{
    /// The tab of the document.
    std::uint64_t id = 0;
    /// A tab that was not there before; a preview tab taken over is a new tab.
    bool added = false;
    /// The preview tab the document took the place of; whatever was kept for it
    /// goes with it.
    std::optional<std::uint64_t> dropped;
};

/// The longest name a tab shows; a longer one is cut.
inline constexpr std::size_t kTabNameLongest = 48;

/// `name` as a tab shows it: whole up to kTabNameLongest bytes, else cut at a
/// character before that with "..." behind it.
[[nodiscard]] std::string shortTabName(std::string_view name);

/// The tabs of the centre of the window as a plain list, free of Qt: the order
/// of the strip, the tab in front, the order the tabs were in front (the tab
/// used before a closed one comes back), the preview tab and the mark of unsaved
/// edits. There are never two tabs of one asset, and one tab at most of each of
/// the other kinds.
class DocumentTabs
{
public:
    /// Opens a document into the tabs (see TabUse): a document that has a tab
    /// brings it to the front (a kept or a parked open keeps it); otherwise a
    /// preview open takes the preview tab where it stands, and any other adds a
    /// tab at the end of the strip. A step keeps the tab in front first, then
    /// opens as a preview: with the preview kept it adds a new preview tab. A parked tab is kept and does not come to
    /// the front. The name and the file of a tab that was there already follow
    /// the ones given.
    TabOpening open(TabDocument document, TabUse use);

    /// Brings a tab to the front; false when there is no such tab.
    bool bringToFront(std::uint64_t id);
    /// Makes a tab no longer the preview; false when it was kept already or is
    /// not there.
    bool keep(std::uint64_t id);
    /// Notes the line of the status bar of a tab that leaves the front.
    void setStatus(std::uint64_t id, std::string status);
    /// Closes a tab. When it was in front, the tab in front before it comes to
    /// the front, else the tab beside it in the strip; false when there is no
    /// such tab.
    bool close(std::uint64_t id);
    /// Closes every tab but that one, which comes to the front; the closed ids.
    std::vector<std::uint64_t> closeOthers(std::uint64_t id);
    /// Closes every tab; the closed ids.
    std::vector<std::uint64_t> closeAll();
    /// Moves the tab at `from` of the strip to `to`, the others closing up.
    bool move(std::size_t from, std::size_t to);
    /// The files that hold unsaved edits now: the tab of such a file is marked
    /// and kept, and so is a tab of one opened later.
    void setDirtyFiles(const std::vector<std::string>& files);

    /// The title of a tab: its name, with the name of its file when another tab
    /// has the same name, and with its whole key when that is the same too.
    [[nodiscard]] std::string title(std::uint64_t id) const;
    /// The name of a tab for a screen reader: the title as the strip shows it,
    /// the mark of unsaved edits after it, and ", preview" for the preview tab.
    [[nodiscard]] std::string spokenTitle(std::uint64_t id) const;

    [[nodiscard]] const std::vector<DocumentTab>& tabs() const { return m_tabs; }
    [[nodiscard]] bool empty() const { return m_tabs.empty(); }
    [[nodiscard]] std::optional<std::uint64_t> front() const { return m_front; }
    [[nodiscard]] const DocumentTab* find(std::uint64_t id) const;
    /// The tab of an asset by its key, or of one of the other kinds (the key is
    /// then empty).
    [[nodiscard]] const DocumentTab* find(TabKind kind, std::string_view key) const;
    [[nodiscard]] std::optional<std::size_t> indexOf(std::uint64_t id) const;
    /// The tab `step` places along the strip from that one, round the ends: what
    /// Ctrl+Tab (1) and Ctrl+Shift+Tab (-1) bring to the front.
    [[nodiscard]] std::optional<std::uint64_t> neighbour(std::uint64_t id, int step) const;
    /// The tab of that file that was in front last, else the first one of it in
    /// the strip; null when no tab is of that file.
    [[nodiscard]] const DocumentTab* lastUsedOf(std::string_view file) const;

private:
    DocumentTab* findTab(std::uint64_t id);
    /// A step from the tab in front keeps that tab, unless the step opens the
    /// document of that very tab.
    void keepFrontBefore(const TabDocument& document);
    /// The tab comes to the front and to the end of the order of use.
    void putInFront(std::uint64_t id);
    /// Takes the tab out of the strip and of the order of use; the place it
    /// stood in the strip.
    std::size_t remove(std::uint64_t id);
    [[nodiscard]] bool isDirtyFile(const std::string& file) const;

    std::vector<DocumentTab> m_tabs;
    /// The tabs that have been in front, the one in front last.
    std::vector<std::uint64_t> m_used;
    std::optional<std::uint64_t> m_front;
    std::vector<std::string> m_dirtyFiles;
    std::uint64_t m_nextId = 1;
};

} // namespace th::app
