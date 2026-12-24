#pragma once
// Regions: shapes drawn over an image: header sections, user ROIs,
// remote-API annotations and ds9 region files, in ds9's shapes
// (docs/DESIGN.md §5). No GUI dependency.

#include "fv/core/ColorMap.h"
#include "fv/core/export.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv {

/// The Regions panel row of a mosaic's layer outlines, and their source
/// (fv::io::layerOutlineRegions).
inline constexpr const char* kLayerOutlinesName = "Layers";
inline constexpr const char* kLayerOutlinesSource = "layers";

/// The shapes of ds9's region files. An unrotated Rectangle, a Circle and
/// an Ellipse can be ROIs (isRoiShape); only an unrotated Rectangle is a
/// trim or an overscan area. The others are annotations, drawn and listed
/// but not measured.
enum class RegionShape {
    Rectangle,   ///< xMin..yMax; rotated by `angle` about its centre (ds9 "box")
    Circle,      ///< centre (cx, cy), radius rx
    Ellipse,     ///< centre (cx, cy), semi-axes rx (along `angle`) and ry
    Polygon,     ///< closed through `points`
    Point,       ///< a marker at (cx, cy), `markerSize` screen pixels across
    Line,        ///< from points[0] to points[1], arrowheads by arrowStart/arrowEnd
    Text,        ///< `name` written at (cx, cy), turned by `angle`
    Vector,      ///< from (cx, cy), rx long in the direction `angle`; arrowEnd as ds9's vector=1
};

/// "rectangle", "circle", "ellipse", "polygon", "point", "line", "text",
/// "vector" (the remote API's names); parseRegionShape also takes "" and
/// "box" (rectangle).
FV_CORE_EXPORT const char* regionShapeName(RegionShape shape);
FV_CORE_EXPORT std::optional<RegionShape> parseRegionShape(std::string_view name);

/// A Point region's marker, as ds9's point types.
enum class PointMarker { Circle, Box, Diamond, Cross, X, Arrow, BoxCircle };

/// "circle", "box", "diamond", "cross", "x", "arrow", "boxcircle" (ds9's
/// and the remote API's names).
FV_CORE_EXPORT const char* pointMarkerName(PointMarker marker);
FV_CORE_EXPORT std::optional<PointMarker> parsePointMarker(std::string_view name);

/// The outline's dash pattern. Default: dashed for regions in another
/// frame (RegionStyle::dashed), else solid.
enum class LineStyle { Default, Solid, Dashed, Dotted, DashDot };

/// "default", "solid", "dashed", "dotted", "dash-dot" (the remote API's
/// names); parseLineStyle also accepts "" (default), "dash", "dot" and
/// "dashdot".
FV_CORE_EXPORT const char* lineStyleName(LineStyle style);
FV_CORE_EXPORT std::optional<LineStyle> parseLineStyle(std::string_view name);

struct RegionStyle {
    static constexpr double kDefaultLineWidth = 1.5;

    Rgba color{0, 255, 0, 255};
    double lineWidth = 0.0;   ///< screen pixels (cosmetic); 0: the default width
    LineStyle line = LineStyle::Default;
    /// Drawn in another coordinate frame (e.g. DETSEC): dashed by default,
    /// and not usable for trimming.
    bool dashed = false;
    bool showLabel = true;
    Rgba fill{0, 0, 0, 0};    ///< shading inside; alpha is the opacity (0: none)

    double effectiveLineWidth() const { return lineWidth > 0.0 ? lineWidth : kDefaultLineWidth; }
    LineStyle effectiveLine() const {
        return line != LineStyle::Default ? line : dashed ? LineStyle::Dashed : LineStyle::Solid;
    }
    bool filled() const { return fill.a > 0; }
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
    // For the other shapes the factories below keep them as the shape's
    // bounding box (bounds()), so code that only looks at extents still
    // works.
    double xMin = 0.0;
    double xMax = 0.0;
    double yMin = 0.0;
    double yMax = 0.0;

    // The other shapes' geometry, in the same coordinates (see RegionShape).
    double cx = 0.0, cy = 0.0;   ///< centre, anchor or start
    double rx = 0.0, ry = 0.0;   ///< radius, semi-axes or length
    double angle = 0.0;          ///< degrees counter-clockwise from +x
    std::vector<std::pair<double, double>> points;   ///< polygon vertices, line ends
    PointMarker marker = PointMarker::Circle;
    double markerSize = 11.0;    ///< Point: screen pixels; Text: font size in points, 0 = default
    bool arrowStart = false, arrowEnd = false;

    RegionStyle style;
    bool visible = true;
    /// The frame layer whose own pixels it describes (a mosaic layer's
    /// header section), or -1: the frame as a whole (ROIs, single images).
    int layer = -1;
    /// Drawn on the canvas instead of `name` when set: `name` still says
    /// which row of the Regions panel it is in, e.g. the "Layers" row, whose
    /// outlines each show their layer's label.
    std::string label;
    /// Draw the label centred in the shape rather than at its corner.
    bool centreLabel = false;

    /// What is written on the canvas: `label`, else `name`.
    const std::string& shownLabel() const { return label.empty() ? name : label; }
    double width() const { return xMax - xMin; }
    double height() const { return yMax - yMin; }

    /// An unrotated rectangle: the only shape that can be an ROI, a trim or
    /// an area for statistics.
    bool isAxisRectangle() const { return shape == RegionShape::Rectangle && angle == 0.0; }
    /// A shape that can be an ROI: an unrotated rectangle, a circle or an
    /// ellipse (turned or not). Its pixels are those whose centres are
    /// inside (contains).
    bool isRoiShape() const {
        return isAxisRectangle() || shape == RegionShape::Circle || shape == RegionShape::Ellipse;
    }
    /// Whether (x, y) is inside the shape, its outline included: rectangles
    /// (turned or not), circles, ellipses and polygons (even-odd). Points,
    /// lines, text and vectors have no inside.
    bool contains(double x, double y) const;
    /// The shape's corners or outline points, for drawing and bounds: a
    /// rotated rectangle's four corners, a polygon's or line's points, an
    /// ellipse or circle as `segments` points round it, a vector's two
    /// ends; a point or text gives its anchor.
    std::vector<std::pair<double, double>> outline(int segments = 72) const;
    /// Sets xMin..yMax to the bounding box of outline() (a Rectangle's own
    /// bounds are left as they are). The factories call it; call it again
    /// after changing a shape's geometry.
    void updateBounds();

    /// Rectangle covering whole pixels [x0, x1] x [y0, y1] (0-based,
    /// inclusive, either order).
    static Region pixelRect(std::string name, long long x0, long long x1, long long y0, long long y1);
    /// ds9's box: centre, full width and height, turned by `angle` degrees.
    static Region box(double cx, double cy, double width, double height, double angle = 0.0);
    static Region circle(double cx, double cy, double radius);
    static Region ellipse(double cx, double cy, double rx, double ry, double angle = 0.0);
    static Region polygon(std::vector<std::pair<double, double>> points);
    static Region point(double x, double y, PointMarker marker = PointMarker::Circle, double size = 11.0);
    static Region line(double x0, double y0, double x1, double y1, bool arrowStart = false, bool arrowEnd = false);
    static Region text(double x, double y, std::string text, double angle = 0.0);
    static Region vector(double x, double y, double length, double angle, bool arrow = true);
};

} // namespace fv
