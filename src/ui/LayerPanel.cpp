#include "fv/ui/LayerPanel.h"

#include <QAction>
#include <QCheckBox>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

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
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tree_->setToolTip(tr("Tick to show a layer; select to see its header;\n"
                         "double-click to show it on its own (an HDU of a file opens in simple mode);\n"
                         "right-click to show only the selected layers, or to flip or turn them"));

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
    connect(tree_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const std::vector<std::size_t> layers = selectedLayers();
        if (layers.empty()) return;
        QMenu menu(this);
        connect(menu.addAction(layers.size() == 1 ? tr("Show Only This Layer") : tr("Show Only Selected Layers")),
                &QAction::triggered, this, [this, layers] { emit showOnlyRequested(layers); });
        connect(menu.addAction(tr("Show All Layers")), &QAction::triggered, this, [this] { emit showAllRequested(); });
        QAction* toTargets = menu.addAction(layers.size() == 1 ? tr("Add Layer to Targets") : tr("Add Layers to Targets"));
        toTargets->setToolTip(tr("Each layer as its own target (a file's HDU as \"file[EXTNAME]\"), to use alone, in Image "
                           "Math say"));
        connect(toTargets, &QAction::triggered, this, [this, layers] { emit addToTargetsRequested(layers); });
        menu.setToolTipsVisible(true);
        menu.addSeparator();
        const auto add = [&](const QString& text, fv::Orientation step) {
            connect(menu.addAction(text), &QAction::triggered, this, [this, layers, step] { emit orientRequested(layers, step); });
        };
        add(tr("Flip Horizontally"), fv::Orientation::FlipHorizontal);
        add(tr("Flip Vertically"), fv::Orientation::FlipVertical);
        add(tr("Rotate 90° Left"), fv::Orientation::RotateLeft);
        add(tr("Rotate 90° Right"), fv::Orientation::RotateRight);
        menu.addSeparator();
        connect(menu.addAction(tr("Reset Orientation")), &QAction::triggered, this,
                [this, layers] { emit resetOrientationRequested(layers); });
        menu.exec(tree_->viewport()->mapToGlobal(pos));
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

std::vector<std::size_t> LayerPanel::selectedLayers() const {
    std::vector<std::size_t> layers;
    for (QTreeWidgetItem* item : tree_->selectedItems())
        if (const int i = tree_->indexOfTopLevelItem(item); i >= 0) layers.push_back(static_cast<std::size_t>(i));
    if (layers.empty())
        if (const int i = tree_->indexOfTopLevelItem(tree_->currentItem()); i >= 0) layers.push_back(static_cast<std::size_t>(i));
    std::sort(layers.begin(), layers.end());
    return layers;
}

void LayerPanel::setVisibilities(const std::vector<bool>& visible) {
    const QSignalBlocker blocker(tree_);
    for (std::size_t i = 0; i < visible.size(); ++i)
        if (QTreeWidgetItem* item = tree_->topLevelItem(static_cast<int>(i)))
            item->setCheckState(Name, visible[i] ? Qt::Checked : Qt::Unchecked);
}

void LayerPanel::setPerLayerLevels(bool enabled) {
    const QSignalBlocker blocker(perLayer_);
    perLayer_->setChecked(enabled);
}

} // namespace fv::ui
