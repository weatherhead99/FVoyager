#include "CcdLayout.h"

#include <algorithm>
#include <cctype>
#include <tuple>
#include <utility>

namespace fv::plugins::ccdregions {

std::string cornerName(Corner corner) {
    switch (corner) {
    case Corner::BottomLeft: return "bottom-left";
    case Corner::BottomRight: return "bottom-right";
    case Corner::TopLeft: return "top-left";
    case Corner::TopRight: return "top-right";
    }
    return "bottom-left";
}

Corner shownCorner(Corner own, const fv::Affine2D& toFrame) {
    if (!toFrame.axisAligned() || !toFrame.invertible()) return own;
    // The corner as a direction from the image centre, through the linear part.
    const double sx = own == Corner::BottomLeft || own == Corner::TopLeft ? -1.0 : 1.0;
    const double sy = own == Corner::BottomLeft || own == Corner::BottomRight ? -1.0 : 1.0;
    const bool left = toFrame.a * sx + toFrame.b * sy < 0.0;
    const bool bottom = toFrame.c * sx + toFrame.d * sy < 0.0;
    return bottom ? (left ? Corner::BottomLeft : Corner::BottomRight) : (left ? Corner::TopLeft : Corner::TopRight);
}

Corner ownCorner(Corner shown, const fv::Affine2D& toFrame) {
    for (Corner c : {Corner::BottomLeft, Corner::BottomRight, Corner::TopLeft, Corner::TopRight})
        if (shownCorner(c, toFrame) == shown) return c;
    return shown;
}

std::optional<Corner> parseCorner(std::string_view text) {
    std::string t;
    for (char c : text)
        if (c != ' ' && c != '_' && c != '-') t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (t == "bottomleft" || t == "lowerleft" || t == "bl" || t == "ll") return Corner::BottomLeft;
    if (t == "bottomright" || t == "lowerright" || t == "br" || t == "lr") return Corner::BottomRight;
    if (t == "topleft" || t == "upperleft" || t == "tl" || t == "ul") return Corner::TopLeft;
    if (t == "topright" || t == "upperright" || t == "tr" || t == "ur") return Corner::TopRight;
    return std::nullopt;
}

std::string fitsSection(const Section& s) {
    return "[" + std::to_string(s.x0 + 1) + ":" + std::to_string(s.x1 + 1) + "," + std::to_string(s.y0 + 1) + ":" +
           std::to_string(s.y1 + 1) + "]";
}

const Section* Layout::find(std::string_view name) const {
    for (const Section& s : sections)
        if (s.name == name) return &s;
    return nullptr;
}

namespace {

/// The corner where a corner lands when x and y are swapped.
Corner transposed(Corner c) {
    switch (c) {
    case Corner::BottomRight: return Corner::TopLeft;
    case Corner::TopLeft: return Corner::BottomRight;
    default: return c;
    }
}

/// The layout with the serial register along x; binSerial / binParallel are
/// the binning along x and y of this (possibly transposed) image.
Layout serialAlongX(const Geometry& g, int binSerial, int binParallel, long long width, long long height,
                    Corner corner, char serialAxis, char parallelAxis) {
    Layout out;
    const long long sp = g.serialPrescan / binSerial, pp = g.parallelPrescan / binParallel;
    const long long nc = g.columns / binSerial, nr = g.rows / binParallel;
    if (nc < 1 || nr < 1) {
        out.error = "set the image columns and rows";
        return out;
    }
    if (sp + nc > width) {
        out.error = "serial prescan + columns (" + std::to_string(sp + nc) + ") do not fit the image's " +
                    std::to_string(width) + " pixels along " + serialAxis;
        return out;
    }
    if (pp + nr > height) {
        out.error = "parallel prescan + rows (" + std::to_string(pp + nr) + ") do not fit the image's " +
                    std::to_string(height) + " pixels along " + parallelAxis;
        return out;
    }
    out.serialOverscan = width - sp - nc;
    out.parallelOverscan = height - pp - nr;

    // In readout order (x, y counted from the readout corner), then mirrored.
    const long long imageY0 = pp, imageY1 = pp + nr - 1, imageX0 = sp, imageX1 = sp + nc - 1;
    const auto add = [&](const char* name, long long x0, long long x1, long long y0, long long y1) {
        if (x1 < x0 || y1 < y0) return;
        if (corner == Corner::BottomRight || corner == Corner::TopRight) {
            std::tie(x0, x1) = std::pair(width - 1 - x1, width - 1 - x0);
        }
        if (corner == Corner::TopLeft || corner == Corner::TopRight) {
            std::tie(y0, y1) = std::pair(height - 1 - y1, height - 1 - y0);
        }
        out.sections.push_back({name, x0, x1, y0, y1});
    };
    add("serial prescan", 0, sp - 1, imageY0, imageY1);
    add("image area", imageX0, imageX1, imageY0, imageY1);
    add("serial overscan", imageX1 + 1, width - 1, imageY0, imageY1);
    add("parallel prescan", imageX0, imageX1, 0, pp - 1);
    add("parallel overscan", imageX0, imageX1, imageY1 + 1, height - 1);
    return out;
}

} // namespace

Layout computeLayout(const Geometry& g, long long width, long long height, Corner corner) {
    Layout out;
    if (g.binX < 1 || g.binY < 1) {
        out.error = "binning must be at least 1";
        return out;
    }
    if (g.serialPrescan < 0 || g.parallelPrescan < 0 || g.columns < 0 || g.rows < 0) {
        out.error = "sizes must not be negative";
        return out;
    }
    if (!g.serialAlongY) return serialAlongX(g, g.binX, g.binY, width, height, corner, 'x', 'y');
    // Serial along y: lay out the transposed image, then swap x and y back.
    out = serialAlongX(g, g.binY, g.binX, height, width, transposed(corner), 'y', 'x');
    for (Section& s : out.sections) {
        std::swap(s.x0, s.y0);
        std::swap(s.x1, s.y1);
    }
    return out;
}

std::vector<fv::Region> layoutRegions(const Layout& layout, int layer) {
    // Colours: the data green as header DATASECs are, overscans warm,
    // prescans cool.
    const auto colour = [](std::string_view name) -> fv::Rgba {
        if (name == "image area") return {0, 255, 0, 255};
        if (name == "serial overscan") return {255, 160, 0, 255};
        if (name == "parallel overscan") return {255, 80, 200, 255};
        if (name == "serial prescan") return {0, 200, 255, 255};
        return {120, 140, 255, 255};   // parallel prescan
    };
    std::vector<fv::Region> out;
    const auto make = [&](std::string name, const Section& s, fv::Rgba rgba, bool visible) {
        fv::Region r = fv::Region::pixelRect(std::move(name), s.x0, s.x1, s.y0, s.y1);
        r.source = kSource;
        r.description = fitsSection(s);
        r.style.color = rgba;
        r.visible = visible;
        r.layer = layer;
        out.push_back(std::move(r));
    };
    for (const Section& s : layout.sections) make(s.name, s, colour(s.name), true);
    if (const Section* image = layout.find("image area")) make(kDatasec, *image, colour("image area"), false);
    if (const Section* bias = layout.find("serial overscan")) make(kBiassec, *bias, colour("serial overscan"), false);
    for (fv::Region& r : out)
        if (r.name == kDatasec || r.name == kBiassec) r.style.dashed = true;
    return out;
}

} // namespace fv::plugins::ccdregions
