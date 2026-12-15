#include "fv/ui/LayerPanel.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace fv::ui {

namespace {
enum Column { Name, Source, Size, ColumnCount };
} // namespace

LayerPanel::LayerPanel(QWidget* parent) : QWidget(parent) {
    layout_ = new QLabel(this);
    perLayer_ = new QCheckBox(tr("Auto levels per layer"), this);
    perLayer_->setToolTip(tr("Give every layer its own percentile levels (stretch and colour map stay shared).\n"
                             "Dragging the levels in the histogram returns to shared levels."));

    tree_ = new QTreeWidget(this);
    tree_->setColumnCount(ColumnCount);
    tree_->setHeaderLabels({tr("Layer"), tr("Source"), tr("Size")});
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    tree_->setAllColumnsShowFocus(true);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tree_->setToolTip(tr("Tick to show a layer; select to see its header;\n"
                         "double-click to open it on its own (simple mode)"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addWidget(layout_);
    layout->addWidget(perLayer_);
    layout->addWidget(tree_, 1);

    connect(perLayer_, &QCheckBox::toggled, this, &LayerPanel::perLayerLevelsToggled);
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column != Name) return;
        emit layerVisibilityChanged(static_cast<std::size_t>(tree_->indexOfTopLevelItem(item)),
                                    item->checkState(Name) == Qt::Checked);
    });
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current) {
        if (current) emit layerSelected(static_cast<std::size_t>(tree_->indexOfTopLevelItem(current)));
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        emit layerActivated(static_cast<std::size_t>(tree_->indexOfTopLevelItem(item)));
    });
}

void LayerPanel::setFrame(const fv::Frame& frame) {
    const QSignalBlocker blocker(tree_);
    tree_->clear();
    layout_->setText(tr("Layout: %1   (%2 layers)")
                         .arg(QString::fromStdString(frame.layoutName()))
                         .arg(frame.layers().size()));
    for (const fv::Layer& layer : frame.layers()) {
        auto* item = new QTreeWidgetItem(tree_);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(Name, layer.visible ? Qt::Checked : Qt::Unchecked);
        item->setText(Name, QString::fromStdString(layer.name));
        item->setText(Source, QString::fromStdString(layer.source.displayName()));
        const fv::PixelRect shown = layer.shownPixels();
        QString size = QStringLiteral("%1 × %2").arg(layer.width()).arg(layer.height());
        if (layer.crop) size += tr("  (shown %1 × %2)").arg(shown.width()).arg(shown.height());
        item->setText(Size, size);
    }
}

void LayerPanel::clear() {
    const QSignalBlocker blocker(tree_);
    tree_->clear();
    layout_->clear();
}

void LayerPanel::selectLayer(std::size_t layer) {
    const QSignalBlocker blocker(tree_);
    if (QTreeWidgetItem* item = tree_->topLevelItem(static_cast<int>(layer))) {
        tree_->setCurrentItem(item);
        tree_->scrollToItem(item);
    }
}

void LayerPanel::setPerLayerLevels(bool enabled) {
    const QSignalBlocker blocker(perLayer_);
    perLayer_->setChecked(enabled);
}

} // namespace fv::ui
