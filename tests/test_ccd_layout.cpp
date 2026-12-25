// CCD Regions plugin: the readout layout (prescan, image area, overscans)
// of an amplifier image from its geometry, readout corner and binning.

#include "testing.h"

#include "CcdLayout.h"

#include <string>

using namespace fv::plugins::ccdregions;

namespace {

Section sec(const char* name, long long x0, long long x1, long long y0, long long y1) { return {name, x0, x1, y0, y1}; }

// A 2098 x 4100 amplifier: 50 prescan columns and a 2000 x 4000 image, so
// 48 overscan columns and 100 overscan rows (96 with 4 parallel prescan rows).

void testBottomLeft() {
    const Layout l = computeLayout({50, 0, 2000, 4000, 1, 1}, 2098, 4100, Corner::BottomLeft);
    FV_CHECK(l.error.empty());
    FV_CHECK(l.serialOverscan == 48 && l.parallelOverscan == 100);
    FV_CHECK(l.sections.size() == 4);   // no parallel prescan
    FV_CHECK(*l.find("serial prescan") == sec("serial prescan", 0, 49, 0, 3999));
    FV_CHECK(*l.find("image area") == sec("image area", 50, 2049, 0, 3999));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 2050, 2097, 0, 3999));
    FV_CHECK(*l.find("parallel overscan") == sec("parallel overscan", 50, 2049, 4000, 4099));
    FV_CHECK(l.find("parallel prescan") == nullptr);
}

void testFits() {
    const Layout l = computeLayout({50, 4, 2000, 4000, 1, 1}, 2098, 4100, Corner::BottomLeft);
    FV_CHECK(l.error.empty());
    FV_CHECK(l.serialOverscan == 48 && l.parallelOverscan == 96);
    FV_CHECK(*l.find("image area") == sec("image area", 50, 2049, 4, 4003));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 2050, 2097, 4, 4003));
    FV_CHECK(*l.find("parallel prescan") == sec("parallel prescan", 50, 2049, 0, 3));
    FV_CHECK(*l.find("parallel overscan") == sec("parallel overscan", 50, 2049, 4004, 4099));
    FV_CHECK(fitsSection(*l.find("image area")) == "[51:2050,5:4004]");
    FV_CHECK(fitsSection(*l.find("serial overscan")) == "[2051:2098,5:4004]");
}

void testCorners() {
    const Geometry g{50, 4, 2000, 4000, 1, 1};
    // Right: x mirrored, so the prescan is at the right edge.
    Layout l = computeLayout(g, 2098, 4100, Corner::BottomRight);
    FV_CHECK(*l.find("serial prescan") == sec("serial prescan", 2048, 2097, 4, 4003));
    FV_CHECK(*l.find("image area") == sec("image area", 48, 2047, 4, 4003));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 0, 47, 4, 4003));
    // Top: y mirrored, so the parallel overscan is at the bottom.
    l = computeLayout(g, 2098, 4100, Corner::TopLeft);
    FV_CHECK(*l.find("image area") == sec("image area", 50, 2049, 96, 4095));
    FV_CHECK(*l.find("parallel prescan") == sec("parallel prescan", 50, 2049, 4096, 4099));
    FV_CHECK(*l.find("parallel overscan") == sec("parallel overscan", 50, 2049, 0, 95));
    l = computeLayout(g, 2098, 4100, Corner::TopRight);
    FV_CHECK(*l.find("image area") == sec("image area", 48, 2047, 96, 4095));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 0, 47, 96, 4095));
}

void testBinning() {
    // 2 x 2 binning: prescan 25, image 1000 x 2000 binned pixels.
    const Layout l = computeLayout({50, 4, 2000, 4000, 2, 2}, 1049, 2050, Corner::BottomLeft);
    FV_CHECK(l.error.empty());
    FV_CHECK(l.serialOverscan == 24 && l.parallelOverscan == 48);
    FV_CHECK(*l.find("image area") == sec("image area", 25, 1024, 2, 2001));
    // Odd counts round down.
    const Layout odd = computeLayout({51, 0, 2001, 4000, 2, 1}, 1049, 4000, Corner::BottomLeft);
    FV_CHECK(*odd.find("image area") == sec("image area", 25, 1024, 0, 3999));
    FV_CHECK(odd.parallelOverscan == 0 && odd.find("parallel overscan") == nullptr);
}

void testSerialAlongY() {
    // The 2098 x 4100 amplifier stored transposed: 4100 x 2098, the serial
    // register along y.
    Geometry g{50, 4, 2000, 4000, 1, 1};
    g.serialAlongY = true;
    Layout l = computeLayout(g, 4100, 2098, Corner::BottomLeft);
    FV_CHECK(l.error.empty());
    FV_CHECK(l.serialOverscan == 48 && l.parallelOverscan == 96);
    FV_CHECK(*l.find("serial prescan") == sec("serial prescan", 4, 4003, 0, 49));
    FV_CHECK(*l.find("image area") == sec("image area", 4, 4003, 50, 2049));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 4, 4003, 2050, 2097));
    FV_CHECK(*l.find("parallel prescan") == sec("parallel prescan", 0, 3, 50, 2049));
    FV_CHECK(*l.find("parallel overscan") == sec("parallel overscan", 4004, 4099, 50, 2049));
    // Corners stay corners of the image as shown: bottom right puts the
    // parallel prescan at the right edge and the serial prescan at the bottom.
    l = computeLayout(g, 4100, 2098, Corner::BottomRight);
    FV_CHECK(*l.find("serial prescan") == sec("serial prescan", 96, 4095, 0, 49));
    FV_CHECK(*l.find("parallel prescan") == sec("parallel prescan", 4096, 4099, 50, 2049));
    l = computeLayout(g, 4100, 2098, Corner::TopLeft);
    FV_CHECK(*l.find("serial prescan") == sec("serial prescan", 4, 4003, 2048, 2097));
    FV_CHECK(*l.find("serial overscan") == sec("serial overscan", 4, 4003, 0, 47));
    // Binning stays with the image axes: x 4, y 2 bins the serial (y) counts by 2.
    g.binX = 4;
    g.binY = 2;
    l = computeLayout(g, 1025, 1049, Corner::BottomLeft);
    FV_CHECK(l.error.empty());
    FV_CHECK(*l.find("image area") == sec("image area", 1, 1000, 25, 1024));
    // Not fitting names the axis.
    g = {50, 0, 2000, 4000, 1, 1};
    g.serialAlongY = true;
    l = computeLayout(g, 4100, 2000, Corner::BottomLeft);
    FV_CHECK(l.error.find("along y") != std::string::npos);
}

