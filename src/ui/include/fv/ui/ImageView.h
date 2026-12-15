#pragma once

#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Render.h"
#include "fv/ui/export.h"

#include <QPointF>
#include <QWidget>

#include <memory>

class QLabel;
class QSlider;

namespace fv::ui {

class CanvasView;
class HistogramLUTWidget;

/// One image with its display controls, like pyqtgraph's ImageView: the
/// canvas, the histogram/colour-map panel on the right and, for cubes, a
/// plane slider underneath.
class FV_UI_EXPORT ImageView : public QWidget {
    Q_OBJECT

public:
    explicit ImageView(QWidget* parent = nullptr);

    /// Shows a document: first plane, auto levels (percentile). The view is
    /// fitted to the image unless resetView is false (e.g. when switching
    /// between same-sized HDUs, to keep the zoom and pan).
    void setDocument(std::shared_ptr<fv::ImageDocument> document, bool resetView = true);
    const std::shared_ptr<fv::ImageDocument>& document() const { return document_; }

    std::size_t plane() const { return plane_; }
    void setPlane(std::size_t plane);

    const fv::DisplaySettings& displaySettings() const { return settings_; }
    CanvasView* canvas() const { return canvas_; }

signals:
    /// Human-readable cursor position and pixel value; empty when the
    /// cursor leaves the canvas.
    void pixelInfoChanged(const QString& text);

private:
    void showPlane(bool resetView, bool resetLevels);
    void updateHistogram();
    /// Recomputes the stretched histogram if levels, stretch or plane changed.
    void updateStretchedHistogram();
    void scheduleRender();
    void render(bool resetView);
    void describePixel(QPointF position);

    CanvasView* canvas_ = nullptr;
    HistogramLUTWidget* lut_ = nullptr;
    QWidget* planeBar_ = nullptr;
    QSlider* planeSlider_ = nullptr;
    QLabel* planeLabel_ = nullptr;

    std::shared_ptr<fv::ImageDocument> document_;
    std::size_t plane_ = 0;
    fv::PlaneView view_;
    fv::DisplaySettings settings_;
    bool renderQueued_ = false;
    bool stretchedDirty_ = true;   // plane changed since the last stretched histogram
    fv::Levels stretchedLevels_;
    fv::Stretch stretchedStretch_ = fv::Stretch::Linear;
};

} // namespace fv::ui
