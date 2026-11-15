#include "window_title.hpp"

#include <th/core/version.hpp>

namespace th::app {

std::string windowTitleText(std::string_view project)
{
    if (project.empty()) {
        return kProductName;
    }
    return std::string(project) + "[*] - " + kProductName;
}

} // namespace th::app
