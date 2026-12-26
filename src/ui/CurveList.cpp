#include "fv/ui/CurveList.h"

#include <QAction>
#include <QColorDialog>
#include <QHeaderView>
#include <QKeySequence>
#include <QPainter>
#include <QPixmap>

#include <algorithm>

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
    // Distinct from the amber ROIs and the green header sections on the image.
    static const std::vector<QColor> list{QColor(0, 220, 255), QColor(255, 80, 200),  QColor(150, 255, 80),
                                          QColor(255, 140, 0), QColor(180, 140, 255), QColor(255, 255, 255)};
    return list;
}

QColor CurveList::freshColor(const std::vector<QColor>& used) {
    const auto uses = [&](const QColor& c) { return std::count(used.begin(), used.end(), c); };
    return *std::min_element(colors().begin(), colors().end(),
                             [&](const QColor& a, const QColor& b) { return uses(a) < uses(b); });
}

std::optional<QColor> CurveList::askColor(QWidget* parent, const QColor& initial, const QString& title) {
    const QColor color = QColorDialog::getColor(initial, parent, title);
    return color.isValid() ? std::optional(color) : std::nullopt;
}

} // namespace fv::ui
