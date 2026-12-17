#pragma once

#include "fv/core/Pyramid.h"
#include "fv/core/Render.h"
#include "fv/ui/export.h"

#include <QImage>
#include <QPoint>
#include <QRectF>
#include <QTransform>
#include <memory>
#include <qwt_plot_item.h>

namespace fv::ui {

/// Draws one layer in plot (frame) coordinates from its resolution pyramid.
///
/// Layer data coordinates: data row y = 0 is the bottom (FITS), and pixel
/// (i, j) covers [i - 0.5, i + 0.5] x [j - 0.5, j + 0.5]. `toFrame` places
/// the layer in the frame (offsets, flips, binning scale), and only the part
/// inside `clip` (layer data coordinates, e.g. DATASEC edges) is drawn.
///
/// Each paint uses the pyramid level whose pixels are closest to, but not
/// larger than, one screen pixel, and colours only the tiles on screen
/// (nearest-neighbour). Coloured tiles are kept in one cache shared by all
/// layers and views until the display settings or the pyramid change, so
/// panning re-colours nothing.
class FV_UI_EXPORT ImageLayerItem : public QwtPlotItem {
public:
    ImageLayerItem();
    ~ImageLayerItem() override;

    int rtti() const override;

    /// The layer's pyramid (current plane) and how to colour it. The
    /// pyramid's pixel (0, 0) is layer pixel `origin`: a pyramid of only the
    /// shown part keeps coarse pixels at a crop edge from averaging in what
    /// is cut off (e.g. overscan).
    void setSource(std::shared_ptr<const fv::Pyramid> pyramid, QPoint origin, const fv::DisplaySettings& settings);
    bool hasImage() const;

    /// Layer -> frame transform and the drawn area in layer coordinates.
    /// An empty clip means the whole image.
    void setPlacement(const QTransform& toFrame, const QRectF& clip);

    QRectF boundingRect() const override;
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

    /// The level a paint at `screenPerPixel` screen pixels per layer pixel
    /// uses (0 when zoomed in).
    static std::size_t levelFor(double screenPerPixel, std::size_t levelCount);

    /// Memory for coloured tiles of all layers together (bytes; 256 MB by
    /// default). GUI thread only.
    static void setTileCacheBudget(std::size_t bytes);
    static std::size_t tileCacheBudget();

    /// Debugging aid: outline each drawn tile and label it with its level
    /// and index (View ▸ Show Pyramid Tiles). Takes effect on the next paint.
    static void setShowTiles(bool show);
    static bool showTiles();

    /// Off: always draw level 0 (full resolution), however far zoomed out
    /// (ImageView::setPyramidEnabled). Takes effect on the next paint.
    static void setUsePyramid(bool use);
    static bool usePyramid();

private:
    QRectF clipRect() const;
    QImage tileImage(std::size_t level, std::size_t tx, std::size_t ty) const;

    std::shared_ptr<const fv::Pyramid> pyramid_;
    QPoint origin_;
    fv::DisplaySettings settings_;
    QTransform toFrame_;
    QRectF clip_;
    quint64 serial_;           // identifies this item's tiles in the shared cache
    quint64 generation_ = 0;   // bumped by setSource: older tiles are stale
};

} // namespace fv::ui
