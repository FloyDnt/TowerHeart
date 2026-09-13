#include "icons.hpp"

#include <QStyle>
#include <QWidget>

namespace th::app {

QIcon iconForKind(AssetKind kind)
{
    return QIcon(QStringLiteral(":/icons/kinds/%1.svg").arg(QString::fromLatin1(assetKindName(kind))));
}

QIcon actionIcon(std::string_view name)
{
    return QIcon(
        QStringLiteral(":/icons/actions/%1.svg").arg(QString::fromUtf8(name.data(), static_cast<int>(name.size()))));
}

QSize smallIconSize(const QWidget& widget)
{
    const int size = widget.style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, &widget);
    return {size, size};
}

} // namespace th::app
