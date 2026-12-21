// A frame's world coordinates (World.h): the order of sources (set by hand,
// profile, header WCS), linear maps, a flipped layer's header WCS, mosaics
// whose layers' WCS agree or not, and a bad header WCS. Header cases need
// wcslib and are skipped without it.

#include "testing.h"

#include "fv/core/World.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace fv;

namespace {

/// A 2-D linear header: 15 µm pixels in mm, FITS pixel 1 at (crval1, 0),
/// with CDELT1 = cdelt1.
Metadata mmHeader(double crval1, double cdelt1 = 0.015, const char* extra = nullptr) {
    Metadata m;
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::string>>{
             {"NAXIS", "2"},
             {"CTYPE1", "FOCX"},
             {"CTYPE2", "FOCY"},
             {"CUNIT1", "mm"},
             {"CUNIT2", "mm"},
             {"CRPIX1", "1"},
             {"CRPIX2", "1"},
             {"CRVAL1", std::to_string(crval1)},
             {"CRVAL2", "0"},
             {"CDELT1", std::to_string(cdelt1)},
             {"CDELT2", "0.015"}})
        m.append({key, value, ""});
    if (extra) m.append({"WCSNAME", extra, ""});
    return m;
}

WorldLayer layer(const char* name, const Metadata* header, Affine2D toFrame) {
    return {name, header, toFrame, PixelRect{0, 9, 0, 9}};
}

LinearWorld mm(double scale, double offset) {
    LinearWorld w;
    w.scaleX = w.scaleY = scale;
    w.offsetX = offset;
    w.unit = "mm";
    return w;
}

void testOrder() {
    const Metadata h = mmHeader(0.0);
    const std::vector<WorldLayer> layers{layer("CCD1", &h, {})};

    WorldSettings s;
    s.manual = mm(2.0, 1.0);
    s.profile = mm(3.0, 0.0);
    FrameWorld w = resolveWorld(layers, s);
    FV_CHECK(w.source() == WorldSource::Manual && w.description() == "set by hand");
    auto world = w.toWorld(5.0, 2.0);
    FV_CHECK(world && (*world)[0] == 11.0 && (*world)[1] == 4.0);
    const double back[2] = {11.0, 4.0};
    const auto frame = w.toFrame(back);
    FV_CHECK(frame && frame->first == 5.0 && frame->second == 2.0);
    FV_CHECK(w.axisAligned() && w.axes().size() == 2 && w.axes()[0].unit == "mm" && w.axes()[1].name == "y");

    s.manual.reset();
    w = resolveWorld(layers, s);
    FV_CHECK(w.source() == WorldSource::Profile);

    // A broken profile map falls through, with a note.
    s.profile->scaleX = 0.0;
    w = resolveWorld(layers, s);
    FV_CHECK(w.source() == (Wcs::available() ? WorldSource::Header : WorldSource::None));
    FV_CHECK(!w.notes().empty() && w.notes().front().find("profile") != std::string::npos);

    // The profile may switch the header off.
    s.profile.reset();
    s.useHeader = false;
    w = resolveWorld(layers, s);
    FV_CHECK(w.empty() && w.source() == WorldSource::None && !w.toWorld(0.0, 0.0));
    FV_CHECK(std::string(worldSourceName(w.source())) == "none");
}

void testNoHeader() {
    Metadata plain;
    plain.append({"NAXIS", "2", ""});
    const std::vector<WorldLayer> layers{layer("img", &plain, {}), layer("none", nullptr, {})};
    const FrameWorld w = resolveWorld(layers, {});
    FV_CHECK(w.empty() && w.notes().empty());   // nothing to say about plain images
}

