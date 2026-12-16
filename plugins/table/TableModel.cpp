#include "TableModel.h"

#include <QApplication>
#include <QBrush>
#include <QPalette>

#include <algorithm>
#include <limits>
#include <numeric>

namespace fv::plugins::table {

namespace {

constexpr std::uint64_t kMaxRows = static_cast<std::uint64_t>(std::numeric_limits<int>::max());

} // namespace

TableModel::TableModel(QObject* parent) : QAbstractTableModel(parent) {}

void TableModel::setReader(std::shared_ptr<fv::TableReader> reader) {
    beginResetModel();
    reader_ = std::move(reader);
    cache_.clear();
    visible_.clear();
    if (reader_) {
        visible_.resize(reader_->columns().size());
        std::iota(visible_.begin(), visible_.end(), std::size_t{0});
    }
    endResetModel();
}

void TableModel::setVisibleColumns(std::vector<std::size_t> columns) {
    if (columns == visible_) return;
    beginResetModel();
    visible_ = std::move(columns);
    endResetModel();
}

int TableModel::readerColumn(int modelColumn) const {
    if (modelColumn < 0 || modelColumn >= static_cast<int>(visible_.size())) return -1;
    return static_cast<int>(visible_[static_cast<std::size_t>(modelColumn)]);
}

int TableModel::modelColumn(std::size_t readerColumn) const {
    const auto it = std::find(visible_.begin(), visible_.end(), readerColumn);
    return it == visible_.end() ? -1 : static_cast<int>(it - visible_.begin());
}

bool TableModel::truncated() const { return reader_ && reader_->rowCount() > kMaxRows; }

int TableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid() || !reader_) return 0;
    return static_cast<int>(std::min(reader_->rowCount(), kMaxRows));
}

int TableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(visible_.size());
}

const TableModel::Entry& TableModel::entry(std::uint64_t row, std::size_t column) const {
    const std::uint64_t block = row / kBlockRows;
    const auto key = std::make_pair(block, column);
    auto it = cache_.find(key);
    if (it == cache_.end()) {
        if (cache_.size() >= kMaxCachedBlocks) {   // drop the least recently used half
            std::vector<std::uint64_t> stamps;
            stamps.reserve(cache_.size());
            for (const auto& [k, e] : cache_) stamps.push_back(e.used);
            std::nth_element(stamps.begin(), stamps.begin() + static_cast<std::ptrdiff_t>(stamps.size() / 2), stamps.end());
            const std::uint64_t cut = stamps[stamps.size() / 2];
            for (auto i = cache_.begin(); i != cache_.end();) i = i->second.used < cut ? cache_.erase(i) : std::next(i);
        }
        Entry e;
        try {
            e.block = reader_->read(column, block * kBlockRows, kBlockRows);
        } catch (const std::exception& ex) {
            e.error = QString::fromLocal8Bit(ex.what());
        }
        it = cache_.emplace(key, std::move(e)).first;
    }
    it->second.used = ++clock_;
    return it->second;
}

int TableModel::displayPrecision(const fv::TableColumn& column) {
    // float32 has ~7 significant digits; more shows conversion noise.
    const bool single = column.typeName.rfind("float32", 0) == 0 || column.typeName.rfind("complex64", 0) == 0 ||
                        column.typeName.rfind("float16", 0) == 0;
    return single ? 7 : 12;
}

QString TableModel::cellText(int row, std::size_t readerColumn, bool full) {
    if (!reader_ || row < 0 || readerColumn >= reader_->columns().size()) return {};
    const fv::TableColumn& col = reader_->columns()[readerColumn];
    const Entry& e = entry(static_cast<std::uint64_t>(row), readerColumn);
    if (!e.error.isEmpty()) return {};
    const std::size_t r = static_cast<std::size_t>(static_cast<std::uint64_t>(row) - e.block.firstRow);
    const bool single = displayPrecision(col) == 7;
    return QString::fromStdString(full ? fv::formatCell(col, e.block, r, 0, single ? 9 : 17)
                                       : fv::formatCell(col, e.block, r, 8, displayPrecision(col)));
}

