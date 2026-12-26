#pragma once

#include "fv/core/TileSource.h"
#include "fv/core/Region.h"
#include "fv/core/Render.h"
#include "fv/ui/export.h"
#include "fv/ui/plugin/CanvasTool.h"

#include <QImage>
#include <QMargins>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QTransform>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <qwt_plot.h>
#include <qwt_scale_map.h>

class QMouseEvent;
class QRubberBand;
class QwtPlotPanner;
class QwtPlotTextLabel;

namespace fv::ui {

class ImageLayerItem;
class RegionOverlayItem;

/// What the right button does on the canvas. In every mode left-drag pans,
/// the wheel zooms about the cursor and double-click fits the image.
enum class NavigationMode {
    WheelZoom,           ///< nothing more: the right button is free
    RightDragZoom,       ///< right-drag zooms about the press point (right/up = in)
    RightDragContrast,   ///< right-drag changes the colour map's contrast and bias, as ds9
    RightDragLevels,     ///< right-drag changes the levels with the same gesture (window/level)
};

/// The modes whose right-drag changes the colours (colorDragged()).
constexpr bool isColorDragMode(NavigationMode mode) {
    return mode == NavigationMode::RightDragContrast || mode == NavigationMode::RightDragLevels;
}

/// One layer for the canvas: its tiles and colouring (see ImageLayerItem
/// for conventions; clip in layer data coordinates, empty = all). The
/// tiles cover the layer's pixels from `origin` on (its shown part).
struct CanvasLayer {
    std::shared_ptr<const fv::TileSource> source;
    QPoint origin;
    fv::DisplaySettings settings;
    QTransform toFrame;
    QRectF clip;
    bool visible = true;
};

/// The canvas of one frame: a QwtPlot with square pixels showing any number
/// of placed layers, plus region overlays (docs/DESIGN.md §3–4).
class FV_UI_EXPORT CanvasView : public QwtPlot {
    Q_OBJECT

public:
    explicit CanvasView(QWidget* parent = nullptr);
    ~CanvasView() override;

    /// Shows the layers, in drawing order (later ones on top). resetView
    /// zooms to fit them; otherwise the view is kept (e.g. after a level
    /// change).
    void setLayers(const std::vector<CanvasLayer>& layers, bool resetView);
    void clearImage();
    /// The text shown while there is no image (default: how to open a
    /// file), e.g. for a plugin's own views; empty restores the default.
    void setPlaceholderText(const QString& text);

    /// Fits all visible layers in the canvas, keeping pixels square.
    void zoomToFit();
    /// The frame rectangle the visible layers cover (empty if none).
    QRectF layersBounds() const;

    /// A scale bar's units: `perFrameUnit` world units per frame unit along
    /// x, near the middle of the exported area. With `angle` they are
    /// degrees, and the bar picks ″, ′ or °; otherwise `unit` names them
    /// (e.g. "mm", "px").
    struct ScaleBar {
        double perFrameUnit = 1.0;
        QString unit;
        bool angle = false;
    };

    /// What renderExport() draws.
    struct ExportOptions {
        QRectF area;              ///< in frame coordinates, as viewRect(); empty: the view
        bool overlays = true;     ///< regions, ROIs and plugin tools' drawings
        /// Overlays drawn as on screen, magnified with the image (line widths,
        /// handles and labels scale); off: at their screen sizes.
        bool scaleOverlays = true;
        /// A colour bar for these settings, to the right of the image: its
        /// ticks in data values, placed with the stretch. Sized like the
        /// overlays: grown with the export when scaleOverlays.
        std::optional<DisplaySettings> colorBar;
        /// Axes below and left of the image, as the canvas's: ticks and
        /// labels in world units where the canvas shows them, else pixels,
        /// with the axis titles. Sized like the colour bar.
        bool axes = false;
        /// A scale bar in the image's lower left corner: a round length,
        /// about a fifth of the image's width, labelled in these units.
        std::optional<ScaleBar> scaleBar;
    };
    /// The room renderExport() needs around an image `image` device pixels
    /// in size, for the colour bar (right) and the axes (left, bottom, and
    /// a little at the top and right for the end labels): the device is the
    /// image grown by these, rounded up to whole pixels.
    QMargins exportMargins(const ExportOptions& options, QSizeF image) const;
    /// Draws the layers of `options.area` over `image` (device pixels of
    /// `painter`), re-rendered at that size rather than copied from the
    /// screen: in pieces, each drawn once every tile it needs at the right
    /// pyramid level is ready. While tiles are missing `wait(done, total)`
    /// is called (pieces done so far, of total) and should process events
    /// for a moment; it returns false to cancel. The image layers are drawn
    /// as pixels (also on a vector device such as PDF), overlays and the
    /// scale bar with the painter; the colour bar and axes go in
    /// exportMargins() around `image`. Returns false if cancelled.
    bool renderExport(QPainter& painter, const QRectF& image, const ExportOptions& options,
                      const std::function<bool(int done, int total)>& wait) const;