void testHeaderFlipped() {
    if (!Wcs::available()) return;
    // A layer drawn mirrored (toFrame x' = 9 - x) whose own WCS runs the
    // other way: frame x 0 is its pixel 9, world 9 * 0.015.
    const Metadata h = mmHeader(0.0, 0.015, "focal plane");
    const std::vector<WorldLayer> layers{layer("CCD1", &h, Affine2D{-1.0, 0.0, 0.0, 1.0, 9.0, 0.0})};
    const FrameWorld w = resolveWorld(layers, {});
    FV_CHECK(w.source() == WorldSource::Header && w.wcs());
    FV_CHECK(w.description() == "header WCS (focal plane)");
    const auto world = w.toWorld(0.0, 3.0);
    FV_CHECK(world.has_value());
    if (world) {
        FV_CHECK_NEAR((*world)[0], 0.135, 1e-12);
        FV_CHECK_NEAR((*world)[1], 0.045, 1e-12);
    }
    const auto map = w.linearMap();
    FV_CHECK(map && w.axisAligned());
    if (map) {
        FV_CHECK_NEAR(map->a, -0.015, 1e-15);
        FV_CHECK_NEAR(map->tx, 0.135, 1e-12);
    }
    const auto axes = w.axes();
    FV_CHECK(axes.size() == 2 && axes[0].name == "FOCX" && axes[0].unit == "mm");
}

void testMosaic() {
    if (!Wcs::available()) return;
    // Two 10-pixel layers side by side; B's WCS continues A's.
    const Metadata a = mmHeader(0.0), b = mmHeader(0.15);
    std::vector<WorldLayer> layers{layer("A", &a, {}), layer("B", &b, Affine2D::translation(10.0, 0.0))};
    FrameWorld w = resolveWorld(layers, {});
    FV_CHECK(w.source() == WorldSource::Header && w.notes().empty());
    FV_CHECK(w.description() == "header WCS, the same in all 2 layers");
    const auto world = w.toWorld(15.0, 0.0);   // B's pixel 5
    FV_CHECK(world && std::abs((*world)[0] - 0.225) < 1e-12);

    // C claims to be 10 pixels further than it is drawn.
    const Metadata c = mmHeader(0.45);
    layers.push_back(layer("C", &c, Affine2D::translation(20.0, 0.0)));
    w = resolveWorld(layers, {});
    FV_CHECK(w.empty() && w.notes().size() == 1);
    if (!w.notes().empty()) {
        FV_CHECK(w.notes().front().find("C's header WCS does not match A's") != std::string::npos);
        FV_CHECK(w.notes().front().find("off by 10") != std::string::npos);
    }

    // A layer without a WCS among ones with: none, and why.
    Metadata plain;
    plain.append({"NAXIS", "2", ""});
    layers.back() = layer("C", &plain, Affine2D::translation(20.0, 0.0));
    w = resolveWorld(layers, {});
    FV_CHECK(w.empty() && w.notes().size() == 1);
    if (!w.notes().empty()) FV_CHECK(w.notes().front().find("only 2 of 3") != std::string::npos);
}

void testBadHeader() {
    if (!Wcs::available()) return;
    Metadata bad = mmHeader(0.0);
    bad.append({"CD1_1", "0", ""});
    bad.append({"CD1_2", "0", ""});
    bad.append({"CD2_1", "0", ""});
    bad.append({"CD2_2", "0", ""});
    const std::vector<WorldLayer> layers{layer("CCD1", &bad, {})};
    FrameWorld w = resolveWorld(layers, {});
    FV_CHECK(w.empty() && w.notes().size() == 1);
    if (!w.notes().empty())
        FV_CHECK(w.notes().front().starts_with("CCD1: ") && w.notes().front().find("singular") != std::string::npos);

    // A profile then takes over, keeping nothing of the header's failure
    // (the header was never tried).
    WorldSettings s;
    s.profile = mm(0.015, 0.0);
    w = resolveWorld(layers, s);
    FV_CHECK(w.source() == WorldSource::Profile && w.notes().empty());
}

