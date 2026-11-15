#pragma once

#include "expansion_filter.hpp"

#include <th/core/asset.hpp>
#include <th/project/catalog.hpp>

#include <QAbstractTableModel>
#include <QPixmap>
#include <QWidget>

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

class QLineEdit;
class QComboBox;
class QTableView;
class QLabel;
class QPoint;

namespace th::app {

class AppContext;

/// Table model over a filtered view of the catalog. Model rows carry a
/// rendered thumbnail, asked for while the row paints and filled in when the
/// provider reports it ready.
class AssetModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    explicit AssetModel(AppContext& context, QObject* parent = nullptr);

    void setEntries(std::vector<const project::AssetEntry*> entries);
    [[nodiscard]] const project::AssetEntry* at(int row) const;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    /// A template row is dragged onto the viewport of the open map, where it
    /// becomes a new entity: the drag carries the global id of the template.
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDragActions() const override;

private:
    void onThumbnailReady(const QString& key);

    AppContext& m_context;
    std::vector<const project::AssetEntry*> m_entries;
    /// Keeps every row the same width of icon, so the names line up whatever
    /// the kind of the asset is.
    QPixmap m_blank;
    /// Rows waiting for a thumbnail, by asset key. Filled while painting, so
    /// mutable; dropped whenever the row set changes.
    mutable std::unordered_map<std::string, int> m_pending;
};

/// Bottom "Assets" panel: searchable list of everything in the catalog,
/// narrowed by the content tree selection.
class AssetBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit AssetBrowser(AppContext& context, QWidget* parent = nullptr);

    /// Keys of every selected row, in the order the rows stand. Empty while no
    /// catalog is open.
    [[nodiscard]] std::vector<AssetRef> selectedAssets() const;

signals:
    /// The context menu asked for the bytes of that asset; the window brings
    /// the Format Lab up on it.
    void openInLabRequested(const th::AssetRef& ref);

public slots:
    void setFilter(const std::filesystem::path& file, th::project::AssetKind kind, bool anyKind,
                   ExpansionFilter expansion = ExpansionFilter::Any);

private:
    void refresh();
    /// A double click on a row opens its asset, Ctrl in a tab of its own.
    void openRow(const QModelIndex& index);
    /// Nothing of a closed project stays: the search text, the rows, the count.
    void forgetProject();
    void showContextMenu(const QPoint& where);

    AppContext& m_context;
    AssetModel* m_model = nullptr;
    QLineEdit* m_search = nullptr;
    QComboBox* m_expansionFilter = nullptr;
    QTableView* m_view = nullptr;
    QLabel* m_count = nullptr;
    std::filesystem::path m_fileFilter;
    project::AssetKind m_kind = project::AssetKind::Unknown;
    bool m_anyKind = true;
    ExpansionFilter m_expansion = ExpansionFilter::Any;
};

} // namespace th::app
