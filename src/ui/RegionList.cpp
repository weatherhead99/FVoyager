#include "fv/ui/RegionList.h"

#include <QContextMenuEvent>
#include <QHeaderView>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>

#include <utility>

namespace fv::ui {

namespace {

enum Column { Name, Description, Source, ColumnCount };

QIcon swatch(const fv::Region& region) {
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    QPen pen(QColor(region.style.color.r, region.style.color.g, region.style.color.b), 2.0,
             region.style.dashed ? Qt::DashLine : Qt::SolidLine);
    painter.setPen(pen);
    painter.drawRect(QRectF(1.5, 1.5, 11, 11));
    return QIcon(pixmap);
}

} // namespace

RegionList::RegionList(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(ColumnCount);
    setHeaderLabels({tr("Region"), tr("Section"), tr("Source")});
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    setToolTip(tr("Tick regions to outline them on the image.\n"
                  "Dashed: sections in another coordinate frame (e.g. DETSEC, the detector),\n"
                  "drawn in this image's pixels for reference."));

    connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column != Name) return;
        const auto index = static_cast<std::size_t>(indexOfTopLevelItem(item));
        if (index >= regions_.size()) return;
        const bool visible = item->checkState(Name) == Qt::Checked;
        if (regions_[index].visible == visible) return;
        regions_[index].visible = visible;
        chosenVisibility_[regions_[index].name] = visible;
        emit regionsChanged(regions_);
    });
}

void RegionList::setRegions(std::vector<fv::Region> regions) {
    regions_ = std::move(regions);
    for (fv::Region& r : regions_) {
        const auto chosen = chosenVisibility_.find(r.name);
        if (chosen != chosenVisibility_.end()) r.visible = chosen->second;
    }
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::rebuild() {
    const QSignalBlocker blocker(this);
    clear();
    for (const fv::Region& r : regions_) {
        auto* item = new QTreeWidgetItem(this);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(Name, r.visible ? Qt::Checked : Qt::Unchecked);
        item->setIcon(Name, swatch(r));
        item->setText(Name, QString::fromStdString(r.name));
        item->setText(Description, QString::fromStdString(r.description));
        item->setText(Source, QString::fromStdString(r.source));
    }
}

void RegionList::setAllVisible(bool visible) {
    for (fv::Region& r : regions_) {
        r.visible = visible;
        chosenVisibility_[r.name] = visible;
    }
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    menu.addAction(tr("Show all"), this, [this] { setAllVisible(true); })->setEnabled(!regions_.empty());
    menu.addAction(tr("Hide all"), this, [this] { setAllVisible(false); })->setEnabled(!regions_.empty());
    menu.exec(event->globalPos());
}

} // namespace fv::ui
