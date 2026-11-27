#pragma once

#include <set>
#include <string>
#include <utility>

namespace th::app {

/// Which document of the viewport is read again when the pictures the window
/// shows for a pack change (a step of a session holding a texture edit, its
/// undo or redo, the edits of the file discarded). The viewport holds one
/// document, a model or a map; it knows the packs it was built from: those it
/// drew a picture of (the picture cache of a model job,
/// render::MapObjects::pictureFiles and the pack of the terrain) and every
/// other pack of its record. A document built from the pack is read again at
/// once when its tab is in front, else when its tab comes to the front still
/// holding it; one whose record holds no such pack is left alone.
class PictureFollow
{
public:
    enum class Step
    {
        None,
        ReadNow,
        ReadWhenFront
    };

    /// The pictures of a pack changed: `key` the document the viewport holds,
    /// `reads` that pack is one of its record (it drew a picture of it or was
    /// built from it otherwise), `front` its tab is in front.
    [[nodiscard]] Step changed(const std::string& key, bool reads, bool front);
    /// The tab of `key` came to the front and its viewer still holds the
    /// document: read it again when a change waited for it.
    [[nodiscard]] bool fronted(const std::string& key);
    /// The document of `key` was read anew, or left its viewer: nothing waits
    /// for it any more.
    void forget(const std::string& key);

    /// The pictures of `file` changed while a document of the viewport was
    /// being read, which may have read them before the change.
    void changedWhileReading(const std::string& file) { m_whileReading.insert(file); }
    /// The files noted so, once the document has landed; the note goes.
    [[nodiscard]] std::set<std::string> takeChangedWhileReading() { return std::exchange(m_whileReading, {}); }

private:
    std::set<std::string> m_waiting;
    std::set<std::string> m_whileReading;
};

} // namespace th::app
