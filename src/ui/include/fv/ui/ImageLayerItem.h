#pragma once

#include "fv/ui/export.h"

#include <QImage>
#include <QRectF>
#include <qwt_plot_item.h>

namespace fv::ui {

/// Draws one rendered image in plot coordinates. Pixel (i, j) covers
/// [i - 0.5, i + 0.5] x [j - 0.5, j + 0.5], so integer coordinates are pixel
/// centres. Only the visible part of the image is drawn, nearest-neighbour.
/// Milestone 3 replaces the single image with a tile pyramid.
class FV_UI_EXPORT ImageLayerItem : public QwtPlotItem {
public:
    ImageLayerItem();

    int rtti() const override;

    /// Image row 0 is the top of the picture (highest y).
    void setImage(const QImage& image);
    const QImage& image() const { return image_; }

    QRectF boundingRect() const override;
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

private:
    QImage image_;
};

} // namespace fv::ui
