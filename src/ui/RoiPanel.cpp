#include "fv/ui/RoiPanel.h"

#include "fv/ui/RegionStyleMenu.h"

#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace fv::ui {

namespace {

constexpr int kColorRole = Qt::UserRole + 1;   // the ROI's colour, on the name cell

enum Column { Name, XRange, YRange, Size, Count, Mean, Median, StdDev, Mad, Skew, Kurt, Min, Max, Sum, ColumnCount };

QString number(double v) {
    return std::isnan(v) ? QStringLiteral("—") : QString::number(v, 'g', 7);
}

QIcon swatch(const fv::Region& roi) { return regionSwatch(roi.style, 12); }

} // namespace

RoiPanel::RoiPanel(QWidget* parent) : QWidget(parent) {
    table_ = new QTableWidget(0, ColumnCount, this);
    table_->setHorizontalHeaderLabels({tr("ROI"), tr("x"), tr("y"), tr("Size"), tr("N"), tr("Mean"), tr("Median"),
                                       tr("Std"), tr("σ MAD"), tr("Skew"), tr("Kurt"), tr("Min"), tr("Max"), tr("Sum")});
    table_->horizontalHeaderItem(XRange)->setToolTip(tr("First and last pixel column (0-based, inclusive)"));
    table_->horizontalHeaderItem(YRange)->setToolTip(tr("First and last pixel row (0-based, inclusive; 0 = bottom)"));
    table_->horizontalHeaderItem(Count)->setToolTip(tr("Valid pixels (not NaN, Inf or BLANK) on the shown plane"));
    table_->horizontalHeaderItem(StdDev)->setToolTip(tr("Population standard deviation"));
    table_->horizontalHeaderItem(Mad)->setToolTip(
        tr("Median absolute deviation from the median × 1.4826: a robust estimate of σ for Gaussian noise"));
    table_->horizontalHeaderItem(Skew)->setToolTip(tr("Skewness (population): 0 for symmetric data"));
    table_->horizontalHeaderItem(Kurt)->setToolTip(
        tr("Excess kurtosis (population): 0 for Gaussian noise, positive for heavy tails (e.g. hot pixels)"));
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->setToolTip(tr("Draw ROIs with the ROI tool or Shift+drag on the image; right-click for more"));
    table_->installEventFilter(this);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
        if (column == Name) chooseColor(row);
    });
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { emit roiSelected(selectedName()); });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(table_);
}

int RoiPanel::count() const {
    return table_->rowCount();
}

void RoiPanel::setRois(const std::vector<fv::Region>& rois, const std::vector<fv::RoiStats>& stats) {
    const QString selected = selectedName();
    const QSignalBlocker blocker(table_);
    styles_.clear();
    table_->setRowCount(static_cast<int>(rois.size()));
    for (std::size_t i = 0; i < rois.size(); ++i)
        fillRow(static_cast<int>(i), rois[i], i < stats.size() ? stats[i] : fv::RoiStats{});
    const int row = rowOf(selected);
    if (row >= 0) table_->selectRow(row);
    else table_->clearSelection();
}

void RoiPanel::updateRoi(const fv::Region& roi, const fv::RoiStats& stats) {
    const int row = rowOf(QString::fromStdString(roi.name));
    if (row < 0) return;
    const QSignalBlocker blocker(table_);
    fillRow(row, roi, stats);
}

void RoiPanel::selectRoi(const QString& name) {
    const QSignalBlocker blocker(table_);
    const int row = rowOf(name);
    if (row >= 0) table_->selectRow(row);
    else table_->clearSelection();
}

/// A rectangle's "w × h" in pixels, a circle's diameter "⌀ d", an
/// ellipse's full axes and angle "a × b, θ°".
static QString roiSizeText(const fv::Region& roi) {
    const auto n = [](double v) { return QString::number(v, 'g', 4); };
    if (roi.shape == fv::RegionShape::Circle) return QStringLiteral("⌀ %1").arg(n(2.0 * roi.rx));
    if (roi.shape == fv::RegionShape::Ellipse) {
        QString text = QStringLiteral("%1 × %2").arg(n(2.0 * roi.rx), n(2.0 * roi.ry));
        if (roi.angle != 0.0) text += QStringLiteral(", %1°").arg(n(roi.angle));
        return text;
    }
    return QStringLiteral("%1 × %2").arg(std::llround(roi.width())).arg(std::llround(roi.height()));
}

void RoiPanel::fillRow(int row, const fv::Region& roi, const fv::RoiStats& stats) {
    styles_[QString::fromStdString(roi.name)] = roi.style;
    // Whole pixels covered: a rectangle's edges are at half integers; a
    // circle's or ellipse's pixel centres lie within its bounding box.
    const bool rectangle = roi.isAxisRectangle();
    const long long x0 = rectangle ? std::llround(roi.xMin + 0.5) : static_cast<long long>(std::ceil(roi.xMin));
    const long long x1 = rectangle ? std::llround(roi.xMax - 0.5) : static_cast<long long>(std::floor(roi.xMax));
    const long long y0 = rectangle ? std::llround(roi.yMin + 0.5) : static_cast<long long>(std::ceil(roi.yMin));
    const long long y1 = rectangle ? std::llround(roi.yMax - 0.5) : static_cast<long long>(std::floor(roi.yMax));
    const QString cells[ColumnCount] = {
        QString::fromStdString(roi.name),
        QStringLiteral("%1–%2").arg(x0).arg(x1),
        QStringLiteral("%1–%2").arg(y0).arg(y1),
        roiSizeText(roi),
        stats.count == stats.pixels ? QString::number(stats.count)
                                    : QStringLiteral("%1 / %2").arg(stats.count).arg(stats.pixels),
        number(stats.mean),
        number(stats.median),
        number(stats.stddev),
        number(stats.madStd),
        number(stats.skewness),
        number(stats.kurtosis),
        number(stats.min),
        number(stats.max),
        number(stats.sum),
    };
    for (int c = 0; c < ColumnCount; ++c) {
        QTableWidgetItem* item = table_->item(row, c);
        if (!item) {
            item = new QTableWidgetItem;
            table_->setItem(row, c, item);
        }
        item->setText(cells[c]);
        item->setTextAlignment(c == Name ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignRight | Qt::AlignVCenter);
    }
    table_->item(row, Name)->setIcon(swatch(roi));
    table_->item(row, Name)->setData(kColorRole, QColor(roi.style.color.r, roi.style.color.g, roi.style.color.b));
}

