#include "template_drag.hpp"

#include <QMimeData>

namespace th::app {

std::optional<u32> templateIdOf(const QMimeData* mime)
{
    if (mime == nullptr || !mime->hasFormat(QString::fromLatin1(kTemplateMimeType))) {
        return std::nullopt;
    }
    bool ok = false;
    const unsigned id = mime->data(QString::fromLatin1(kTemplateMimeType)).toUInt(&ok);
    if (!ok || id == 0 || id == 0xFFFFFFFFu) {
        return std::nullopt;
    }
    return static_cast<u32>(id);
}

} // namespace th::app
