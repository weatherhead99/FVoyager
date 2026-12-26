#include "fv/ui/CurveList.h"

#include "fv/core/Roi.h"

#include <QAction>
#include <QColorDialog>
#include <QHeaderView>
#include <QKeySequence>
#include <QPainter>
#include <QPixmap>

#include <algorithm>
#include <cmath>

namespace fv::ui {

CurveList::CurveList(const QStringList& columns, QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(static_cast<int>(columns.size()));
    setHeaderLabels(columns);
    setHeaderHidden(columns.size() == 1);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setUniformRowHeights(true);
    if (columns.size() > 1) {
        header()->setStretchLastSection(false);
        header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    }
    auto* remove = new QAction(tr("Delete"), this);
    remove->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    remove->setShortcutContext(Qt::WidgetShortcut);
    addAction(remove);
    connect(remove, &QAction::triggered, this, &CurveList::deleteRequested);
    connect(this, &QTreeWidget::itemSelectionChanged, this, &CurveList::picked);
    connect(this, &QTreeWidget::currentItemChanged, this, &CurveList::picked);
}

QTreeWidgetItem* CurveList::mainItem() const {
    if (QTreeWidgetItem* current = currentItem(); current && current->isSelected()) return current;
    const QList<QTreeWidgetItem*> selected = selectedItems();
    return selected.isEmpty() ? nullptr : selected.last();
}

QIcon CurveList::swatch(const QColor& color) {
    QPixmap pixmap(12, 12);
    pixmap.fill(color.isValid() ? color : QColor(Qt::transparent));
    if (color.isValid()) {   // white shows on a white list, too
        QPainter painter(&pixmap);
        painter.setPen(QColor(128, 128, 128));
        painter.drawRect(0, 0, 11, 11);
    }
    return pixmap;
}

const std::vector<QColor>& CurveList::colors() {
    // The ROIs' after the first, amber, between two they do not have.
    static const std::vector<QColor> list = [] {
        std::vector<QColor> l{QColor(0, 220, 255)};
        for (std::size_t i = 1; i < fv::roiColors().size(); ++i) {
            const fv::Rgba c = fv::roiColors()[i];
            l.emplace_back(c.r, c.g, c.b);
        }
        l.emplace_back(255, 255, 255);
        return l;
    }();
    return list;
}

QColor CurveList::freshColor(const std::vector<QColor>& used) {
    return fv::leastUsedColor(colors(), used);
}

QColor CurveList::companionColor(const QColor& color, std::size_t n) {
    const double hue = std::max(color.hsvHueF(), 0.0F) + 0.618034 * static_cast<double>(n + 1);
    return QColor::fromHsvF(static_cast<float>(hue - std::floor(hue)), n % 2 == 0 ? 0.8F : 0.5F, 1.0F);
}

std::optional<QColor> CurveList::askColor(QWidget* parent, const QColor& initial, const QString& title) {
    const QColor color = QColorDialog::getColor(initial, parent, title);
    return color.isValid() ? std::optional(color) : std::nullopt;
}

} // namespace fv::ui
