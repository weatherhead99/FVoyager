#include "fv/ui/HduList.h"

#include <algorithm>
#include <QMouseEvent>
#include <QMenu>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QStringList>
#include <QTreeWidgetItemIterator>

namespace fv::ui {

namespace {

enum Column { Index, Name, Kind, Size, Type, ColumnCount };

QString kindText(const io::ImageFileEntry& info) {
    if (!info.kindName.empty()) return QString::fromStdString(info.kindName);
    switch (info.kind) {
    case io::EntryKind::AsciiTable: return HduList::tr("ASCII table");
    case io::EntryKind::BinaryTable: return HduList::tr("binary table");
    case io::EntryKind::Other: return HduList::tr("other");
    case io::EntryKind::Image: break;
    }
    if (info.index == 0) return info.compressed ? HduList::tr("primary (compressed)") : HduList::tr("primary");
    return info.compressed ? HduList::tr("image (compressed)") : HduList::tr("image");
}

QString sizeText(const io::ImageFileEntry& info) {
    if (info.isTable()) return HduList::tr("%L1 rows × %2 cols").arg(info.tableRows).arg(info.tableColumns);
    if (!info.hasImageData()) {
        if (info.kind == io::EntryKind::Image) return HduList::tr("no data");
        if (info.axes.empty()) return QString();   // tables; other entries show their size
    }
    QStringList parts;
    for (long long n : info.axes) parts << QString::number(n);
    return parts.join(QStringLiteral(" × "));
}

} // namespace

HduList::HduList(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(ColumnCount);
    setHeaderLabels({tr("#"), tr("Name"), tr("Kind"), tr("Size"), tr("Type")});
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setAllColumnsShowFocus(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
    header()->setStretchLastSection(false);
    header()->setSectionResizeMode(QHeaderView::ResizeToContents);

    connect(this, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current) {
        if (current) emit hduSelected(current->data(Index, Qt::UserRole).toInt());
    });
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QTreeWidgetItem* item = itemAt(pos);
        if (!item) return;
        const int hdu = item->data(Index, Qt::UserRole).toInt();
        const auto e = std::find_if(hdus_.begin(), hdus_.end(), [hdu](const io::ImageFileEntry& x) { return x.index == hdu; });
        if (e == hdus_.end() || !e->hasImageData()) return;
        QMenu menu(this);
        menu.addAction(tr("Show in New View"), this, [this, hdu] { emit showInNewViewRequested(hdu); })
            ->setToolTip(tr("This entry as its own target, in a new view beside the others"));
        menu.exec(viewport()->mapToGlobal(pos));
    });
}

void HduList::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        event->accept();   // customContextMenuRequested still follows
        return;
    }
    QTreeWidget::mousePressEvent(event);
}

void HduList::setHdus(const std::vector<io::ImageFileEntry>& hdus) {
    const QSignalBlocker blocker(this);
    clear();
    hdus_ = hdus;
    // A tree when entries nest (HDF5 groups); FITS stays a flat list.
    bool nested = false;
    for (const io::ImageFileEntry& info : hdus_) nested = nested || info.parent >= 0;
    setRootIsDecorated(nested);
    std::vector<QTreeWidgetItem*> items(hdus_.size(), nullptr);
    for (const io::ImageFileEntry& info : hdus_) {
        QTreeWidgetItem* up = info.parent >= 0 && info.parent < static_cast<int>(items.size())
                                  ? items[static_cast<std::size_t>(info.parent)]
                                  : nullptr;
        auto* item = up ? new QTreeWidgetItem(up) : new QTreeWidgetItem(this);
        if (info.index >= 0 && info.index < static_cast<int>(items.size())) items[static_cast<std::size_t>(info.index)] = item;
        item->setData(Index, Qt::UserRole, info.index);
        item->setText(Index, QString::number(info.index));
        item->setTextAlignment(Index, Qt::AlignRight | Qt::AlignVCenter);
        // Inside a group, its own name; the whole path is in the tooltip.
        QString name = QString::fromStdString(info.extName);
        if (up && name.contains(u'/')) name = name.mid(name.lastIndexOf(u'/') + 1);
        item->setText(Name, name);
        item->setText(Kind, kindText(info));
        item->setText(Size, sizeText(info));
        item->setText(Type, QString::fromStdString(info.pixelTypeName()));
        item->setToolTip(Name, QString::fromStdString(info.describe()));
        if (!info.hasImageData() && !info.isTable()) {   // only a header to show
            for (int c = 0; c < ColumnCount; ++c) item->setForeground(c, palette().brush(QPalette::Disabled, QPalette::Text));
        }
    }
    if (nested) expandAll();
}

void HduList::clearHdus() {
    const QSignalBlocker blocker(this);
    clear();
    hdus_.clear();
}

void HduList::setDisplayedHdu(int hdu) {
    const QSignalBlocker blocker(this);
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        QTreeWidgetItem* item = *it;
        const bool displayed = item->data(Index, Qt::UserRole).toInt() == hdu;
        for (int c = 0; c < ColumnCount; ++c) {
            QFont font = item->font(c);
            font.setBold(displayed);
            item->setFont(c, font);
        }
        if (displayed) {
            setCurrentItem(item);
            scrollToItem(item);
        }
    }
}

int HduList::nextImageHdu(int from, int step) const {
    const int n = static_cast<int>(hdus_.size());
    if (n == 0 || step == 0) return -1;
    for (int k = 1; k <= n; ++k) {
        const int i = ((from + k * step) % n + n) % n;
        if (hdus_[static_cast<std::size_t>(i)].hasImageData()) return hdus_[static_cast<std::size_t>(i)].index;
    }
    return -1;
}

} // namespace fv::ui