    /// The data rectangle on screen (left/right = x range, top/bottom = the
    /// lower/upper y bound), e.g. to come back to it later.
    QRectF viewRect() const;
    /// Shows a rectangle saved with viewRect(); cancels a pending fit.
    void setViewRect(const QRectF& rect);

    /// An axis labelled in world units: world = scale * frame + offset
    /// (scale non-zero; negative runs the other way), with ticks at round
    /// world values.
    struct AxisWorld {
        double scale = 1.0;
        double offset = 0.0;
        QString title;   ///< e.g. "FOCX [mm]"
    };
    /// Labels the axes in world units, or in pixels where unset ("x [px]").
    /// Keeps the view.
    void setAxesWorld(const std::optional<AxisWorld>& x, const std::optional<AxisWorld>& y);

    /// Regions drawn over the image (invisible ones are kept but skipped).
    void setRegions(std::vector<fv::Region> regions);

    // ROIs: regions with source "roi" can be drawn and edited here.
    //  - ROI tool on (setRoiTool), or Shift held: left-drag draws a new ROI
    //    of the shape setRoiShape chose; the tool turns itself off after one.
    //    A circle is drawn from its centre, an ellipse by its bounding box.
    //  - Drag a rectangle's edge or corner, a circle's rim, or an ellipse's
    //    axis handles (length and turn) to resize it; the inside of the
    //    selected ROI to move it; click an ROI to select it.
    //  - Delete/Backspace asks to delete the selected ROI; Escape cancels.
    // Rectangle edges snap to whole pixels; circle and ellipse centres and
    // radii to half pixels. The canvas only reports edits (roiEdited);
    // the owner stores them and sends the regions back with setRegions().
    void setRoiTool(bool on);
    /// Off: no new ROIs (Shift+drag pans like a plain drag), e.g. for views
    /// whose ROIs nobody stores (plugin panels). On by default.
    void setRoiDrawingEnabled(bool enabled) { roiDrawing_ = enabled; }
    bool roiTool() const { return roiTool_; }
    /// The shape new ROIs are drawn as: Rectangle (default), Circle or Ellipse.
    void setRoiShape(fv::RegionShape shape);
    fv::RegionShape roiShape() const { return roiShape_; }
    /// Box zoom, a one-shot tool: while on, left-drag a box to zoom so it
    /// fills the canvas (a click zooms in 2x about it), and the tool turns
    /// itself off; Escape cancels. The ROI tool and box zoom exclude each other.
    void setBoxZoomTool(bool on);
    bool boxZoomTool() const { return boxZoomTool_; }
    /// Levels from a box, a one-shot tool sharing box zoom's gesture: while
    /// on, left-drag a box and boxPicked() reports it, then the tool turns
    /// itself off; a click picks nothing, Escape cancels. Box zoom, box
    /// levels, the ROI tool and plugin tools exclude each other.
    void setBoxLevelsTool(bool on);
    bool boxLevelsTool() const { return boxLevelsTool_; }
    /// Selects an ROI by name (empty: none); emits nothing.
    void selectRoi(const QString& name);
    QString selectedRoi() const;
    /// Draws these ROIs in grey, so the others stand out; they keep their
    /// colours, and are drawn in them again when no longer named.
    void setGreyRois(std::set<std::string> names);
    const std::set<std::string>& greyRois() const;

    // Plugin tools (see CanvasTool for the event order). The canvas does not
    // own them. At most one is active; turning on the ROI tool deactivates
    // it, and activating one turns the ROI tool off.
    void addTool(CanvasTool* tool);
    /// Takes a tool off this canvas (deactivating it first), e.g. to move it
    /// to another view's canvas.
    void removeTool(CanvasTool* tool);
    /// Overlays only drawn, never given input (CanvasTool::snapshot()s of
    /// plugin tools while another view is current). The canvas owns them.
    void addOverlay(CanvasTool* overlay);
    void clearOverlays();
    /// Marks a frame point with a crosshair across the canvas (another
    /// view's cursor, when views lock their crosshairs); nullopt: none.
    void setCrosshair(std::optional<QPointF> frame);
    void setActiveTool(CanvasTool* tool);   ///< nullptr: none
    CanvasTool* activeTool() const { return activeTool_; }
    /// Redraws the tool overlays (coalesced into one replot per event-loop pass).
    void updateOverlay();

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
    /// Left click without dragging, in frame coordinates.
    void clicked(QPointF position);

