#pragma once

#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Pyramid.h"
#include "fv/core/Render.h"
#include "fv/core/World.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QLabel;
class QSlider;

namespace fv::ui {

class CanvasView;
class HistogramLUTWidget;
class LoadingRing;

/// What the canvas shows where there is no image (around it, and through
/// NaN / blank pixels, which are drawn transparent).
struct CanvasBackground {
    enum class Mode {
        Color,         ///< a fixed colour
        ColorMapLow,   ///< the colour map's low end (black for grey, white for grey_r)
    };
    Mode mode = Mode::Color;
    QColor color = Qt::black;
    friend bool operator==(const CanvasBackground&, const CanvasBackground&) = default;
};

/// One frame with its display controls, like pyqtgraph's ImageView: the
/// canvas, the histogram/colour-map panel on the right and, for cubes, a
/// plane slider underneath. A frame holds one layer (simple mode) or many
/// placed layers (mosaic mode); colour map and stretch are always shared,
/// levels are shared or per layer.
class FV_UI_EXPORT ImageView : public QWidget {
    Q_OBJECT

public:
    explicit ImageView(QWidget* parent = nullptr);
    ~ImageView() override;

    /// The background of every image view (main window and plugin panels);
    /// the application sets it from its settings. Setting it updates all
    /// views at once.
    static CanvasBackground canvasBackground();
    static void setCanvasBackground(const CanvasBackground& background);

    /// The resolution pyramid (on by default): zoomed-out views drawn from
    /// coarser levels and sidebar histograms from a decimated sample. Off,
    /// every view draws full-resolution pixels and histograms read every
    /// pixel (exact, slower on large images). Updates all views at once.
    static bool pyramidEnabled();
    static void setPyramidEnabled(bool enabled);

    /// Simple mode: shows one document (first plane, auto levels). The view
    /// is fitted unless resetView is false (e.g. when switching between
    /// same-sized HDUs, to keep the zoom and pan). Null clears the view.
    void setDocument(std::shared_ptr<fv::ImageDocument> document, bool resetView = true);
    /// The document in simple mode (a one-layer frame); null otherwise.
    std::shared_ptr<fv::ImageDocument> document() const;

    /// Shows a frame (mosaic mode): first plane, auto levels over all layers.
    void setFrame(fv::Frame frame, bool resetView = true);
    const fv::Frame& frame() const { return frame_; }

    /// What is being read, for the ring over the canvas (LoadingRing).
    enum class Reading {
        Nothing,
        /// Something: a ring only if this frame has layers still waiting for
        /// their pixels (Layer::pending()), filling as they arrive.
        Something,
        /// An image for this view: a ring whatever it shows now, in a
        /// corner if that is a whole image.
        ForThisView,
    };
    void setReading(Reading reading);

    /// Replaces the frame's data (e.g. a new remote frame) keeping the view,
    /// the plane if it still exists, and the levels unless resetLevels.
    void updateFrame(fv::Frame frame, bool resetLevels = false);

    void setLayerVisible(std::size_t layer, bool visible);
    /// Sets every layer's visibility at once (missing entries keep theirs)
    /// and fits the view to the visible layers if fit is true.
    void setLayersVisible(const std::vector<bool>& visible, bool fit);

    /// Turns layers on the canvas (flips, quarter turns; fv::orientLayer).
    /// The turns are kept per layer name and applied to every frame shown
    /// later (other HDUs of a mosaic, updates of a target) until reset or
    /// forgotten (forgetOrientation).
    /// Emits dataChanged.
    void orientLayers(const std::vector<std::size_t>& layers, fv::Orientation step);
    /// Undoes the turns of these layers.
    void resetOrientation(const std::vector<std::size_t>& layers);
    /// Forgets every kept turn, so frames shown from now on keep the
    /// placement they are given. The frame on screen stays as it is. For
    /// when the view moves on to other data (a file opened or closed).
    void forgetOrientation();
    /// The map from layer `layer`'s placement as given (setFrame,
    /// updateFrame) to the one shown; identity if it is not turned. Things
    /// placed with the given placement (header regions) map through it.
    fv::Affine2D layerTurn(std::size_t layer) const;
    /// The kept turns, by fv::turnKey (identity turns left out).
    const std::map<std::string, fv::Affine2D>& turns() const { return turns_; }
    /// Replaces the kept turns and turns the layers on screen to match.
    /// Emits dataChanged if any layer moved.
    void setTurns(std::map<std::string, fv::Affine2D> turns);

