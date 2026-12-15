#include "fv/ui/MetadataTable.h"

#include <QFontDatabase>
#include <QHeaderView>

namespace fv::ui {

MetadataTable::MetadataTable(QWidget* parent) : QTableWidget(0, 3, parent) {
    setHorizontalHeaderLabels({tr("Key"), tr("Value"), tr("Comment")});
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setAlternatingRowColors(true);
    setWordWrap(false);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 4);
    horizontalHeader()->setStretchLastSection(true);
}

void MetadataTable::setMetadata(const fv::Metadata& metadata) {
    setRowCount(0);
    setRowCount(static_cast<int>(metadata.size()));
    int row = 0;
    for (const fv::MetadataRecord& r : metadata.records()) {
        setItem(row, 0, new QTableWidgetItem(QString::fromStdString(r.key)));
        setItem(row, 1, new QTableWidgetItem(QString::fromStdString(r.value)));
        setItem(row, 2, new QTableWidgetItem(QString::fromStdString(r.comment)));
        ++row;
    }
    resizeColumnToContents(0);
    resizeColumnToContents(1);
}

} // namespace fv::ui
