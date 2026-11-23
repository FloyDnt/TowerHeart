#pragma once

#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/asset.hpp>
#include <th/core/types.hpp>
#include <th/lab/request.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/stats.hpp>

#include <QAbstractItemModel>
#include <QString>
#include <QWidget>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTreeView;

namespace th::app {

class AppContext;
class HexView;

/// Structure tree over the bytes of one record or file, explored a level at a
/// time: a node is taken apart only when it is opened, so the main list of a
/// map costs one list parse and not a walk of ninety thousand entities. The
/// schema names the fields it knows; the rest keep a question mark, which is
/// the whole list of what the research has left.
class LabTreeModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    enum Column
    {
        FieldColumn = 0,
        TypeColumn,
        SizeColumn,
        PreviewColumn,
        ColumnCount
    };

    explicit LabTreeModel(QObject* parent = nullptr);
    ~LabTreeModel() override;

    /// Shows `span` of `bytes`. The bytes are borrowed and have to outlive the
    /// model; `schema` names the fields of the record the span holds.
    void setRoot(ByteSpan bytes, Span span, const lab::ClassSchema* schema);
    void clear();

    [[nodiscard]] Span spanOf(const QModelIndex& index) const;
    /// Field path from the record, "" for the root itself.
    [[nodiscard]] std::string pathOf(const QModelIndex& index) const;
    /// The schema entry of the node, through the records nested on the way to
    /// it; null for the root and for a field the schema does not name.
    [[nodiscard]] const lab::FieldEntry* entryAt(const QModelIndex& index) const;
    /// Why a row the schema names nothing for has no name to get: a record in
    /// a list, or the entry a field of records keeps them in; empty for a
    /// field nobody has explained yet.
    [[nodiscard]] QString unnamedWhy(const QModelIndex& index) const;

    /// The deepest node whose bytes hold `offset`, opening the nodes it passes
    /// through on the way down.
    [[nodiscard]] QModelIndex indexAt(u64 offset);
    /// The node a field path names; an invalid index when no node carries it.
    [[nodiscard]] QModelIndex indexOfPath(std::string_view path);

    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& child) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] bool hasChildren(const QModelIndex& parent = {}) const override;
    [[nodiscard]] bool canFetchMore(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;

private:
    struct Item
    {
        container::Node node;
        std::string path;
        Item* parent = nullptr;
        int row = 0;
        bool opened = false; // the child items below exist
        std::vector<std::unique_ptr<Item>> children;
    };

    [[nodiscard]] Item* itemOf(const QModelIndex& index) const;
    /// Builds the child items of `item` from its own bytes.
    void openItem(Item* item);
    [[nodiscard]] QModelIndex indexOfItem(Item* item) const;
    [[nodiscard]] const lab::FieldEntry* entryOf(const Item& item) const;

    ByteSpan m_bytes;
    const lab::ClassSchema* m_schema = nullptr;
    std::unique_ptr<Item> m_root;
};

/// The Format Lab document: the bytes of one record, pack or map beside the
/// structure the container parser finds in them, the names the schema gives
/// those fields, the readings of the byte under the cursor, a survey of every
/// record of the same class and a value search.
///
/// Read only on purpose. What is known about a field is data in the
/// repository - the schema of th_lab - and a window that let it be edited
/// would turn a fact about the game into a property of one session.
class LabDocument : public QWidget
{
    Q_OBJECT
public:
    explicit LabDocument(AppContext& context, QWidget* parent = nullptr);
    ~LabDocument() override;

    /// Opens the record that key names, or the whole file when it carries no
    /// chunk. The bytes of a pack come from the shared cache, so a record
    /// already on screen elsewhere is not read from disk a second time.
    void open(const AssetRef& ref);
    void closeDocument();

    [[nodiscard]] bool isOpen() const { return !m_span.empty(); }

    /// Applies what the --lab switch asked for beyond the key: the active
    /// page, the node to select, a search to run and where to put the cursor.
    void applyRequest(const lab::LabRequest& request);

signals:
    /// One line about what is open, for the status bar of the window.
    void statusChanged(const QString& text);
    void failed(const QString& message);
    /// The System tables document asked for, from the head of System.psp.
    void tablesRequested();

private:
    /// The pages of the document, in the order the tabs stand.
    enum Page
    {
        StructurePage = 0,
        StatsPage,
        FindPage
    };

    /// The title of what is open and, for the whole of System.psp, the button
    /// of the System tables document.
    QWidget* buildHead();
    QWidget* buildStructurePage();
    QWidget* buildStatsPage();
    QWidget* buildFindPage();

    void showTarget();
    void onTreeSelected(const QModelIndex& index);
    void onCursorMoved(u64 offset);
    /// Fills the Values table and the field card from the byte under the
    /// cursor and the node that holds it.
    void showValues(u64 offset, const QModelIndex& node);
    void selectPath(const std::string& path);
    /// The first widths of the columns of the structure tree.
    void setUpTreeColumns();
    /// The Field column wide enough for the names of the rows laid out.
    void widenFieldColumn();
    /// The tree scrolled across so the name of the row reads, its indent counted.
    void showRowText(const QModelIndex& index);
    /// The first width of the Field column of the structure tree.
    static constexpr int kFieldColumnWidth = 175;

    void startStats();
    void showStats();
    void onJobFinished(u64 id);

    void runFind();
    void showHits();
    void jumpToHit(int row);

    [[nodiscard]] ByteSpan bytes() const;
    [[nodiscard]] QString title() const;

    AppContext& m_context;

    // the open bytes: a pack is held through the shared cache, everything else
    // is read once into m_loose
    std::shared_ptr<const container::Pack> m_pack;
    Bytes m_loose;
    AssetRef m_ref;
    std::filesystem::path m_file;
    Span m_span;
    std::optional<container::Record> m_record;
    lab::Scope m_scope = lab::Scope::Pack;
    const lab::ClassSchema* m_schema = nullptr;

    QLabel* m_title = nullptr;
    QPushButton* m_tablesButton = nullptr;
    QLabel* m_placeholder = nullptr;
    QTabWidget* m_tabs = nullptr;

    QTreeView* m_tree = nullptr;
    LabTreeModel* m_model = nullptr;
    HexView* m_hex = nullptr;
    QTableWidget* m_values = nullptr;
    QLabel* m_card = nullptr;

    QLabel* m_statsHead = nullptr;
    QCheckBox* m_unknownOnly = nullptr;
    QPushButton* m_statsRun = nullptr;
    QTableWidget* m_statsTable = nullptr;
    std::shared_ptr<lab::ClassStats> m_stats;
    /// Result slot of the running survey, written by the worker and read on
    /// the UI thread once the job reports itself finished.
    struct StatsSlot
    {
        lab::ClassStats stats;
    };
    std::shared_ptr<StatsSlot> m_statsSlot;
    u64 m_statsJob = 0;
    std::string m_statsFlag; // the class the table on screen was surveyed for
    /// A survey was asked for before the catalog existed - the --lab switch
    /// runs while the installation is still being indexed - and starts as soon
    /// as it does.
    bool m_statsWanted = false;

    QComboBox* m_findMode = nullptr;
    QLineEdit* m_findValue = nullptr;
    QComboBox* m_findScope = nullptr;
    QPushButton* m_findRun = nullptr;
    QLabel* m_findStatus = nullptr;
    QTableWidget* m_hits = nullptr;
    std::vector<u64> m_hitOffsets;
    std::vector<std::string> m_hitPaths;

    /// Guards the two way selection: the tree moves the hex cursor and the
    /// cursor selects a node, which would otherwise chase each other.
    bool m_syncing = false;
};

} // namespace th::app
