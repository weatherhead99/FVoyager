#pragma once
// Qt model over an fv::TableReader: rows are read a block at a time when
// first shown and kept in a bounded cache, so tables of millions of rows
// page smoothly without being loaded.

#include "fv/core/Table.h"

#include <QAbstractTableModel>
#include <QString>

#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace fv::plugins::table {

class TableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    static constexpr std::uint64_t kBlockRows = 256;
    /// (block, column) entries kept; older ones are dropped.
    static constexpr std::size_t kMaxCachedBlocks = 2048;

    explicit TableModel(QObject* parent = nullptr);

    /// Shows `reader` (null: nothing), all columns.
    void setReader(std::shared_ptr<fv::TableReader> reader);
    const std::shared_ptr<fv::TableReader>& reader() const { return reader_; }

    /// Shows only the reader columns listed, in that order.
    void setVisibleColumns(std::vector<std::size_t> columns);
    const std::vector<std::size_t>& visibleColumns() const { return visible_; }
    /// Reader column of a model column (-1 if out of range).
    int readerColumn(int modelColumn) const;
    /// Model column showing a reader column, -1 if hidden.
    int modelColumn(std::size_t readerColumn) const;

    /// Rows beyond what a Qt view can index (2^31 - 1) are not shown.
    bool truncated() const;

    /// Cell text: shown (few array elements, display precision) or full
    /// (all elements, round-trip precision) for copying and export.
    QString cellText(int row, std::size_t readerColumn, bool full);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    /// Tooltip text describing a column (type, unit, shape, ...).
    QString columnDescription(std::size_t readerColumn) const;
    /// Digits shown for a column's floating-point values.
    static int displayPrecision(const fv::TableColumn& column);

private:
    struct Entry {
        fv::ColumnBlock block;
        QString error;   ///< why the block could not be read
        std::uint64_t used = 0;
    };
    /// The cached block holding `row` of `column`, reading it if needed.
    const Entry& entry(std::uint64_t row, std::size_t column) const;

    std::shared_ptr<fv::TableReader> reader_;
    std::vector<std::size_t> visible_;
    mutable std::map<std::pair<std::uint64_t, std::size_t>, Entry> cache_;
    mutable std::uint64_t clock_ = 0;
};

} // namespace fv::plugins::table
