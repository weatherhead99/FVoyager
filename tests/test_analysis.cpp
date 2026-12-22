// Measurements on frames: pixel values of areas, histograms, line profiles.

#include "testing.h"

#include "fv/core/Analysis.h"
#include "fv/core/Frame.h"
#include "fv/core/Display.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace fv;

namespace {

// w x h float image, value = 10 * y + x (row y = 0 at the bottom).
std::shared_ptr<ImageDocument> grid(dip::uint w, dip::uint h, float offset = 0) {
    dip::Image img({w, h}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (dip::uint y = 0; y < h; ++y)
        for (dip::uint x = 0; x < w; ++x) p[y * w + x] = offset + static_cast<float>(10 * y + x);
    return std::make_shared<ImageDocument>(img);
}

void testFrameValues() {
    Frame f = Frame::single(grid(4, 3));
    FV_CHECK(frameValues(f, 0).size() == 12);
    // Pixels 1..2 x 1..2: 11 12 21 22.
    const auto inside = frameValues(f, 0, Region::pixelRect("a", 1, 2, 1, 2));
    FV_CHECK((inside == std::vector<double>{11, 12, 21, 22}));
    // A rectangle with fractional edges takes pixels by their centres.
    Region r;
    r.xMin = 0.6;
    r.xMax = 1.4;
    r.yMin = -10;
    r.yMax = 0.2;
    FV_CHECK((frameValues(f, 0, r) == std::vector<double>{1}));
    FV_CHECK(frameValues(f, 1).empty());   // no such plane
    f.layers()[0].visible = false;
    FV_CHECK(frameValues(f, 0).empty());
}

void testViewsInside() {
    Frame f = Frame::single(grid(4, 3));
    const std::vector<PlaneView> planes{planeView(*f.layers()[0].document)};
    bool coarse = true;
    // Pixels 1..2 x 1..2: 11 12 21 22.
    std::vector<PlaneView> in = viewsInside(f, planes, Region::pixelRect("a", 1, 2, 1, 2), &coarse);
    FV_CHECK(in.size() == 1 && in[0].valid() && in[0].width == 2 && in[0].height == 2 && !coarse);
    const Levels mm = autoLevels(in, AutoLevelMode::MinMax);
    FV_CHECK(mm.low == 11.0 && mm.high == 22.0);
    // Outside, hidden, or no plane: an invalid view.
    FV_CHECK(!viewsInside(f, planes, Region::pixelRect("b", 10, 12, 10, 12))[0].valid());
    FV_CHECK(!viewsInside(f, {PlaneView{}}, Region::pixelRect("a", 1, 2, 1, 2))[0].valid());
    f.layers()[0].visible = false;
    FV_CHECK(!viewsInside(f, planes, Region::pixelRect("a", 1, 2, 1, 2))[0].valid());
    f.layers()[0].visible = true;

    // A coarser level (here a 2x decimation of an 8 x 6 image): the area
    // is widened to whole cells of it.
    Frame big = Frame::single(grid(8, 6));
    const PlaneView half = decimatedView(planeView(*big.layers()[0].document), 2);   // 4 x 3
    in = viewsInside(big, {half}, Region::pixelRect("c", 3, 4, 2, 2), &coarse);
    FV_CHECK(coarse && in[0].valid() && in[0].width == 2 && in[0].height == 1);   // cells x 1..2, y 1
    const Levels cm = autoLevels(in, AutoLevelMode::MinMax);
    FV_CHECK(cm.low == 22.0 && cm.high == 24.0);   // decimated pixels (2, 2) and (4, 2)
}

void testHistogram() {
    const std::vector<double> v{0, 1, 1, 2, 3, 4, 10, -1};
    ValueHistogram h = valueHistogram(v, 0, 4, 4);
    FV_CHECK(h.edges.size() == 5 && h.edges.front() == 0 && h.edges.back() == 4);
    FV_CHECK((h.counts == std::vector<double>{1, 2, 1, 2}));   // 4 lands in the last bin
    FV_CHECK(h.below == 1 && h.above == 1 && h.total == 8);
    ValueHistogram c = valueHistogram(v, 0, 4, 4, true);
    FV_CHECK((c.counts == std::vector<double>{2, 4, 5, 7}));   // includes the value below
    FV_CHECK(valueHistogram(v, 4, 4, 4).counts.empty());
    FV_CHECK(valueHistogram(v, 0, 4, 0).counts.empty());

    std::vector<double> many;
    for (int i = 0; i < 10000; ++i) many.push_back(i % 100);
    const std::size_t bins = autoBinCount(many, 0, 99);
    FV_CHECK(bins >= 8 && bins <= 4096);
    FV_CHECK(autoBinCount({}, 0, 1) == 64);
    FV_CHECK(autoBinCount({5, 5, 5}, 0, 10) == 64);
}

void testBinning() {
    const std::vector<double> v{0, 1, 1, 2, 2, 2, 3, 5, 9, 10};
    // One bin per integer, centred on it.
    Binning b = chooseBinning(v, 0, 10, {BinRule::Integer});
    FV_CHECK(b.bins == 11 && b.low == -0.5 && b.high == 10.5 && !b.widened);
    ValueHistogram h = valueHistogram(v, b.low, b.high, b.bins);
    FV_CHECK(h.counts[0] == 1 && h.counts[1] == 2 && h.counts[2] == 3 && h.counts[4] == 0 && h.counts[10] == 1);
    FV_CHECK_NEAR(h.edges[3], 2.5, 1e-12);
    b = chooseBinning(v, 0.3, 2.6, {BinRule::Integer});   // nearest integers 0 and 3
    FV_CHECK(b.bins == 4 && b.low == -0.5 && b.high == 3.5);
    // Too many integers: whole multiples.
    b = chooseBinning(v, 0, 1e6, {BinRule::Integer});
    FV_CHECK(b.widened && b.bins <= kMaxHistogramBins && b.low == -0.5);
    FV_CHECK_NEAR((b.high - b.low) / double(b.bins), 11.0, 1e-9);
    // Fixed width: whole bins from the low end.
    b = chooseBinning(v, 0, 10, {BinRule::Width, 0, 3.0});
    FV_CHECK(b.bins == 4 && b.low == 0 && b.high == 12);
    b = chooseBinning(v, 0, 9, {BinRule::Width, 0, 3.0});
    FV_CHECK(b.bins == 3 && b.high == 9);
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Width, 0, 0.0}).bins == 64);
    // Count, Sturges, sqrt.
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Count, 7}).bins == 7);
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Count, 0}).bins == 1);
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Sturges}).bins == 5);      // ceil(log2 10) + 1
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::SquareRoot}).bins == 4);   // ceil(sqrt 10)
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Scott}).bins >= 1);
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Rice}).bins == 5);   // ceil(2 · 10^(1/3))
    // Doane: more bins than Sturges for skewed data, as many for symmetric data.
    const std::vector<double> sym{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    FV_CHECK(chooseBinning(sym, 0, 10, {BinRule::Doane}).bins == chooseBinning(sym, 0, 10, {BinRule::Sturges}).bins);
    FV_CHECK(chooseBinning(v, 0, 10, {BinRule::Doane}).bins > chooseBinning(v, 0, 10, {BinRule::Sturges}).bins);
    FV_CHECK(chooseBinning({5, 5}, 0, 10, {BinRule::Scott}).bins == 64);
    FV_CHECK(chooseBinning(v, 3, 3, {BinRule::Integer}).bins == 0);
    // Names.
    FV_CHECK(binRuleFromName("integer") == BinRule::Integer && binRuleFromName("auto") == BinRule::FreedmanDiaconis);
    FV_CHECK(!binRuleFromName("nope"));
}