QVariant TableModel::data(const QModelIndex& index, int role) const {
    if (!reader_ || !index.isValid()) return {};
    const int c = readerColumn(index.column());
    if (c < 0) return {};
    const fv::TableColumn& col = reader_->columns()[static_cast<std::size_t>(c)];
    const auto row = static_cast<std::uint64_t>(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case Qt::ToolTipRole:
    case Qt::ForegroundRole: break;
    case Qt::TextAlignmentRole:
        return QVariant::fromValue(Qt::Alignment((col.isNumeric() && col.isScalar() ? Qt::AlignRight : Qt::AlignLeft) |
                                                 Qt::AlignVCenter));
    default: return {};
    }

    const Entry& e = entry(row, static_cast<std::size_t>(c));
    if (!e.error.isEmpty()) {
        if (role == Qt::DisplayRole) return QStringLiteral("⚠");
        if (role == Qt::ToolTipRole) return e.error;
        return {};
    }
    const std::size_t r = static_cast<std::size_t>(row - e.block.firstRow);
    if (r >= e.block.rowCount()) return {};
    const std::size_t begin = e.block.offsets[r], end = e.block.offsets[r + 1];

    if (role == Qt::ForegroundRole) {
        const bool null = begin < end && e.block.isNull(begin) && end - begin == 1;
        if (null || col.type == fv::ColumnType::Other) return QApplication::palette().brush(QPalette::Disabled, QPalette::Text);
        return {};
    }
    if (role == Qt::ToolTipRole) {   // the whole cell, for arrays and long text
        if (end - begin <= 1 && col.type != fv::ColumnType::String) return {};
        QString text = QString::fromStdString(fv::formatCell(col, e.block, r, 1000, displayPrecision(col)));
        if (text.size() > 4000) text = text.left(4000) + QStringLiteral("…");
        if (!col.isScalar()) text = tr("%1 elements\n%2").arg(end - begin).arg(text);
        return text;
    }
    return QString::fromStdString(fv::formatCell(col, e.block, r, 8, displayPrecision(col)));
}

QString TableModel::columnDescription(std::size_t readerColumn) const {
    if (!reader_ || readerColumn >= reader_->columns().size()) return {};
    const fv::TableColumn& col = reader_->columns()[readerColumn];
    QString text = QStringLiteral("<b>%1</b><br>").arg(QString::fromStdString(col.name).toHtmlEscaped());
    text += tr("Type: %1").arg(QString::fromStdString(col.typeName).toHtmlEscaped());
    if (!col.unit.empty()) text += QStringLiteral("<br>") + tr("Unit: %1").arg(QString::fromStdString(col.unit).toHtmlEscaped());
    if (col.variableLength) text += QStringLiteral("<br>") + tr("Variable-length arrays");
    if (!col.cellShape.empty()) {
        QStringList dims;
        for (std::size_t d : col.cellShape) dims << QString::number(d);
        text += QStringLiteral("<br>") + tr("Cells: %1").arg(dims.join(QStringLiteral(" × ")));
    }
    if (col.nullValue) text += QStringLiteral("<br>") + tr("Null value: %1").arg(*col.nullValue);
    if (!col.description.empty())
        text += QStringLiteral("<br><small>%1</small>")
                    .arg(QString::fromStdString(col.description).toHtmlEscaped().replace('\n', QStringLiteral("<br>")));
    return text;
}

QVariant TableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (!reader_) return {};
    if (orientation == Qt::Vertical) {
        if (role == Qt::DisplayRole) return QString::number(static_cast<qint64>(section) + reader_->firstRowNumber());
        return {};
    }
    const int c = readerColumn(section);
    if (c < 0) return {};
    const fv::TableColumn& col = reader_->columns()[static_cast<std::size_t>(c)];
    if (role == Qt::DisplayRole) {
        QString text = QString::fromStdString(col.name);
        if (!col.unit.empty()) text += QStringLiteral("\n[%1]").arg(QString::fromStdString(col.unit));
        return text;
    }
    if (role == Qt::ToolTipRole) return columnDescription(static_cast<std::size_t>(c));
    return {};
}

} // namespace fv::plugins::table
