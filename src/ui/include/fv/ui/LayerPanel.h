#pragma once

#include "fv/core/Frame.h"
#include "fv/ui/export.h"

#include <QWidget>

#include <cstddef>
#include <vector>

class QCheckBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::ui {

/// The Layers dock of a mosaic frame: the layout in use, a per-layer levels
/// switch, and one row per layer (visibility checkbox, name, source, size).
/// Selecting a row (or clicking a layer on the canvas, via selectLayer)
/// emits layerSelected; double-clicking emits layerActivated. Rows can be
/// selected together; the right-click menu shows only the selected layers
/// (showOnlyRequested) or all of them, and flips or turns the selected
/// layers (orientRequested).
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
    /// Updates the checkboxes without emitting layerVisibilityChanged.
    void setVisibilities(const std::vector<bool>& visible);
    /// The selected rows (layer indices), in order; the current row if none.
    std::vector<std::size_t> selectedLayers() const;

signals:
    void layerVisibilityChanged(std::size_t layer, bool visible);
    void layerSelected(std::size_t layer);
    void layerActivated(std::size_t layer);
    void perLayerLevelsToggled(bool enabled);
    /// Flip or turn these layers (right-click menu).
    void orientRequested(const std::vector<std::size_t>& layers, fv::Orientation step);
    void resetOrientationRequested(const std::vector<std::size_t>& layers);
    /// Show these layers and hide the rest (right-click menu).
    void showOnlyRequested(const std::vector<std::size_t>& layers);
    void showAllRequested();
    /// Make each of these layers its own target (right-click menu).
    void addToTargetsRequested(const std::vector<std::size_t>& layers);

private:
    QLabel* layout_ = nullptr;
    QCheckBox* perLayer_ = nullptr;
    QTreeWidget* tree_ = nullptr;
};

} // namespace fv::ui
