#pragma once

#include "fv/core/Region.h"
#include "fv/ui/export.h"

#include <qwt_plot_item.h>

#include <string>
#include <vector>

namespace fv::ui {

/// Draws fv::Regions over the image in plot (data) coordinates: outlines
/// with a cosmetic pen of the region's colour, dashed if requested, and the
/// name at the top-left corner. Invisible regions are skipped. Not part of
/// autoscaling, so off-image regions (e.g. a DETSEC) do not change the view.
/// The selected ROI is drawn thicker, with handles at its corners and edges.
class FV_UI_EXPORT RegionOverlayItem : public QwtPlotItem {
public:
    RegionOverlayItem();

    int rtti() const override;

    void setRegions(std::vector<fv::Region> regions);
    const std::vector<fv::Region>& regions() const { return regions_; }
    /// Name of the selected ROI (source "roi"); empty for none.
    void setSelected(std::string name);
    const std::string& selected() const { return selected_; }

    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override;

private:
    std::vector<fv::Region> regions_;
    std::string selected_;
};

} // namespace fv::ui
