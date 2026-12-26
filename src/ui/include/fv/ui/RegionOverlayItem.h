#pragma once

#include "fv/core/Region.h"
#include "fv/ui/export.h"

#include <qwt_plot_item.h>

class QFontMetrics;

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fv::ui {

/// Draws fv::Regions over the image in plot (data) coordinates: outlines
/// with a cosmetic pen of the region's colour, dashed if requested, and the
/// name at the top-left corner. Invisible regions are skipped. Not part of
/// autoscaling, so off-image regions (e.g. a DETSEC) do not change the view.
/// The selected ROI is drawn thicker, with handles at its corners and edges
/// (a circle: four on its rim; an ellipse: the ends of its axes).
class FV_UI_EXPORT RegionOverlayItem : public QwtPlotItem {
public:
    RegionOverlayItem();

    int rtti() const override;

    void setRegions(std::vector<fv::Region> regions);
    const std::vector<fv::Region>& regions() const { return regions_; }
    /// Name of the selected ROI (source "roi"); empty for none.
    void setSelected(std::string name);
    const std::string& selected() const { return selected_; }
    /// Draws these ROIs in grey; regions() keeps their colours.
    void setGreyRois(std::set<std::string> names) { greyRois_ = std::move(names); }
    const std::set<std::string>& greyRois() const { return greyRois_; }

    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

    /// A circle's or ellipse's handles in frame coordinates: a circle's
    /// rim at 0°, 90°, 180° and 270°; an ellipse's major axis ends (the
    /// first two) and minor axis ends. Empty for other shapes.
    static std::vector<std::pair<double, double>> roiHandles(const fv::Region& region);

private:
    /// Any shape but an unrotated rectangle: outline (fills are drawn
    /// before), arrowheads, marker or text, and the name above it.
    static void drawShape(QPainter* painter, const fv::Region& region, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                          const QRectF& canvasRect, const QFontMetrics& metrics, bool selected);

    std::vector<fv::Region> regions_;
    std::string selected_;
    std::set<std::string> greyRois_;
};

} // namespace fv::ui
