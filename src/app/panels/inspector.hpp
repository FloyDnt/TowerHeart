#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

class QTreeWidget;
class QLabel;

namespace th::app {

class AppContext;

/// Right side "Inspector": properties of the selected asset and, while a model
/// is open in the viewport, the list of its parts with a visibility switch on
/// every one. Typed editors per asset kind come with the format modules.
class Inspector : public QWidget
{
    Q_OBJECT
public:
    explicit Inspector(AppContext& context, QWidget* parent = nullptr);

private:
    void show(const project::AssetEntry* asset);
    void addRow(const QString& key, const QString& value, const QString& group = {});
    void showParts();
    void highlightPart(int index);

    AppContext& m_context;
    QLabel* m_title = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_partsTitle = nullptr;
    QTreeWidget* m_parts = nullptr;
};

} // namespace th::app
