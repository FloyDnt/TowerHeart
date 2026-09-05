#pragma once

#include <QWidget>

class QLineEdit;
class QTreeWidget;
class QLabel;

namespace th::app {

class AppContext;

/// "Dialogue" panel: Language/<LANG>/<scene>/ grouped browser of the free
/// dialogue mp3 files, with a name filter above the tree like Assets. A scene
/// row carries its line count and whether a Language/<scene>.8ld companion
/// matches it; a line row carries its line/take and file size (no decoding,
/// so no duration - see th/app/dialogue_index.hpp). Double-clicking a line
/// opens it in the sound document, the same as any other asset.
class DialogueBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit DialogueBrowser(AppContext& context, QWidget* parent = nullptr);

private:
    void rebuild();
    void applyFilter();

    AppContext& m_context;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_count = nullptr;
};

} // namespace th::app