void testErrors() {
    FV_CHECK(!computeLayout({50, 0, 2000, 4000, 1, 1}, 2000, 4100, Corner::BottomLeft).error.empty());   // too wide
    FV_CHECK(!computeLayout({0, 10, 2000, 4095, 1, 1}, 2048, 4100, Corner::BottomLeft).error.empty());  // too tall
    FV_CHECK(!computeLayout({0, 0, 0, 0, 1, 1}, 2048, 4100, Corner::BottomLeft).error.empty());         // unset
    FV_CHECK(!computeLayout({0, 0, 10, 10, 0, 1}, 2048, 4100, Corner::BottomLeft).error.empty());       // binning 0
    FV_CHECK(!computeLayout({-1, 0, 10, 10, 1, 1}, 2048, 4100, Corner::BottomLeft).error.empty());
    // Exactly filling the image: no overscan regions, no error.
    const Layout full = computeLayout({0, 0, 2048, 4100, 1, 1}, 2048, 4100, Corner::BottomLeft);
    FV_CHECK(full.error.empty() && full.sections.size() == 1);
}

void testRegions() {
    const Layout l = computeLayout({50, 4, 2000, 4000, 1, 1}, 2098, 4100, Corner::BottomLeft);
    const std::vector<fv::Region> regions = layoutRegions(l, 3);
    FV_CHECK(regions.size() == 5);   // one per section, nothing twice
    const auto find = [&](const std::string& name) -> const fv::Region* {
        for (const fv::Region& r : regions)
            if (r.name == name) return &r;
        return nullptr;
    };
    const fv::Region* image = find("image area");
    FV_CHECK(image && image->layer == 3 && image->source == "ccd" && image->visible);
    // Those an instrument profile gives say so.
    for (const fv::Region& r : layoutRegions(l, 3, true)) FV_CHECK(r.source == "profile");
    // Pixel edges: x 50..2049 -> [49.5, 2049.5].
    FV_CHECK(image && image->xMin == 49.5 && image->xMax == 2049.5 && image->yMin == 3.5 && image->yMax == 4003.5);
    FV_CHECK(image && image->description == "[51:2050,5:4004]");
    const fv::Region* overscan = find("serial overscan");
    FV_CHECK(overscan && overscan->visible && overscan->description == "[2051:2098,5:4004]" &&
             overscan->xMin == image->xMax);
    // No serial overscan: no region for it.
    const Layout none = computeLayout({0, 0, 2098, 4100, 1, 1}, 2098, 4100, Corner::BottomLeft);
    FV_CHECK(layoutRegions(none, -1).size() == 1);   // the image area
}

void testCornerNames() {
    for (Corner c : {Corner::BottomLeft, Corner::BottomRight, Corner::TopLeft, Corner::TopRight})
        FV_CHECK(parseCorner(cornerName(c)) == c);
    FV_CHECK(parseCorner("Lower Right") == Corner::BottomRight);
    FV_CHECK(parseCorner("tl") == Corner::TopLeft);
    FV_CHECK(!parseCorner("middle"));
}

void testShownCorners() {
    const fv::Affine2D identity;
    const fv::Affine2D flipX{-1, 0, 0, 1, 1093, 0};
    const fv::Affine2D flipY{1, 0, 0, -1, 0, 8247};
    const fv::Affine2D left{0, -1, 1, 0, 0, 0};   // quarter turn anticlockwise
    for (Corner c : {Corner::BottomLeft, Corner::BottomRight, Corner::TopLeft, Corner::TopRight}) {
        FV_CHECK(shownCorner(c, identity) == c);
        for (const fv::Affine2D& m : {identity, flipX, flipY, left})
            FV_CHECK(ownCorner(shownCorner(c, m), m) == c);
    }
    FV_CHECK(shownCorner(Corner::BottomLeft, flipX) == Corner::BottomRight);
    FV_CHECK(shownCorner(Corner::BottomLeft, flipY) == Corner::TopLeft);
    FV_CHECK(shownCorner(Corner::BottomLeft, flipX * flipY) == Corner::TopRight);
    // (x, y) -> (-y, x): the bottom-left corner turns to the bottom right.
    FV_CHECK(shownCorner(Corner::BottomLeft, left) == Corner::BottomRight);
    FV_CHECK(shownCorner(Corner::BottomRight, left) == Corner::TopRight);
}

} // namespace

int main() {
    fv::test::run("bottom-left", testBottomLeft);
    fv::test::run("all sections and FITS strings", testFits);
    fv::test::run("readout corners", testCorners);
    fv::test::run("binning", testBinning);
    fv::test::run("serial register along y", testSerialAlongY);
    fv::test::run("sizes that do not fit", testErrors);
    fv::test::run("regions", testRegions);
    fv::test::run("corner names", testCornerNames);
    fv::test::run("corners as shown", testShownCorners);
    return fv::test::report();
}
