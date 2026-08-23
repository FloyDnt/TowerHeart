#pragma once

#include <th/project/catalog.hpp>

#include <QWidget>

class QTreeWidget;
class QLabel;

namespace th::app {

class AppContext;

/// Right side "Inspector": properties of the selected asset. Today it shows
/// the catalog entry and the record structure; typed editors per asset kind
/// come with the format modules.
class Inspector : public QWidget
{
    Q_OBJECT
public:
    explicit Inspector(AppContext& context, QWidget* parent = nullptr);

private:
    void show(const project::AssetEntry* asset);
    void addRow(const QString& key, const QString& value, const QString& group = {});

    AppContext& m_context;
    QLabel* m_title = nullptr;
    QTreeWidget* m_tree = nullptr;
};

} // namespace th::app
