#pragma once
// Right-click submenus to style a region's outline and shading — Line
// Style, Line Width, Fill (none, the line's colour, any colour, opacity) —
// shared by the region list and the ROI panel. Also the small swatch icon
// both show for a style, and the pen and brush the canvas draws with.

#include "fv/core/Region.h"
#include "fv/ui/export.h"

#include <QBrush>
#include <QIcon>
#include <QPen>

#include <functional>

class QMenu;
class QWidget;

namespace fv::ui {

/// Adds Line Style ▸, Line Width ▸ and Fill ▸ to `menu`; picking an entry
/// calls `apply` with `current` changed accordingly. Colour dialogs are
/// parented to `parent`.
FV_UI_EXPORT void addRegionStyleMenus(QMenu& menu, const fv::RegionStyle& current,
                                      std::function<void(const fv::RegionStyle&)> apply, QWidget* parent);

/// The outline pen (cosmetic, `extraWidth` added, e.g. for the selection).
FV_UI_EXPORT QPen regionPen(const fv::RegionStyle& style, double extraWidth = 0.0);
/// The fill, or Qt::NoBrush.
FV_UI_EXPORT QBrush regionBrush(const fv::RegionStyle& style);
/// A small square drawn in the style (fill and outline).
FV_UI_EXPORT QIcon regionSwatch(const fv::RegionStyle& style, int size = 14);

} // namespace fv::ui
