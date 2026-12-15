#pragma once

#include "fv/core/Region.h"
#include "fv/ui/export.h"

#include <QImage>
#include <QPointF>
#include <optional>
#include <qwt_plot.h>
#include <qwt_scale_map.h>

class QwtPlotPanner;
class QwtPlotTextLabel;

namespace fv::ui {

class ImageLayerItem;
class RegionOverlayItem;

/// How mouse input navigates the canvas. In every mode left-drag pans, the
/// wheel zooms about the cursor and double-click fits the image.
enum class NavigationMode {
    WheelZoom,       ///< only the above
    RightDragZoom,   ///< also: right-drag zooms about the press point (right/up = in)
};

/// The image canvas of one frame: a QwtPlot with square pixels.
/// Milestone 3 adds multiple layers (docs/DESIGN.md §4).
class FV_UI_EXPORT CanvasView : public QwtPlot {
    Q_OBJECT

public:
    explicit CanvasView(QWidget* parent = nullptr);

    /// Shows an image (row 0 = top). resetView zooms to fit it; otherwise
    /// the current view is kept (e.g. after a level change).
    void setImage(const QImage& image, bool resetView);
    void clearImage();

    /// Fits the whole image in the canvas, keeping pixels square.
    void zoomToFit();

    /// Regions drawn over the image (invisible ones are kept but skipped).
    void setRegions(std::vector<fv::Region> regions);

    NavigationMode navigationMode() const { return navigationMode_; }
    void setNavigationMode(NavigationMode mode);

    /// Live panning (default) redraws the image on every mouse move while
    /// left-dragging. Off: Qwt's snapshot panner, which moves a picture of
    /// the canvas and redraws once on release — cheaper for very large
    /// zoomed-out images.
    bool livePanning() const { return livePanning_; }
    void setLivePanning(bool live);

signals:
    /// Cursor position in data coordinates (pixel centres are integers).
    void cursorMoved(QPointF position);
    void cursorLeft();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void zoomAt(QPointF canvasPos, double factor);
    void keepSquarePixels(QSize oldSize, QSize newSize);
    /// Sets the axis ranges. With deferred, the replot is coalesced into one
    /// per event-loop pass (used while dragging, where moves come in bursts).
    void setView(double xMin, double xMax, double yMin, double yMax, bool deferred = false);

    ImageLayerItem* layer_ = nullptr;
    RegionOverlayItem* regions_ = nullptr;
    QwtPlotTextLabel* placeholder_ = nullptr;
    bool fitPending_ = false;

    NavigationMode navigationMode_ = NavigationMode::WheelZoom;
    struct DragZoom {
        QPointF pressPos;    // canvas pixels
        QPointF anchor;      // data point kept fixed
        double xMin = 0, xMax = 0, yMin = 0, yMax = 0;   // view at press
    };
    std::optional<DragZoom> dragZoom_;

    // Live panning (left-drag): the view follows the cursor on every move,
    // unlike QwtPlotPanner, which slides a snapshot and redraws on release.
    struct Pan {
        QPointF pressPos;
        QwtScaleMap xMap, yMap;   // canvas <-> data at press time
        double xMin = 0, xMax = 0, yMin = 0, yMax = 0;
    };
    std::optional<Pan> pan_;
    bool replotQueued_ = false;
    bool livePanning_ = true;
    QwtPlotPanner* panner_ = nullptr;   // used when livePanning_ is off
};

} // namespace fv::ui