// Deterministic samples on every platform (std::*_distribution are not).
struct Samples {
    std::mt19937 gen{12345};
    double uniform() { return (static_cast<double>(gen()) + 0.5) / 4294967296.0; }
    double normal(double sigma) {   // Box–Muller
        return sigma * std::sqrt(-2.0 * std::log(uniform())) * std::cos(2.0 * 3.14159265358979323846 * uniform());
    }
};

void testEntropy() {
    Samples s;
    const double halfLog2PiE = 0.5 * std::log(2.0 * 3.14159265358979323846 * std::exp(1.0));
    std::vector<double> u(20000), g(20000), z(20000), half(20000);
    for (double& v : u) v = s.uniform();
    for (double& v : g) v = s.normal(2.0);
    for (std::size_t i = 0; i < z.size(); ++i) {
        z[i] = std::round(s.normal(10.0));   // integer data: many repeats
        half[i] = 0.5 * z[i];                // the same on a grid of 0.5
    }
    // Nearest-neighbour estimate for continuous data.
    FV_CHECK_NEAR(differentialEntropy(u), 0.0, 0.05);
    FV_CHECK_NEAR(differentialEntropy(g), halfLog2PiE + std::log(2.0), 0.05);
    // Grid estimate for quantised data: ≈ that of the normal it came from.
    FV_CHECK_NEAR(differentialEntropy(z), halfLog2PiE + std::log(10.0), 0.05);
    FV_CHECK_NEAR(differentialEntropy(half), differentialEntropy(z) + std::log(0.5), 1e-9);
    // Repeats off a grid (a block of zeros plus continuous values): k grows.
    std::vector<double> mixed(u);
    for (std::size_t i = 0; i < mixed.size() / 4; ++i) mixed[i] = 0.0;
    FV_CHECK(std::isfinite(differentialEntropy(mixed)));
    FV_CHECK(std::isnan(differentialEntropy({1, 2})) && std::isnan(differentialEntropy({4, 4, 4, 4})));

    // Bins: width e^h/√n, i.e. √n bins for uniform data.
    const Binning bu = chooseBinning(u, 0, 1, {BinRule::Entropy});
    FV_CHECK(bu.bins >= 135 && bu.bins <= 148 && bu.low == 0 && bu.high == 1 && !bu.widened);   // √20000 ≈ 141
    // Gaussian: e^h/√n ≈ 0.058·σ, against Scott's 3.49·σ/n^(1/3) ≈ 0.13·σ.
    const auto [gmin, gmax] = std::minmax_element(g.begin(), g.end());
    const Binning bg = chooseBinning(g, *gmin, *gmax, {BinRule::Entropy});
    FV_CHECK_NEAR((bg.high - bg.low) / double(bg.bins), 2.0 * std::sqrt(2.0 * 3.14159265358979323846 *
                                                                          std::exp(1.0)) / std::sqrt(20000.0), 0.01);
    // Integer data: whole integers per bin, each centred.
    const auto [zmin, zmax] = std::minmax_element(z.begin(), z.end());
    Binning bz = chooseBinning(z, *zmin, *zmax, {BinRule::Entropy});   // e^3.72/√20000 ≈ 0.29: 1 per bin
    FV_CHECK(bz.low == *zmin - 0.5 && bz.high == *zmax + 0.5 && bz.bins == std::size_t(*zmax - *zmin + 1));
    const std::vector<double> few(z.begin(), z.begin() + 400);
    const auto [fmin, fmax] = std::minmax_element(few.begin(), few.end());
    bz = chooseBinning(few, *fmin, *fmax, {BinRule::Entropy});   // e^3.72/√400 ≈ 2.1: 2 per bin
    FV_CHECK(bz.low == *fmin - 0.5 && (bz.high - bz.low) == 2.0 * double(bz.bins) && bz.high >= *fmax + 0.5);
    // M: width e^h/n^(1/M), so M = 3 is wider by n^(1/2 - 1/3); bad M falls back to 2.
    BinChoice m3{BinRule::Entropy};
    m3.entropyM = 3.0;
    const Binning bu3 = chooseBinning(u, 0, 1, m3);   // n^(1/3) ≈ 27 bins
    FV_CHECK(bu3.bins >= 26 && bu3.bins <= 29);
    m3.entropyM = 0.5;
    FV_CHECK(chooseBinning(u, 0, 1, m3).bins == bu.bins);
    m3.entropyM = std::numeric_limits<double>::quiet_NaN();
    FV_CHECK(chooseBinning(u, 0, 1, m3).bins == bu.bins);
    FV_CHECK(chooseBinning({5, 5, 5}, 0, 10, {BinRule::Entropy}).bins == 64);
    FV_CHECK(binRuleFromName("entropy") == BinRule::Entropy && std::string(binRuleName(BinRule::Entropy)) == "entropy");
}