void testFormat() {
    FV_CHECK(formatSexagesimal(150.0, true, 2) == "10:00:00.00");
    FV_CHECK(formatSexagesimal(-15.0, true, 2) == "23:00:00.00");          // wrapped to 345 deg
    FV_CHECK(formatSexagesimal(359.99999999, true, 2) == "00:00:00.00");   // rounds over midnight
    FV_CHECK(formatSexagesimal(2.0 + 3.4 / 3600.0, false, 1) == "+02:00:03.4");
    FV_CHECK(formatSexagesimal(-(0.5 + 59.96 / 3600.0), false, 1) == "-00:31:00.0");   // carry into minutes
    FV_CHECK(formatSexagesimal(-89.5, false, 0) == "-89:30:00");

    const std::vector<WorldAxisInfo> sky{{"RA", "deg"}, {"DEC", "deg"}};
    const double radec[2] = {150.0, 2.0};
    FV_CHECK(formatWorld(sky, radec) == "RA 10:00:00.00  Dec +02:00:00.0");
    const std::vector<WorldAxisInfo> gal{{"GLON", "deg"}, {"GLAT", "deg"}};
    const double lb[2] = {12.5, -0.25};
    FV_CHECK(formatWorld(gal, lb) == "GLON 12.500000 deg  GLAT -0.250000 deg");
    const std::vector<WorldAxisInfo> plane{{"FOCX", "mm"}, {"FOCY", "mm"}, {"TIME", "s"}};
    const double xyt[3] = {0.135, 0.045, 4.0};
    FV_CHECK(formatWorld(plane, xyt) == "FOCX 0.135 mm  FOCY 0.045 mm  TIME 4 s");
    const double xy[2] = {1.0, 2.0};
    FV_CHECK(formatWorld({{"x", ""}}, xy) == "x 1  axis2 2");
}

void testOutlines() {
    // Two 10x10 layers side by side, the second flipped left to right;
    // 15 µm pixels with the frame origin at (100 mm, -5 mm).
    std::vector<WorldLayer> layers{layer("A", nullptr, {}), layer("B", nullptr, {-1.0, 0.0, 0.0, 1.0, 19.0, 0.0})};
    layers.push_back({"empty", nullptr, {}, PixelRect{}});
    LinearWorld lw;
    lw.scaleX = lw.scaleY = 0.015;
    lw.offsetX = 100.0;
    lw.offsetY = -5.0;
    lw.unit = "mm";
    const FrameWorld w = FrameWorld::fromLinear(lw, WorldSource::Manual);

    const std::vector<WorldOutline> outlines = worldOutlines(w, layers, 2);
    FV_CHECK(outlines.size() == 3 && outlines[0].name == "A" && outlines[2].points.empty());
    FV_CHECK(outlines[0].points.size() == 8 && outlines[1].points.size() == 8);
    const auto extent = [](const WorldOutline& o) {
        double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
        for (const auto& [x, y] : o.points) {
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = std::max(y1, y);
        }
        return std::array<double, 4>{x0, x1, y0, y1};
    };
    // Pixel edges: A covers frame x -0.5..9.5, B 9.5..19.5.
    const auto a = extent(outlines[0]), b = extent(outlines[1]);
    FV_CHECK_NEAR(a[0], 100.0 - 0.0075, 1e-12);
    FV_CHECK_NEAR(a[1], 100.0 + 9.5 * 0.015, 1e-12);
    FV_CHECK_NEAR(b[0], a[1], 1e-12);
    FV_CHECK_NEAR(b[1], 100.0 + 19.5 * 0.015, 1e-12);
    FV_CHECK_NEAR(a[2], -5.0 - 0.0075, 1e-12);
    FV_CHECK_NEAR(b[3], -5.0 + 9.5 * 0.015, 1e-12);
    // Traced from the layer's own lower-left corner: B's is on the right.
    FV_CHECK_NEAR(outlines[1].points.front().first, b[1], 1e-12);

    // No world coordinates: frame coordinates.
    const auto frame = worldOutlines(FrameWorld{}, layers, 1);
    FV_CHECK(frame[1].points.size() == 4 && frame[1].points.front().first == 19.5 && frame[1].points[1].first == 9.5);
}

} // namespace

int main() {
    test::run("layer outlines", testOutlines);
    test::run("formatting world coordinates", testFormat);
    test::run("order of sources", testOrder);
    test::run("plain images", testNoHeader);
    test::run("header WCS of a flipped layer", testHeaderFlipped);
    test::run("mosaic: agreeing and disagreeing layers", testMosaic);
    test::run("bad header WCS", testBadHeader);
    return test::report();
}
