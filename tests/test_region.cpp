// Regions in ds9's shapes: names, outlines and bounds, mapping through layer
// transforms, and which shapes can be ROIs or trims.

#include "testing.h"

#include "fv/core/Geometry.h"
#include "fv/core/Region.h"
#include "fv/core/Roi.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/TargetStore.h"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace fv;

namespace {

void testNames() {
    for (RegionShape s : {RegionShape::Rectangle, RegionShape::Circle, RegionShape::Ellipse, RegionShape::Polygon,
                          RegionShape::Point, RegionShape::Line, RegionShape::Text, RegionShape::Vector})
        FV_CHECK(parseRegionShape(regionShapeName(s)) == s);
    FV_CHECK(parseRegionShape("") == RegionShape::Rectangle);
    FV_CHECK(parseRegionShape("Box") == RegionShape::Rectangle);
    FV_CHECK(!parseRegionShape("annulus"));
    for (PointMarker m : {PointMarker::Circle, PointMarker::Box, PointMarker::Diamond, PointMarker::Cross,
                          PointMarker::X, PointMarker::Arrow, PointMarker::BoxCircle})
        FV_CHECK(parsePointMarker(pointMarkerName(m)) == m);
    FV_CHECK(parsePointMarker("box-circle") == PointMarker::BoxCircle);
    FV_CHECK(!parsePointMarker("star"));
}

void testBounds() {
    const Region c = Region::circle(20, 20, 5);
    FV_CHECK_NEAR(c.xMin, 15, 1e-9);
    FV_CHECK_NEAR(c.xMax, 25, 1e-9);
    FV_CHECK_NEAR(c.yMin, 15, 1e-9);
    FV_CHECK_NEAR(c.yMax, 25, 1e-9);

    const Region e = Region::ellipse(0, 0, 6, 2, 90);   // upright: 2 wide, 6 tall
    FV_CHECK_NEAR(e.xMax, 2, 1e-9);
    FV_CHECK_NEAR(e.yMax, 6, 1e-9);

    const Region b = Region::box(10, 10, 8, 4);
    FV_CHECK(b.isAxisRectangle());
    FV_CHECK_NEAR(b.xMin, 6, 1e-12);
    FV_CHECK_NEAR(b.yMax, 12, 1e-12);
    const Region tilted = Region::box(0, 0, 2, 2, 45);
    FV_CHECK(!tilted.isAxisRectangle());
    const auto corners = tilted.outline();
    FV_CHECK(corners.size() == 4);
    double far = 0.0;
    for (const auto& [x, y] : corners) far = std::max(far, std::abs(x) + std::abs(y));
    FV_CHECK_NEAR(far, std::sqrt(2.0), 1e-9);   // a corner on an axis

    const Region v = Region::vector(1, 1, 3, 0);
    FV_CHECK_NEAR(v.xMin, 1, 1e-12);
    FV_CHECK_NEAR(v.xMax, 4, 1e-12);
    FV_CHECK(v.arrowEnd);

    const Region p = Region::polygon({{1, 1}, {9, 1}, {5, 7}});
    FV_CHECK(p.xMin == 1 && p.xMax == 9 && p.yMin == 1 && p.yMax == 7);
    const Region t = Region::text(5, 6, "ghost");
    FV_CHECK(t.name == "ghost" && t.xMin == 5 && t.yMax == 6);
}

void testTransformed() {
    // A quarter turn about the origin: (x, y) -> (-y, x).
    const Affine2D turn{0.0, -1.0, 1.0, 0.0, 0.0, 0.0};

    const Region e = transformed(Region::ellipse(10, 0, 4, 1, 0), turn);
    FV_CHECK_NEAR(e.cx, 0, 1e-12);
    FV_CHECK_NEAR(e.cy, 10, 1e-12);
    FV_CHECK_NEAR(e.angle, 90, 1e-9);
    FV_CHECK_NEAR(e.rx, 4, 1e-12);
    FV_CHECK_NEAR(e.ry, 1, 1e-12);
    FV_CHECK_NEAR(e.yMax, 14, 1e-9);

    const Region v = transformed(Region::vector(0, 0, 2, 0), turn);
    FV_CHECK_NEAR(v.angle, 90, 1e-9);
    FV_CHECK_NEAR(v.rx, 2, 1e-12);

    const Region l = transformed(Region::line(1, 0, 3, 0), turn);
    FV_CHECK(l.points.size() == 2);
    FV_CHECK_NEAR(l.points[1].first, 0, 1e-12);
    FV_CHECK_NEAR(l.points[1].second, 3, 1e-12);

    // A rotated box turns with the map and keeps its sides.
    const Region b = transformed(Region::box(5, 0, 4, 2, 30), turn);
    FV_CHECK_NEAR(b.angle, 120, 1e-9);
    FV_CHECK_NEAR(b.width(), 4, 1e-9);
    FV_CHECK_NEAR(b.height(), 2, 1e-9);
    FV_CHECK_NEAR((b.xMin + b.xMax) / 2.0, 0, 1e-9);
    FV_CHECK_NEAR((b.yMin + b.yMax) / 2.0, 5, 1e-9);

    // Scaling by 2 doubles a circle's radius.
    const Region c = transformed(Region::circle(1, 1, 3), Affine2D{2.0, 0.0, 0.0, 2.0, 0.0, 0.0});
    FV_CHECK_NEAR(c.rx, 6, 1e-12);
    FV_CHECK_NEAR(c.xMax, 8, 1e-9);

    // An unrotated rectangle still maps as before.
    const Region r = transformed(Region::pixelRect("r", 0, 1, 0, 3), turn);
    FV_CHECK(r.isAxisRectangle());
    FV_CHECK_NEAR(r.xMin, -3.5, 1e-12);
    FV_CHECK_NEAR(r.xMax, 0.5, 1e-12);
}

void testContains() {
    const Region c = Region::circle(0, 0, 1);
    FV_CHECK(c.contains(1, 0) && c.contains(0, -1) && !c.contains(1, 0.1));
    const Region e = Region::ellipse(0, 0, 3, 1, 90);   // upright: 1 wide, 3 tall
    FV_CHECK(e.contains(0, 2.9) && !e.contains(1.5, 0) && e.contains(0.9, 0));
    const Region tilted = Region::box(0, 0, 4, 2, 90);   // 2 wide, 4 tall
    FV_CHECK(tilted.contains(0, 1.9) && !tilted.contains(1.9, 0));
    const Region tri = Region::polygon({{0, 0}, {4, 0}, {0, 4}});
    FV_CHECK(tri.contains(1, 1) && !tri.contains(3, 3));
    FV_CHECK(!Region::point(0, 0).contains(0, 0));
    FV_CHECK(!Region::line(0, 0, 1, 0).contains(0.5, 0));
}

void testSnapping() {
    Region c = snappedToPixels(Region::circle(10.2, 9.9, 2.6));
    FV_CHECK(c.cx == 10 && c.cy == 10 && c.rx == 2.5 && c.ry == 2.5);
    FV_CHECK(c.xMin == 7.5 && c.xMax == 12.5);
    c = snappedToPixels(Region::circle(3, 3, 0.1));   // at least half a pixel
    FV_CHECK(c.rx == 0.5);
    const Region e = snappedToPixels(Region::ellipse(4.3, 4.6, 2.2, 0.9, 30));
    FV_CHECK(e.cx == 4.5 && e.cy == 4.5 && e.rx == 2 && e.ry == 1 && e.angle == 30);
}

void testRoiShapes() {
    remote::TargetStore store;
    dip::Image img({20, 20}, 1, dip::DT_SFLOAT);
    auto* v = static_cast<float*>(img.Origin());
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) v[x * img.Stride(0) + y * img.Stride(1)] = static_cast<float>(x + 20 * y);
    store.show({"t", {remote::LayerData{"", img, {}, {}, {}}}, "", false, false});
    // A rotated rectangle and a polygon cannot be ROIs.
    FV_CHECK_THROWS(store.setRoi("t", Region::box(4, 4, 2, 2, 10)), remote::RemoteError);
    FV_CHECK_THROWS(store.setRoi("t", Region::polygon({{1, 1}, {9, 1}, {5, 7}})), remote::RemoteError);
    FV_CHECK(store.setRoi("t", Region::box(4, 4, 2, 2)).isAxisRectangle());
    // A circle: the 21 pixels whose centres are within 2.5 of (10, 10),
    // symmetric about it, so their mean is the centre's value.
    Region c = Region::circle(10, 10, 2.5);
    c.name = "ring";
    const Region stored = store.setRoi("t", c);
    FV_CHECK(stored.shape == RegionShape::Circle && stored.rx == 2.5);
    const RoiStats st = store.roiStats("t", "ring", 0);
    FV_CHECK(st.pixels == 21);
    FV_CHECK_NEAR(st.mean, 10 + 20 * 10, 1e-9);
    // The cut-out is the bounding box.
    const std::vector<remote::LayerData> cut = store.roiData("t", "ring", 0);
    FV_CHECK(cut.size() == 1 && cut[0].image.Size(0) == 5 && cut[0].image.Size(1) == 5);
    FV_CHECK_THROWS(store.setRoi("t", Region::circle(std::nan(""), 1, 1)), remote::RemoteError);
}

} // namespace

int main() {
    fv::test::run("names", testNames);
    fv::test::run("bounds", testBounds);
    fv::test::run("transformed", testTransformed);
    fv::test::run("contains", testContains);
    fv::test::run("snapping", testSnapping);
    fv::test::run("ROI shapes", testRoiShapes);
    return fv::test::report();
}
