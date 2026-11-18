// The asks of the view of an open map: a state or a stage asked while a
// reading of the map runs replaces what that reading was asked, and only the
// reading started last is shown.

#include "map_view_ask.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

using namespace th;
using namespace th::app;

TEST_CASE("the last ask of the view of a map wins over a reading that runs", "[app][map][stage]")
{
    MapViewAsks view;
    view.shown(MapView{0, {}});

    // a box ticked: a reading starts for it
    REQUIRE(view.askStage({"_S03_Fixed"}));
    const u64 first = view.reading();
    // unticked before that reading lands: the ask equals the scene drawn, yet
    // differs from the last ask, so it is a reading of its own
    REQUIRE(view.askStage({}));
    const u64 second = view.reading();
    CHECK(view.asked() == MapView{0, {}});
    // the reading of the first ask is never shown, the second one is
    CHECK_FALSE(view.latest(first));
    CHECK(view.latest(second));
    // the same ask again starts nothing
    CHECK_FALSE(view.askStage({}));

    // the second reading lands; a state and a stage asked one after the other
    // while the next one runs both hold for the reading started last
    view.shown(MapView{0, {}});
    REQUIRE(view.askStage({"_S03_Fixed", "_S03_M01_Lvl1"}));
    const u64 third = view.reading();
    REQUIRE(view.askState(1));
    const u64 fourth = view.reading();
    CHECK(view.asked() == MapView{1, {"_S03_Fixed", "_S03_M01_Lvl1"}});
    CHECK_FALSE(view.latest(third));
    CHECK(view.latest(fourth));
    CHECK_FALSE(view.askState(1));

    // a reading cancelled: the asks go back to the scene shown, so the box
    // ticked again asks for a reading
    view.shown(MapView{0, {}});
    CHECK(view.askStage({"_S03_Fixed"}));
}
