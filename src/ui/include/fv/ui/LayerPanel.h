#pragma once

#include "fv/core/Frame.h"
#include "fv/ui/export.h"

#include <QWidget>

#include <cstddef>

class QCheckBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::ui {

/// The Layers dock of a mosaic frame: the layout in use, a per-layer levels
/// switch, and one row per layer (visibility checkbox, name, source, size).
/// Selecting a row (or clicking a layer on the canvas, via selectLayer)
/// emits layerSelected; double-clicking emits layerActivated.
class FV_UI_EXPORT LayerPanel : public QWidget {
    Q_OBJECT

public:
    explicit LayerPanel(QWidget* parent = nullptr);

    void setFrame(const fv::Frame& frame);
    void clear();

    /// Selects a row without emitting layerSelected.
    void selectLayer(std::size_t layer);
    /// Updates the checkbox without emitting perLayerLevelsToggled.
    void setPerLayerLevels(bool enabled);

signals:
    void layerVisibilityChanged(std::size_t layer, bool visible);
    void layerSelected(std::size_t layer);
    void layerActivated(std::size_t layer);
    void perLayerLevelsToggled(bool enabled);

private:
    QLabel* layout_ = nullptr;
    QCheckBox* perLayer_ = nullptr;
    QTreeWidget* tree_ = nullptr;
};

} // namespace fv::ui
