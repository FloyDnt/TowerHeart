// The title of the main window, free of Qt.

#include <catch2/catch_test_macros.hpp>
#include <window_title.hpp>

using th::app::windowTitleText;

TEST_CASE("the window title names the open project and is the bare name with none", "[app]")
{
    CHECK(windowTitleText("Overlord") == "Overlord[*] - TowerHeart");
    // after Close project the name is gone again
    CHECK(windowTitleText("") == "TowerHeart");
}