void testLineProfile() {
    Frame f = Frame::single(grid(6, 5));
    // Along row 2 from x = 1 to 4: 21 22 23 24.
    LineProfile p = lineProfile(f, 0, 1, 2, 4, 2);
    FV_CHECK(p.value.size() == 4);
    FV_CHECK((p.value == std::vector<double>{21, 22, 23, 24}));
    FV_CHECK(p.distance.back() == 3.0 && p.count[0] == 1);
    // Vertical, downwards: column 3 from y = 4 to 0.
    p = lineProfile(f, 0, 3, 4, 3, 0);
    FV_CHECK((p.value == std::vector<double>{43, 33, 23, 13, 3}));
    // Width 3 across a horizontal line averages rows 1..3: 10*2 + x.
    p = lineProfile(f, 0, 0, 2, 2, 2, 3.0);
    FV_CHECK((p.value == std::vector<double>{20, 21, 22}) && p.count[0] == 3);
    // Width 4 is rounded down to 3; median of 3 rows is the middle one.
    p = lineProfile(f, 0, 0, 2, 2, 2, 4.0, ProfileReduce::Median);
    FV_CHECK((p.value == std::vector<double>{20, 21, 22}) && p.count[0] == 3);
    // Off the image: NaN with count 0; at the edge, only the pixels inside.
    p = lineProfile(f, 0, 4, 0, 8, 0, 3.0);
    FV_CHECK(p.value.size() == 5 && p.count[0] == 2 && std::isnan(p.value[4]) && p.count[4] == 0);
    FV_CHECK(p.value[0] == 9.0);   // mean of 4 (y = 0) and 14 (y = 1)
    // A point: one sample.
    p = lineProfile(f, 0, 2, 2, 2, 2);
    FV_CHECK(p.value.size() == 1 && p.value[0] == 22);
    // Diagonal: length 5 (3-4-5), 6 samples from (0,0) to (3,4).
    p = lineProfile(f, 0, 0, 0, 3, 4);
    FV_CHECK(p.value.size() == 6 && p.value.front() == 0 && p.value.back() == 43);

    // Across two layers placed side by side.
    Frame two;
    Layer a;
    a.name = "a";
    a.document = grid(2, 1);
    Layer b;
    b.name = "b";
    b.document = grid(2, 1, 100);
    b.toFrame.tx = 2.0;
    two.layers() = {a, b};
    p = lineProfile(two, 0, 0, 0, 3, 0);
    FV_CHECK((p.value == std::vector<double>{0, 1, 100, 101}));
}

} // namespace

int main() {
    test::run("frame values", testFrameValues);
    test::run("views inside", testViewsInside);
    test::run("histogram", testHistogram);
    test::run("binning", testBinning);
    test::run("entropy binning", testEntropy);
    test::run("line profile", testLineProfile);
    return test::report();
}