    void roiToolChanged(bool on);
    void boxZoomToolChanged(bool on);
    void boxLevelsToolChanged(bool on);
    /// A box dragged with the box levels tool, in frame coordinates.
    void boxPicked(QRectF frameRect);
    /// setNavigationMode() changed the mode (plugins' image views follow the
    /// main canvas through this).
    void navigationModeChanged(fv::ui::NavigationMode mode);
    /// A right-drag in a colour mode (isColorDragMode) started at a frame
    /// point. The canvas only reports the gesture; the owner changes the
    /// colours (ImageView).
    void colorDragStarted(QPointF frame);
    /// The drag so far, relative to the press: `bias` to add (dragging the
    /// canvas's full width rightwards adds 1) and `contrast` to multiply by
    /// (its full height upwards multiplies by 10). Shift slows the drag to a
    /// tenth from where it is.
    void colorDragged(double bias, double contrast);
    void colorDragFinished();
    /// Escape during the drag, or the mode was changed: put the colours back.
    void colorDragCancelled();
    /// A right double-click in a colour mode: reset what the mode changes.
    void colorResetRequested();
    void activeToolChanged(CanvasTool* tool);
    /// The visible area changed (pan, zoom, resize).
    void viewChanged();
    /// During a draw, move or resize: the ROI as it is now (empty name while
    /// drawing a new one).
    void roiEditing(const fv::Region& roi);
    /// A draw, move or resize ended: a new ROI (empty name) or the edited one.
    void roiEdited(const fv::Region& roi);
    /// The user selected an ROI on the canvas (empty: none).
    void roiSelected(const QString& name);
    void roiDeleteRequested(const QString& name);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void zoomAt(QPointF canvasPos, double factor);
    void keepSquarePixels(QSize oldSize, QSize newSize);
    /// Sets the axis ranges. With deferred, the replot is coalesced into one
    /// per event-loop pass (used while dragging, where moves come in bursts).
    void setView(double xMin, double xMax, double yMin, double yMax, bool deferred = false);

    enum class RoiHandle {
        None, Move, Left, Right, Bottom, Top, BottomLeft, BottomRight, TopLeft, TopRight, New,
        Radius,      // a circle's rim
        MajorAxis,   // an ellipse's x semi-axis end: its length and the angle
        MinorAxis    // an ellipse's y semi-axis end: its length
    };
    struct RoiHit {
        RoiHandle handle = RoiHandle::None;
        fv::Region roi;
    };
    /// The ROI handle under a canvas position: edges/corners (a circle's
    /// rim, an ellipse's axis ends) of any ROI, inside only for the selected one.
    RoiHit roiHitTest(QPointF pos) const;
    /// Name of the ROI whose inside contains a frame point (selected first).
    std::string roiAt(QPointF frame) const;
    void showEditedRoi(const fv::Region& roi);
    void setSelectedRoi(const std::string& name, bool notify);
    QPointF toFrame(QPointF canvasPos) const;

    CanvasMouseEvent mouseEvent(const QMouseEvent* mouse) const;

    std::optional<QPointF> crosshair_;
    std::vector<QPointer<CanvasTool>> tools_;
    std::vector<QPointer<CanvasTool>> overlays_;
    QPointer<CanvasTool> activeTool_;
    QPointer<CanvasTool> toolDrag_;          // tool owning the current drag
    Qt::MouseButton toolDragButton_ = Qt::NoButton;
    class ToolOverlayItem;
    ToolOverlayItem* toolOverlay_ = nullptr;

    bool roiTool_ = false;
    bool roiDrawing_ = true;
    fv::RegionShape roiShape_ = fv::RegionShape::Rectangle;
    struct RoiDrag {
        RoiHandle handle = RoiHandle::None;
        fv::Region original;
        fv::Region current;
        QPointF pressFrame;   // data point at press
        QPointF pressPos;     // canvas pixels
    };
    std::optional<RoiDrag> roiDrag_;

    std::vector<ImageLayerItem*> layers_;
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
    // A right-drag in a colour mode: the gesture so far, built up move by
    // move so that Shift can slow it without a jump.
    struct ColorDrag {
        QPointF lastPos;          // canvas pixels
        double bias = 0.0;        // added so far
        double logContrast = 0.0; // log10 of the factor so far
    };
    std::optional<ColorDrag> colorDrag_;
    void cancelColorDrag();
    bool boxZoomTool_ = false;
    bool boxLevelsTool_ = false;
    bool boxTool() const { return boxZoomTool_ || boxLevelsTool_; }
    std::optional<QPointF> boxPress_;   // canvas pixels: a box is being dragged
    QRubberBand* box_ = nullptr;
    bool boxJustZoomed_ = false;   // a double-click's second press must not fit
    void zoomToBox(const QRectF& canvasBox);

    // Live panning (left-drag): the view follows the cursor on every move,
    // unlike QwtPlotPanner, which slides a snapshot and redraws on release.
    struct Pan {
        QPointF pressPos;
        QwtScaleMap xMap, yMap;   // canvas <-> data at press time
        double xMin = 0, xMax = 0, yMin = 0, yMax = 0;
    };
    std::optional<Pan> pan_;
    std::optional<QPointF> leftPress_;   // canvas position, for click detection
    bool replotQueued_ = false;
    bool livePanning_ = true;
    QwtPlotPanner* panner_ = nullptr;   // used when livePanning_ is off
};

} // namespace fv::ui