    // Display settings set from outside the panel (remote API); the panel
    // follows. Manual levels end per-layer levels.
    void setLevels(fv::Levels levels);
    /// Auto levels made before every layer's pixels were there (a mosaic
    /// still being read, remote overviews): made again as they arrive.
    bool autoLevelsPending() const { return autoLevelsPending_; }
    void applyAutoLevels(fv::AutoLevelMode mode);
    void applyAutoLevels(const fv::AutoLevels& method);
    /// Auto levels from only the pixels inside a frame-coordinate rectangle
    /// (an ROI, a dragged box); with per-layer levels, only the layers it
    /// covers change. False, changing nothing, if it covers no valid pixels.
    /// `coarse`: set if a remote layer's pixels came from its overview.
    bool applyAutoLevelsInside(const fv::Region& rect, const fv::AutoLevels& method, bool* coarse = nullptr);
    void setStretch(fv::Stretch stretch);
    void setColorMap(const fv::ColorMap& map);
    /// The colour map's contrast and bias, applied after the stretch as in
    /// ds9 (fv::applyContrastBias). Contrast is kept within [0.05, 50].
    void setContrastBias(double contrast, double bias);
    /// Contrast 1, bias 0.5: the colour map as it is.
    void resetContrastBias();

    /// Per-layer auto levels instead of one set of levels for the frame.
    bool perLayerLevels() const { return perLayerLevels_; }
    void setPerLayerLevels(bool enabled);

    std::size_t plane() const { return plane_; }
    void setPlane(std::size_t plane);

    const fv::DisplaySettings& displaySettings() const { return settings_; }
    CanvasView* canvas() const { return canvas_; }
    /// Moves the histogram and levels panel beside the canvas out of the
    /// view, e.g. to show one panel for several views (the current one's).
    /// The caller places it; the view keeps driving it and deletes it with
    /// itself. Null once taken.
    QWidget* takeLevelsPanel();

    /// The frame's world coordinates (docs/DESIGN.md §3), resolved from the
    /// world settings and the layers as shown (turns included) whenever the
    /// frame, its placements or the settings change.
    const fv::FrameWorld& world() const { return world_; }
    const fv::WorldSettings& worldSettings() const { return worldSettings_; }
    /// Map set by hand or from a profile, header use and alternate. Emits
    /// worldChanged if the result changes.
    void setWorldSettings(const fv::WorldSettings& settings);
    /// Label the canvas axes in world units when the world map is
    /// axis-aligned (true, the default), or always in pixels.
    bool worldAxes() const { return worldAxes_; }
    void setWorldAxes(bool on);
    /// The units of an exported scale bar for `area` (frame coordinates):
    /// the angle per frame unit along x at its centre for a celestial
    /// world, the x scale of an axis-aligned world that has a unit, else
    /// pixels.
    CanvasView::ScaleBar exportScaleBar(const QRectF& area) const;

signals:
    /// Human-readable cursor position and pixel value; empty when the
    /// cursor is not over any layer.
    void pixelInfoChanged(const QString& text);
    /// A layer was clicked on the canvas (index into frame().layers()).
    void layerClicked(std::size_t layer);
    /// Per-layer levels were switched off by dragging the shared levels.
    void perLayerLevelsChanged(bool enabled);
    /// The pixels on screen changed: new frame or data, plane, or a layer
    /// shown or hidden (not levels or colours). E.g. to update ROI statistics.
    void dataChanged();
    /// The image was redrawn: levels, stretch or colour map may have changed.
    void displayChanged();
    /// world() changed: another source, map or description.
    void worldChanged();
    /// Levels were set from a box dragged with the box levels tool; false if
    /// it covered no valid pixels. `coarse`: from a remote overview.
    void boxLevelsApplied(bool applied, bool coarse);
    /// During a right-drag in a colour mode: what it has set, e.g.
    /// "Contrast 1.80, bias 0.42"; empty when the drag ends.
    void colorDragInfo(const QString& text);

private:
    /// Counts the awaited layers and brings the ring up to date.
    void updateLoadingRing();
    void applyBackground();
    // A right-drag in a colour mode (CanvasView's colorDrag* signals):
    // window/level or contrast/bias from the values at the press.
    void startColorDrag(QPointF frame);
    void moveColorDrag(double bias, double contrast);
    void endColorDrag(bool cancelled);
    void resetColorDrag();   // a right double-click: what the mode changes
    struct ColorDrag {
        bool levels = false;                 // window/level, else contrast/bias
        fv::Levels shared;                   // at the press
        std::vector<fv::Levels> layers;      // at the press (per-layer levels)
        std::optional<std::size_t> layer;    // per-layer: the one pressed on; unset = every layer
        double contrast = fv::kDefaultColorContrast;
        double bias = fv::kDefaultColorBias;
    };
    std::optional<ColorDrag> colorDrag_;
    void showPlane(bool resetView, bool resetLevels);
    void computeAutoLevels(const fv::AutoLevels& method);
    std::vector<fv::PlaneView> visibleViews() const;
    void updateHistogram();
    /// Finer histogram of the range the LUT histogram is zoomed into.
    void updateDetailHistogram();
    /// Recomputes the stretched histogram if levels, stretch or plane changed,
    /// or if the shown one was sampled and `sampled` is false. Sampled is
    /// cheap enough to redo on every move while levels are dragged; the rest
    /// use a larger sample (every pixel of images up to ~4 Mpixel), so
    /// narrow levels do not leave the bins sparse.
    void updateStretchedHistogram(bool sampled = false);
    /// The visible layers' planes, decimated for the sidebar histograms.
    std::vector<fv::PlaneView> histogramViews() const;
    void scheduleRender();
    void render(bool resetView);
    void describePixel(QPointF position);
    /// Resolves world_ again if the layers or settings changed since the last
    /// time; updates the axes and emits worldChanged if it changed.
    void updateWorld();
    void applyWorldAxes();

