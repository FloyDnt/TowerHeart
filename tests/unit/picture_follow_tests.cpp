// Which document of the viewport is read again when the pictures the window
// shows for a pack change: at once when its tab is in front, when its tab
// comes back otherwise, never when it drew nothing of the pack.

#include "picture_follow.hpp"

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string>

using th::app::PictureFollow;

TEST_CASE("a document that drew a picture of the pack is read again at once or when its tab comes back", "[state]")
{
    PictureFollow follow;
    const std::string beetle = "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\\10";
    CHECK(follow.changed(beetle, false, true) == PictureFollow::Step::None);
    CHECK(follow.changed(beetle, false, false) == PictureFollow::Step::None);
    CHECK_FALSE(follow.fronted(beetle));
    CHECK(follow.changed(beetle, true, true) == PictureFollow::Step::ReadNow);
    // behind another tab: read when it comes back, once
    CHECK(follow.changed(beetle, true, false) == PictureFollow::Step::ReadWhenFront);
    CHECK(follow.fronted(beetle));
    CHECK_FALSE(follow.fronted(beetle));
    // read anew meanwhile (its tab came back after the viewport held another
    // document): nothing waits
    CHECK(follow.changed(beetle, true, false) == PictureFollow::Step::ReadWhenFront);
    follow.forget(beetle);
    CHECK_FALSE(follow.fronted(beetle));
    // an undo while it waits, then its tab in front: one read
    CHECK(follow.changed(beetle, true, false) == PictureFollow::Step::ReadWhenFront);
    CHECK(follow.changed(beetle, true, true) == PictureFollow::Step::ReadNow);
    CHECK_FALSE(follow.fronted(beetle));
}

TEST_CASE("the pictures that changed while a document was read are handed over once it lands", "[state]")
{
    PictureFollow follow;
    CHECK(follow.takeChangedWhileReading().empty());
    follow.changedWhileReading("Resources/Character Beetle.prp");
    follow.changedWhileReading("Resources/Character Beetle.prp");
    follow.changedWhileReading("Resources/System Content2.prp");
    CHECK(follow.takeChangedWhileReading() ==
          std::set<std::string>{"Resources/Character Beetle.prp", "Resources/System Content2.prp"});
    CHECK(follow.takeChangedWhileReading().empty());
}
