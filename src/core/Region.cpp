#include "fv/core/Region.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace fv {

const char* lineStyleName(LineStyle style) {
    switch (style) {
    case LineStyle::Default: return "default";
    case LineStyle::Solid: return "solid";
    case LineStyle::Dashed: return "dashed";
    case LineStyle::Dotted: return "dotted";
    case LineStyle::DashDot: return "dash-dot";
    }
    return "default";
}

std::optional<LineStyle> parseLineStyle(std::string_view name) {
    std::string n;
    for (char c : name)
        if (c != '-' && c != '_' && c != ' ') n += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (n.empty() || n == "default") return LineStyle::Default;
    if (n == "solid") return LineStyle::Solid;
    if (n == "dashed" || n == "dash") return LineStyle::Dashed;
    if (n == "dotted" || n == "dot") return LineStyle::Dotted;
    if (n == "dashdot") return LineStyle::DashDot;
    return std::nullopt;
}

namespace {

std::string normalName(std::string_view name) {
    std::string n;
    for (char c : name)
        if (c != '-' && c != '_' && c != ' ') n += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return n;
}

constexpr double kDegree = 3.14159265358979323846 / 180.0;

} // namespace

const char* regionShapeName(RegionShape shape) {
    switch (shape) {
    case RegionShape::Rectangle: return "rectangle";
    case RegionShape::Circle: return "circle";
    case RegionShape::Ellipse: return "ellipse";
    case RegionShape::Polygon: return "polygon";
    case RegionShape::Point: return "point";
    case RegionShape::Line: return "line";
    case RegionShape::Text: return "text";
    case RegionShape::Vector: return "vector";
    }
    return "rectangle";
}

std::optional<RegionShape> parseRegionShape(std::string_view name) {
    const std::string n = normalName(name);
    if (n.empty() || n == "rectangle" || n == "box" || n == "rect") return RegionShape::Rectangle;
    for (RegionShape s : {RegionShape::Circle, RegionShape::Ellipse, RegionShape::Polygon, RegionShape::Point,
                          RegionShape::Line, RegionShape::Text, RegionShape::Vector})
        if (n == regionShapeName(s)) return s;
    return std::nullopt;
}

const char* pointMarkerName(PointMarker marker) {
    switch (marker) {
    case PointMarker::Circle: return "circle";
    case PointMarker::Box: return "box";
    case PointMarker::Diamond: return "diamond";
    case PointMarker::Cross: return "cross";
    case PointMarker::X: return "x";
    case PointMarker::Arrow: return "arrow";
    case PointMarker::BoxCircle: return "boxcircle";
    }
    return "circle";
}

std::optional<PointMarker> parsePointMarker(std::string_view name) {
    const std::string n = normalName(name);
    if (n.empty()) return PointMarker::Circle;
    for (PointMarker m : {PointMarker::Circle, PointMarker::Box, PointMarker::Diamond, PointMarker::Cross,
                          PointMarker::X, PointMarker::Arrow, PointMarker::BoxCircle})
        if (n == pointMarkerName(m)) return m;
    return std::nullopt;
}

std::vector<std::pair<double, double>> Region::outline(int segments) const {
    std::vector<std::pair<double, double>> out;
    const double c = std::cos(angle * kDegree), s = std::sin(angle * kDegree);
    switch (shape) {
    case RegionShape::Rectangle: {
        const double mx = (xMin + xMax) / 2.0, my = (yMin + yMax) / 2.0;
        const double hw = width() / 2.0, hh = height() / 2.0;
        for (const auto& [dx, dy] : {std::pair{-hw, -hh}, std::pair{hw, -hh}, std::pair{hw, hh}, std::pair{-hw, hh}})
            out.emplace_back(mx + dx * c - dy * s, my + dx * s + dy * c);
        break;
    }
    case RegionShape::Circle:
    case RegionShape::Ellipse: {
        const double b = shape == RegionShape::Circle ? rx : ry;
        const int n = std::max(8, segments);
        for (int i = 0; i < n; ++i) {
            const double t = 2.0 * 3.14159265358979323846 * i / n;
            const double dx = rx * std::cos(t), dy = b * std::sin(t);
            out.emplace_back(cx + dx * c - dy * s, cy + dx * s + dy * c);
        }
        break;
    }
    case RegionShape::Polygon:
    case RegionShape::Line: out = points; break;
    case RegionShape::Vector:
        out.emplace_back(cx, cy);
        out.emplace_back(cx + rx * c, cy + rx * s);
        break;
    case RegionShape::Point:
    case RegionShape::Text: out.emplace_back(cx, cy); break;
    }
    return out;
}