    CanvasView* canvas_ = nullptr;
    LoadingRing* loadingRing_ = nullptr;
    Reading reading_ = Reading::Nothing;
    int awaited_ = 0;   // layers whose pixels are being read
    QPointer<HistogramLUTWidget> lut_;   // may live elsewhere (takeLevelsPanel)
    bool lutTaken_ = false;
    QWidget* planeBar_ = nullptr;
    QSlider* planeSlider_ = nullptr;
    QLabel* planeLabel_ = nullptr;

    /// Applies the kept turns to a frame about to be shown. `update`: it
    /// replaces frame_ (updateFrame), so layers handed back as shown (e.g.
    /// with new crops) are not turned twice.
    void applyTurns(fv::Frame& frame, bool update);
    static std::string turnKey(const fv::Layer& layer, std::size_t index);

    fv::Frame frame_;
    fv::WorldSettings worldSettings_;
    fv::FrameWorld world_;
    std::string worldKey_;      // what world_ was resolved from
    std::string axesKey_;       // what the axes were last set to
    bool worldAxes_ = true;
    std::map<std::string, fv::Affine2D> turns_;   // linear part, per turnKey
    std::vector<fv::Affine2D> givenToFrame_;      // per layer, before turning
    std::vector<fv::PlaneView> views_;   // one per layer, current plane
    // One per layer: the current plane's tiles, built on first render. Local
    // layers: a pyramid of the shown part (crop); remote layers: their tile
    // source, made once per plane.
    struct LayerPyramid {
        std::shared_ptr<const fv::TileSource> source;
        fv::PixelRect shown;
        std::shared_ptr<const fv::RemotePixels> remote;   // remote layers: what `source` serves
        std::size_t plane = 0;
        // Local layers: the pixels it was built from, so an update that
        // keeps them (another layer filled in) keeps the pyramid too.
        std::shared_ptr<const fv::ImageDocument> document;
        std::uint64_t version = 0;
    };
    std::vector<LayerPyramid> pyramids_;
    // Remote layers: the coarsest pyramid level, standing in for the pixels
    // in histograms and auto levels (views_ points into it once it is there).
    struct Overview {
        std::shared_ptr<const fv::TileSource> source;
        std::shared_ptr<const void> keep;
        std::shared_ptr<const fv::RemotePixels> remote;
        std::size_t plane = 0;
    };
    std::vector<Overview> overviews_;
    bool autoLevelsPending_ = false;   // auto levels computed before all overviews arrived
    fv::AutoLevels pendingAuto_;   // the method to redo them with
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    /// Asks for the remote layers' overviews (the coarsest level).
    void requestOverviews();
    /// Some overview arrived: histograms, and auto levels if still pending.
    void overviewArrived();
    /// Text for the value of pixel (x, y) of a remote layer, if its
    /// full-resolution tile is loaded.
    QString remoteValue(std::size_t layer, long long x, long long y) const;
    std::size_t plane_ = 0;
    fv::DisplaySettings settings_;       // shared levels, stretch, colour map
    bool perLayerLevels_ = false;
    std::vector<fv::Levels> layerLevels_;   // used when perLayerLevels_

    bool renderQueued_ = false;
    bool stretchedDirty_ = true;   // data, visibility or per-layer levels changed
    fv::Levels stretchedLevels_;
    fv::Stretch stretchedStretch_ = fv::Stretch::Linear;
    bool histogramSampled_ = false;   // the shown histogram was made while layers were awaited
    bool stretchedSampled_ = false;   // the shown stretched histogram was sampled
};

} // namespace fv::ui