void RoiPanel::chooseColor(int row) {
    const QTableWidgetItem* item = table_->item(row, Name);
    if (!item) return;
    const QString name = item->text();
    const QColor color = QColorDialog::getColor(item->data(kColorRole).value<QColor>(), this, tr("Colour of %1").arg(name));
    if (color.isValid()) emit colorRequested(name, color);
}

int RoiPanel::rowOf(const QString& name) const {
    if (name.isEmpty()) return -1;
    for (int r = 0; r < table_->rowCount(); ++r)
        if (const QTableWidgetItem* item = table_->item(r, Name); item && item->text() == name) return r;
    return -1;
}

QString RoiPanel::selectedName() const {
    const QList<QTableWidgetItem*> items = table_->selectedItems();
    if (items.isEmpty()) return {};
    const QTableWidgetItem* item = table_->item(items.front()->row(), Name);
    return item ? item->text() : QString();
}

void RoiPanel::copyRows(bool all) const {
    // Tab-separated with a header line, for pasting into a spreadsheet.
    QStringList lines;
    QStringList header;
    for (int c = 0; c < ColumnCount; ++c) header << table_->horizontalHeaderItem(c)->text();
    lines << header.join('\t');
    const int selected = rowOf(selectedName());
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (!all && r != selected) continue;
        QStringList cells;
        for (int c = 0; c < ColumnCount; ++c) cells << (table_->item(r, c) ? table_->item(r, c)->text() : QString());
        lines << cells.join('\t');
    }
    QApplication::clipboard()->setText(lines.join('\n') + '\n');
}

void RoiPanel::contextMenuEvent(QContextMenuEvent* event) {
    // Act on the row under the pointer.
    const QPoint inTable = table_->viewport()->mapFrom(this, event->pos());
    if (const QTableWidgetItem* item = table_->itemAt(inTable)) table_->selectRow(item->row());
    const QString name = selectedName();
    QMenu menu(this);
    QAction* rename = menu.addAction(tr("Rename…"), this, [this, name] {
        bool ok = false;
        const QString newName =
            QInputDialog::getText(this, tr("Rename ROI"), tr("New name for %1:").arg(name), QLineEdit::Normal, name, &ok)
                .trimmed();
        if (ok && !newName.isEmpty() && newName != name) emit renameRequested(name, newName);
    });
    QAction* colour = menu.addAction(tr("Colour…"), this, [this, name] { chooseColor(rowOf(name)); });
    if (const auto style = styles_.find(name); !name.isEmpty() && style != styles_.end())
        addRegionStyleMenus(
            menu, style->second, [this, name](const fv::RegionStyle& s) { emit styleRequested(name, s); }, this);
    QAction* levels = menu.addAction(tr("Set Levels from ROI"), this, [this, name] { emit levelsRequested(name); });
    levels->setToolTip(tr("Auto levels (the Auto button's method) from only the pixels inside this ROI"));
    QAction* remove = menu.addAction(tr("Delete"), this, [this, name] { emit deleteRequested(name); });
    QAction* copy = menu.addAction(tr("Copy Row"), this, [this] { copyRows(false); });
    QAction* toAll = menu.addAction(tr("Copy to All Images"), this, [this, name] { emit copyToAllRequested(name); });
    toAll->setToolTip(tr("Put this ROI on every other open image (the file and each target, e.g. the\n"
                         "overscan-corrected one) at the same place, replacing ROIs of the same name"));
    menu.setToolTipsVisible(true);
    for (QAction* a : {rename, colour, levels, remove, copy, toAll}) a->setEnabled(!name.isEmpty());
    menu.addSeparator();
    QAction* copyAll = menu.addAction(tr("Copy All Rows"), this, [this] { copyRows(true); });
    QAction* allToAll =
        menu.addAction(tr("Copy All ROIs to All Images"), this, [this] { emit copyToAllRequested(QString()); });
    QAction* removeAll = menu.addAction(tr("Delete All ROIs"), this, [this] { emit deleteAllRequested(); });
    allToAll->setEnabled(table_->rowCount() > 0);
    copyAll->setEnabled(table_->rowCount() > 0);
    removeAll->setEnabled(table_->rowCount() > 0);
    menu.exec(event->globalPos());
}

bool RoiPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == table_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if ((key == Qt::Key_Delete || key == Qt::Key_Backspace) && !selectedName().isEmpty()) {
            emit deleteRequested(selectedName());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace fv::ui
