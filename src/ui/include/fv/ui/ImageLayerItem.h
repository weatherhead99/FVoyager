#pragma once

#include "fv/ui/export.h"

#include <QImage>
#include <QRectF>
#include <QTransform>
#include <qwt_plot_item.h>

namespace fv::ui {

/// Draws one rendered layer image in plot (frame) coordinates.
///
/// The image is in layer data coordinates: image row r is data row y = r
/// (row 0 is the bottom for FITS; render with flipY = false), and pixel
/// (i, j) covers [i - 0.5, i + 0.5] x [j - 0.5, j + 0.5]. `toFrame` places
/// the layer in the frame (offsets, flips, binning scale), and only the part
/// inside `clip` (layer data coordinates, e.g. DATASEC edges) is drawn. Only
/// the visible pixels are drawn, nearest-neighbour. Milestone 6 replaces
/// the single image with a tile pyramid.
class FV_UI_EXPORT ImageLayerItem : public QwtPlotItem {
public:
    ImageLayerItem();

    int rtti() const override;

    void setImage(const QImage& image);
    const QImage& image() const { return image_; }

    /// Layer -> frame transform and the drawn area in layer coordinates.
    /// An empty clip means the whole image.
    void setPlacement(const QTransform& toFrame, const QRectF& clip);

    QRectF boundingRect() const override;
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

private:
    QRectF clipRect() const;

    QImage image_;
    QTransform toFrame_;
    QRectF clip_;
};

} // namespace fv::ui
