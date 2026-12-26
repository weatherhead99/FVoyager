// Overscan models: constant, per line and polynomial; skipping CTI trails;
// subtraction.

#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Overscan.h"
#include "fv/core/io/HeaderSections.h"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace fv;

namespace {

constexpr dip::uint W = 40, H = 30;

// Bias per row: 1000 + 2 y. Data (columns 0..29): bias + 500. Serial
// overscan (columns 30..39): bias, plus a CTI trail of +200 in its first two
// columns, next to the data.
ImageDocument serialImage() {
    dip::Image img({W, H}, 1, dip::DT_UINT16);
    auto* p = static_cast<std::uint16_t*>(img.Origin());
    for (dip::uint y = 0; y < H; ++y)
        for (dip::uint x = 0; x < W; ++x) {
            const double bias = 1000.0 + 2.0 * double(y);
            p[y * W + x] = static_cast<std::uint16_t>(x < 30 ? bias + 500 : x < 32 ? bias + 200 : bias);
        }
    return ImageDocument(img);
}

const PixelRect kData{0, 29, 0, 29};
const PixelRect kOverscan{30, 39, 0, 29};

double bias(double y) { return 1000.0 + 2.0 * y; }

void testNames() {
    FV_CHECK(overscanMethodFromName("polynomial") == OverscanMethod::Polynomial);
    FV_CHECK(overscanMethodFromName("row") == OverscanMethod::PerLine);
    FV_CHECK(!overscanMethodFromName("spline"));
    FV_CHECK(overscanStatisticFromName(overscanStatisticName(OverscanStatistic::Mean)) == OverscanStatistic::Mean);
    FV_CHECK(overscanAxisFromName("columns") == OverscanAxis::Columns);
}

void testRegionPixels() {
    // BIASSEC [31:40,1:30] is 0-based columns 30..39.
    const Region r = io::sectionRegion("BIASSEC", *io::parseHeaderSection("[31:40,1:30]"));
    FV_CHECK(regionPixels(r, W, H) == kOverscan);
    // Clipped to the image.
    const Region big = io::sectionRegion("BIASSEC", *io::parseHeaderSection("[31:50,1:99]"));
    FV_CHECK(regionPixels(big, W, H) == kOverscan);
}

void testChebyshev() {
    // A cubic is fitted exactly; T0..T3 of t.
    std::vector<double> t, y;
    for (int i = 0; i <= 20; ++i) {
        const double x = -1.0 + i / 10.0;
        t.push_back(x);
        y.push_back(1.0 + 2.0 * x - 3.0 * x * x + 0.5 * x * x * x);
    }
    const auto c = chebyshevFit(t, y, 3);
    FV_CHECK(c.size() == 4);
    for (std::size_t i = 0; i < t.size(); ++i) FV_CHECK_NEAR(chebyshevValue(c, t[i]), y[i], 1e-10);
    // x^2 = (T0 + T2) / 2: c = {1 - 3/2, 2 + 3/8, -3/2, 1/8}.
    FV_CHECK_NEAR(c[0], -0.5, 1e-10);
    FV_CHECK_NEAR(c[2], -1.5, 1e-10);
    FV_CHECK_NEAR(c[3], 0.125, 1e-10);
    // The degree drops to the number of points.
    FV_CHECK(chebyshevFit({0.5}, {7.0}, 3).size() == 1);
    FV_CHECK(chebyshevFit({}, {}, 3).empty());
}

void testPerLine() {
    const ImageDocument doc = serialImage();
    const PlaneView plane = planeView(doc);
    OverscanOptions o;   // per line, median, auto axis
    // The median ignores the two trail columns even without skipping.
    OverscanModel m = fitOverscan(plane, kOverscan, kData, o);
    FV_CHECK(m.perRow && m.used == kOverscan && m.pixelsUsed == 300);
    FV_CHECK(m.model.size() == H && m.lines.size() == H);
    for (dip::uint y = 0; y < H; ++y) FV_CHECK_NEAR(m.model[y], bias(double(y)), 1e-12);
    // The mean does not: (8 bias + 2 (bias + 200)) / 10 = bias + 40.
    o.statistic = OverscanStatistic::Mean;
    m = fitOverscan(plane, kOverscan, kData, o);
    FV_CHECK_NEAR(m.model[7], bias(7) + 40, 1e-9);
    // Skipping the two columns next to the data removes the trail.
    o.skip = 2;
    m = fitOverscan(plane, kOverscan, kData, o);
    FV_CHECK((m.used == PixelRect{32, 39, 0, 29}) && m.pixelsUsed == 240);
    FV_CHECK_NEAR(m.model[7], bias(7), 1e-9);
    FV_CHECK_NEAR(m.level, bias(14.5), 1e-9);
    // Without DATASEC the image centre is the data side: the same.
    FV_CHECK((fitOverscan(plane, kOverscan, std::nullopt, o).used == PixelRect{32, 39, 0, 29}));
    // A prescan left of the data skips from its right edge.
    FV_CHECK((fitOverscan(plane, {0, 9, 0, 29}, PixelRect{10, 39, 0, 29}, o).used == PixelRect{0, 7, 0, 29}));
    // A part of the rows: the rest take the nearest end's value.
    m = fitOverscan(plane, {32, 39, 10, 19}, kData, o);
    FV_CHECK(m.model.size() == H && m.lines.size() == 10);
    FV_CHECK_NEAR(m.model[0], bias(10), 1e-9);
    FV_CHECK_NEAR(m.model[15], bias(15), 1e-9);
    FV_CHECK_NEAR(m.model[29], bias(19), 1e-9);
    // Skipping everything is an error.
    o.skip = 10;
    FV_CHECK_THROWS(fitOverscan(plane, kOverscan, kData, o), std::invalid_argument);
    FV_CHECK_THROWS(fitOverscan(plane, {50, 60, 0, 29}, kData, OverscanOptions{}), std::invalid_argument);
}

void testConstantAndSubtract() {
    const ImageDocument doc = serialImage();
    const PlaneView plane = planeView(doc);
    OverscanOptions o;
    o.method = OverscanMethod::Constant;
    o.statistic = OverscanStatistic::Mean;
    o.skip = 2;
    OverscanModel m = fitOverscan(plane, kOverscan, kData, o);
    FV_CHECK_NEAR(m.level, bias(14.5), 1e-9);
    FV_CHECK(m.lines.size() == H && m.model.size() == H && m.model[0] == m.level);
    FV_CHECK_NEAR(m.rms, 2.0 * std::sqrt(899.0 / 12.0), 1e-6);   // rows' bias spread about the mean
    // Per line: the data become 500 everywhere; uint16 gives float32.
    o.method = OverscanMethod::PerLine;
    m = fitOverscan(plane, kOverscan, kData, o);
    const dip::Image out = subtractOverscan(plane, m);
    FV_CHECK(out.DataType() == dip::DT_SFLOAT && out.Sizes() == dip::UnsignedArray({W, H}));
    FV_CHECK_NEAR(out.At(0, 0).As<double>(), 500, 1e-4);
    FV_CHECK_NEAR(out.At(29, 29).As<double>(), 500, 1e-4);
    FV_CHECK_NEAR(out.At(35, 12).As<double>(), 0, 1e-4);
}

void testPolynomialAndColumns() {
    // float image, parallel overscan: rows 20..29 above the data; bias
    // varies along x as a quadratic; a CTI trail in the first two overscan
    // rows; one bad column.
    dip::Image img({W, H}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    const auto b = [](double x) { return 900.0 + 0.5 * x + 0.02 * x * x; };
    for (dip::uint y = 0; y < H; ++y)
        for (dip::uint x = 0; x < W; ++x) {
            double v = y < 20 ? b(double(x)) + 300 : y < 22 ? b(double(x)) + 80 : b(double(x));
            if (x == 13 && y >= 20) v += 1000;   // hot column in the overscan
            p[y * W + x] = static_cast<float>(v);
        }
    p[25 * W + 5] = std::numeric_limits<float>::quiet_NaN();   // no data
    const ImageDocument doc(img);
    const PlaneView plane = planeView(doc);
    OverscanOptions o;
    o.method = OverscanMethod::Polynomial;
    o.order = 2;
    o.skip = 2;
    const PixelRect overscan{0, 39, 20, 29};
    OverscanModel m = fitOverscan(plane, overscan, PixelRect{0, 39, 0, 19}, o);
    FV_CHECK(!m.perRow && (m.used == PixelRect{0, 39, 22, 29}) && m.pixelsUsed == 319);
    FV_CHECK(m.coefficients.size() == 3 && m.rejected.size() == W);
    FV_CHECK(m.rejected[13]);
    std::size_t rejected = 0;
    for (bool r : m.rejected) rejected += r;
    FV_CHECK(rejected == 1);
    for (dip::uint x = 0; x < W; ++x) FV_CHECK_NEAR(m.model[x], b(double(x)), 1e-3);
    FV_CHECK(m.rms < 1e-3);
    // Without clipping the hot column pulls the fit.
    o.clipSigma = 0;
    m = fitOverscan(plane, overscan, PixelRect{0, 39, 0, 19}, o);
    FV_CHECK(!m.rejected[13] && std::abs(m.model[13] - b(13)) > 1.0);
    // Per row on a parallel overscan: the axis can be forced.
    o.axis = OverscanAxis::Rows;
    o.method = OverscanMethod::PerLine;
    o.skip = 0;
    m = fitOverscan(plane, overscan, std::nullopt, o);
    FV_CHECK(m.perRow && m.lines.size() == 10);
    // NaN stays NaN; the data become 300 above the model.
    o = {};
    o.axis = OverscanAxis::Columns;
    o.skip = 2;
    m = fitOverscan(plane, overscan, PixelRect{0, 39, 0, 19}, o);
    const dip::Image out = subtractOverscan(plane, m);
    FV_CHECK(std::isnan(out.At(5, 25).As<double>()));
    FV_CHECK_NEAR(out.At(7, 3).As<double>(), 300, 1e-3);
}

} // namespace

int main() {
    fv::test::run("names", testNames);
    fv::test::run("regionPixels", testRegionPixels);
    fv::test::run("chebyshev", testChebyshev);
    fv::test::run("per line, skip", testPerLine);
    fv::test::run("constant, subtract", testConstantAndSubtract);
    fv::test::run("polynomial, columns", testPolynomialAndColumns);
    return fv::test::report();
}
