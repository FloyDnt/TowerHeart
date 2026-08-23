#pragma once

#include <QString>

class QApplication;

namespace th::app {

/// Dark editor theme: palette plus the style sheet from the resources.
void applyDarkTheme(QApplication& app);

/// Semantic colours for custom painting so panels never hardcode values.
struct ThemeColors
{
    static QString accent();
    static QString panel();
    static QString border();
    static QString textMuted();
};

} // namespace th::app
