#include "picture_follow.hpp"

namespace th::app {

PictureFollow::Step PictureFollow::changed(const std::string& key, bool drew, bool front)
{
    if (!drew) {
        return Step::None;
    }
    if (front) {
        m_waiting.erase(key);
        return Step::ReadNow;
    }
    m_waiting.insert(key);
    return Step::ReadWhenFront;
}

bool PictureFollow::fronted(const std::string& key)
{
    return m_waiting.erase(key) > 0;
}

void PictureFollow::forget(const std::string& key)
{
    m_waiting.erase(key);
}

} // namespace th::app
