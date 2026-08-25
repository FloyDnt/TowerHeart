#pragma once

#include "expansion_filter.hpp"

#include <th/project/catalog.hpp>

#include <QAbstractTableModel>
#include <QWidget>

#include <filesystem>
#include <vector>

class QLineEdit;
class QComboBox;
class QTableView;
class QLabel;

namespace th::app {

class AppContext;

/// Table model over a filtered view of the catalog.
class AssetModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    explicit AssetModel(QObject* parent = nullptr);

    void setEntries(std::vector<const project::AssetEntry*> entries);
    [[nodiscard]] const project::AssetEntry* at(int row) const;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    std::vector<const project::AssetEntry*> m_entries;
};

/// Bottom "Assets" panel: searchable list of everything in the catalog,
/// narrowed by the content tree selection.
class AssetBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit AssetBrowser(AppContext& context, QWidget* parent = nullptr);

public slots:
    void setFilter(const std::filesystem::path& file, th::project::AssetKind kind, bool anyKind,
                   ExpansionFilter expansion = ExpansionFilter::Any);

private:
    void refresh();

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
