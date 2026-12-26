#pragma once
// Plane geometry shared by frames, layouts and regions.

#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace fv {

/// 2-D affine map: x' = a x + b y + tx,  y' = c x + d y + ty.
/// Used for layer → frame placement (offsets, flips, binning, rotations).
struct Affine2D {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0;
    double tx = 0.0, ty = 0.0;

    static Affine2D translation(double dx, double dy) { return {1.0, 0.0, 0.0, 1.0, dx, dy}; }

    std::pair<double, double> apply(double x, double y) const { return {a * x + b * y + tx, c * x + d * y + ty}; }

    double determinant() const { return a * d - b * c; }
    bool invertible() const { return determinant() != 0.0; }
    /// Inverse map; identity if not invertible.
    Affine2D inverse() const {
        const double det = determinant();
        if (det == 0.0) return {};
        const double ia = d / det, ib = -b / det, ic = -c / det, id = a / det;
        return {ia, ib, ic, id, -(ia * tx + ib * ty), -(ic * tx + id * ty)};
    }
    /// True if axes stay axis-aligned (flips, scales, offsets, 90° steps).
    bool axisAligned() const { return (b == 0.0 && c == 0.0) || (a == 0.0 && d == 0.0); }

    /// The composition p ∘ q: q first, then p.
    friend Affine2D operator*(const Affine2D& p, const Affine2D& q) {
        return {p.a * q.a + p.b * q.c, p.a * q.b + p.b * q.d, p.c * q.a + p.d * q.c, p.c * q.b + p.d * q.d,
                p.a * q.tx + p.b * q.ty + p.tx, p.c * q.tx + p.d * q.ty + p.ty};
    }

    friend bool operator==(const Affine2D&, const Affine2D&) = default;
};

/// Whole pixels [x0, x1] x [y0, y1], 0-based and inclusive.
struct PixelRect {
    long long x0 = 0, x1 = -1, y0 = 0, y1 = -1;

    bool empty() const { return x1 < x0 || y1 < y0; }
    bool contains(long long x, long long y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    long long width() const { return empty() ? 0 : x1 - x0 + 1; }
    long long height() const { return empty() ? 0 : y1 - y0 + 1; }
    PixelRect intersected(const PixelRect& o) const {
        return {std::max(x0, o.x0), std::min(x1, o.x1), std::max(y0, o.y0), std::min(y1, o.y1)};
    }
    friend bool operator==(const PixelRect&, const PixelRect&) = default;
};

/// The order in which an output's pixels were read, in the image's own
/// pixels (y up): the corner holding the first pixel read, and the fast
/// axis, along which successive pixels are read. On a CCD that is the
/// serial register's direction; on a CMOS detector it is along the selected
/// row. Rows (or columns) follow one another along the other, slow, axis.
struct ScanOrder {
    bool fromRight = false;    ///< the first pixel read is in the last column
    bool fromTop = false;      ///< ... in the top row
    bool fastAlongY = false;   ///< the fast axis is y, not x
    friend bool operator==(const ScanOrder&, const ScanOrder&) = default;
};

/// The parts of a CCD output's image, counted from its first pixel read
/// (ScanOrder): the prescans, then the image area; what is left is overscan.
struct CcdSections {
    long long serialPrescan = 0;     ///< pixels before the image, along the fast axis
    long long parallelPrescan = 0;   ///< lines before the image, along the slow axis
    long long columns = 0;           ///< image pixels along the fast axis
    long long rows = 0;              ///< image pixels along the slow axis
    friend bool operator==(const CcdSections&, const CcdSections&) = default;
};

/// Axis-aligned bounding box in (edge) data coordinates.
struct Bounds {
    double xMin = 0.0, xMax = 0.0, yMin = 0.0, yMax = 0.0;
    bool valid = false;

    void include(double x, double y) {
        if (!valid) {
            *this = {x, x, y, y, true};
            return;
        }
        xMin = std::min(xMin, x);
        xMax = std::max(xMax, x);
        yMin = std::min(yMin, y);
        yMax = std::max(yMax, y);
    }
    void include(const Bounds& other) {
        if (!other.valid) return;
        include(other.xMin, other.yMin);
        include(other.xMax, other.yMax);
    }
    bool contains(double x, double y) const { return valid && x >= xMin && x <= xMax && y >= yMin && y <= yMax; }
};

/// Edges of a pixel rectangle (pixel centres at integers).
FV_CORE_EXPORT Bounds pixelEdges(const PixelRect& rect);

/// Pixels whose centres lie in `region` (data coordinates, edges at half
/// integers), clipped to a width x height image; empty if none.
FV_CORE_EXPORT PixelRect regionPixels(const Region& region, std::size_t width, std::size_t height);

/// Bounding box of `box` mapped through `t`.
FV_CORE_EXPORT Bounds mapBounds(const Affine2D& t, const Bounds& box);

/// A region mapped through `t`. An unrotated rectangle stays one: exact for
/// axis-aligned maps, otherwise its bounding box. Other shapes keep their
/// shape: points mapped, sizes and angles exact for turns, flips and even
/// scales (an ellipse under shear is approximate).
FV_CORE_EXPORT Region transformed(Region region, const Affine2D& t);

} // namespace fv
