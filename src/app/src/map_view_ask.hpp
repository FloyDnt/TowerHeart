#pragma once

#include <th/core/types.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

// What the scene of an open map is asked to show, the state of its pieces and
// the scripts of a stage, and which reading of the map brings it. A reading
// takes a while (the Tower 0.2 s, a larger map more), and a hand that asks
// again while one runs means its second ask: an ask is compared with the last
// ask, not with the scene drawn, and only the reading started last is shown.
namespace th::app {

/// The state the structure pieces are drawn in and the scripts of the stage
/// laid over it, in the order they are applied.
struct MapView
{
    int state = 0;
    std::vector<std::string> stage;
    /// The meta ints the scripts of the stage read (map::MetaInts).
    std::map<std::string, i32> ints;

    friend bool operator==(const MapView&, const MapView&) = default;
};

class MapViewAsks
{
public:
    /// The scene of a reading shown: what it draws is what was asked last.
    void shown(MapView view) { m_asked = std::move(view); }

    /// A state asked; true when it differs from the last ask, so a reading of
    /// the map has to start for asked().
    [[nodiscard]] bool askState(int state)
    {
        if (state == m_asked.state) {
            return false;
        }
        m_asked.state = state;
        return true;
    }

    /// The same for the scripts of a stage.
    [[nodiscard]] bool askStage(std::vector<std::string> scripts)
    {
        if (scripts == m_asked.stage) {
            return false;
        }
        m_asked.stage = std::move(scripts);
        return true;
    }

    /// The same for the meta ints the scripts of the stage read.
    [[nodiscard]] bool askInts(std::map<std::string, i32> ints)
    {
        if (ints == m_asked.ints) {
            return false;
        }
        m_asked.ints = std::move(ints);
        return true;
    }

    /// What the next reading of the open map draws.
    [[nodiscard]] const MapView& asked() const { return m_asked; }

    /// A reading of the map started; the ticket it is known by.
    [[nodiscard]] u64 reading() { return ++m_reading; }

    /// The reading `ticket` is the one started last, so its scene is shown;
    /// one an ask came after was started for an ask that no longer holds.
    [[nodiscard]] bool latest(u64 ticket) const { return ticket == m_reading; }

private:
    MapView m_asked;
    u64 m_reading = 0;
};

} // namespace th::app
