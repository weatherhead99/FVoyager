#pragma once
// Regions: shapes drawn over an image (header sections now; user ROIs,
// remote-API annotations and region files later). No GUI dependency.

#include "fv/core/ColorMap.h"
#include "fv/core/export.h"

#include <string>
#include <vector>

namespace fv {

enum class RegionShape {
    Rectangle,
    // Later: Polygon, Circle, Line (cut lines), Point.
};

struct RegionStyle {
    Rgba color{0, 255, 0, 255};
    double lineWidth = 1.5;   ///< screen pixels (cosmetic)
    bool dashed = false;
    bool showLabel = true;
};

/// One region in image data coordinates: pixel centres at integers, pixel
/// (0, 0) at the bottom left, so the whole image spans
/// [-0.5, width - 0.5] x [-0.5, height - 0.5] — the canvas coordinates.
struct FV_CORE_EXPORT Region {
    RegionShape shape = RegionShape::Rectangle;
    std::string name;          ///< label drawn on the canvas, e.g. "DATASEC"
    std::string source;        ///< where it came from, e.g. "header", "user"
    std::string description;   ///< e.g. the header value "[11:522,1:2002]"

    // Rectangle bounds (edges, not centres); xMin <= xMax, yMin <= yMax.
    double xMin = 0.0;
    double xMax = 0.0;
    double yMin = 0.0;
    double yMax = 0.0;

    RegionStyle style;
    bool visible = true;
    /// The frame layer whose own pixels it describes (a mosaic layer's
    /// header section), or -1: the frame as a whole (ROIs, single images).
    int layer = -1;

    double width() const { return xMax - xMin; }
    double height() const { return yMax - yMin; }

    /// Rectangle covering whole pixels [x0, x1] x [y0, y1] (0-based,
    /// inclusive, either order).
    static Region pixelRect(std::string name, long long x0, long long x1, long long y0, long long y1);
};

} // namespace fv