bool Region::contains(double x, double y) const {
    // (x, y) relative to the centre, turned back by `angle`: along and across.
    const auto local = [&](double mx, double my) {
        const double c = std::cos(angle * kDegree), s = std::sin(angle * kDegree);
        const double dx = x - mx, dy = y - my;
        return std::pair{dx * c + dy * s, -dx * s + dy * c};
    };
    constexpr double eps = 1e-9;   // a centre on the outline counts
    switch (shape) {
    case RegionShape::Rectangle: {
        if (angle == 0.0) return x >= xMin - eps && x <= xMax + eps && y >= yMin - eps && y <= yMax + eps;
        const auto [u, v] = local((xMin + xMax) / 2.0, (yMin + yMax) / 2.0);
        return std::abs(u) <= width() / 2.0 + eps && std::abs(v) <= height() / 2.0 + eps;
    }
    case RegionShape::Circle: {
        const double dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= rx * rx * (1.0 + eps) + eps;
    }
    case RegionShape::Ellipse: {
        if (rx <= 0.0 || ry <= 0.0) return false;
        const auto [u, v] = local(cx, cy);
        return (u * u) / (rx * rx) + (v * v) / (ry * ry) <= 1.0 + eps;
    }
    case RegionShape::Polygon: {
        bool inside = false;
        for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
            const auto [xi, yi] = points[i];
            const auto [xj, yj] = points[j];
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) inside = !inside;
        }
        return inside;
    }
    case RegionShape::Point:
    case RegionShape::Line:
    case RegionShape::Text:
    case RegionShape::Vector: return false;
    }
    return false;
}

void Region::updateBounds() {
    if (shape == RegionShape::Rectangle) return;
    const auto pts = outline();
    if (pts.empty()) return;
    xMin = xMax = pts.front().first;
    yMin = yMax = pts.front().second;
    for (const auto& [x, y] : pts) {
        xMin = std::min(xMin, x);
        xMax = std::max(xMax, x);
        yMin = std::min(yMin, y);
        yMax = std::max(yMax, y);
    }
}

Region Region::box(double cx, double cy, double width, double height, double angle) {
    Region r;
    r.xMin = cx - std::abs(width) / 2.0;
    r.xMax = cx + std::abs(width) / 2.0;
    r.yMin = cy - std::abs(height) / 2.0;
    r.yMax = cy + std::abs(height) / 2.0;
    r.cx = cx;
    r.cy = cy;
    r.angle = angle;
    return r;
}

Region Region::circle(double cx, double cy, double radius) {
    Region r;
    r.shape = RegionShape::Circle;
    r.cx = cx;
    r.cy = cy;
    r.rx = r.ry = std::abs(radius);
    r.updateBounds();
    return r;
}

Region Region::ellipse(double cx, double cy, double rx, double ry, double angle) {
    Region r;
    r.shape = RegionShape::Ellipse;
    r.cx = cx;
    r.cy = cy;
    r.rx = std::abs(rx);
    r.ry = std::abs(ry);
    r.angle = angle;
    r.updateBounds();
    return r;
}

Region Region::polygon(std::vector<std::pair<double, double>> points) {
    Region r;
    r.shape = RegionShape::Polygon;
    r.points = std::move(points);
    r.updateBounds();
    return r;
}

Region Region::point(double x, double y, PointMarker marker, double size) {
    Region r;
    r.shape = RegionShape::Point;
    r.cx = x;
    r.cy = y;
    r.marker = marker;
    r.markerSize = size;
    r.updateBounds();
    return r;
}

Region Region::line(double x0, double y0, double x1, double y1, bool arrowStart, bool arrowEnd) {
    Region r;
    r.shape = RegionShape::Line;
    r.points = {{x0, y0}, {x1, y1}};
    r.arrowStart = arrowStart;
    r.arrowEnd = arrowEnd;
    r.updateBounds();
    return r;
}

Region Region::text(double x, double y, std::string text, double angle) {
    Region r;
    r.shape = RegionShape::Text;
    r.name = std::move(text);
    r.cx = x;
    r.cy = y;
    r.angle = angle;
    r.markerSize = 0.0;   // the default font
    r.updateBounds();
    return r;
}

Region Region::vector(double x, double y, double length, double angle, bool arrow) {
    Region r;
    r.shape = RegionShape::Vector;
    r.cx = x;
    r.cy = y;
    r.rx = std::abs(length);
    r.angle = angle;
    r.arrowEnd = arrow;
    r.updateBounds();
    return r;
}

Region Region::pixelRect(std::string name, long long x0, long long x1, long long y0, long long y1) {
    Region r;
    r.name = std::move(name);
    r.xMin = static_cast<double>(std::min(x0, x1)) - 0.5;
    r.xMax = static_cast<double>(std::max(x0, x1)) + 0.5;
    r.yMin = static_cast<double>(std::min(y0, y1)) - 0.5;
    r.yMax = static_cast<double>(std::max(y0, y1)) + 0.5;
    return r;
}

} // namespace fv
