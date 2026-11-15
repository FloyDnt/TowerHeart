#pragma once

#include <string>
#include <string_view>

namespace th::app {

/// The title of the main window: the bare name of the application while no
/// project is open, "<project>[*] - TowerHeart" while one is ("[*]" is where
/// Qt puts the mark of unsaved edits).
[[nodiscard]] std::string windowTitleText(std::string_view project);

} // namespace th::app
