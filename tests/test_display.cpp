// Image model, metadata parsing, colour maps, stretches, levels, histograms
// and rendering. No files involved.

#include "testing.h"

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Metadata.h"
#include "fv/core/Render.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

using namespace fv;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

template <typename T>
ImageDocument makeDoc(dip::UnsignedArray sizes, dip::DataType type, const std::vector<T>& values) {
    dip::Image img(sizes, 1, type);
    T* p = static_cast<T*>(img.Origin());
    for (std::size_t i = 0; i < values.size(); ++i) p[i] = values[i];
    return ImageDocument(img);
}

std::uint32_t grey(std::uint8_t v) { return toArgb32({v, v, v, 255}); }

void testMetadata() {
    Metadata md;
    md.append({"EXPTIME", "1.5D+02", ""});
    md.append({"GAIN", "+3", ""});
    md.append({"OBJECT", "M31", "target"});
    md.append({"EXPTIME", "999", "duplicate: first wins"});
    FV_CHECK(md.size() == 4);
    FV_CHECK(md.number("EXPTIME") == 150.0);
    FV_CHECK(md.number("GAIN") == 3.0);
    FV_CHECK(!md.number("OBJECT").has_value());
    FV_CHECK(!md.number("MISSING").has_value());
    FV_CHECK(md.value("OBJECT") == std::string("M31"));
    FV_CHECK(md.find("OBJECT")->comment == "target");
}

void testPlanesAndStrides() {
    std::vector<std::uint8_t> v(3 * 2 * 4);
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<std::uint8_t>(i);
    ImageDocument doc = makeDoc<std::uint8_t>({3, 2, 4}, dip::DT_UINT8, v);
    FV_CHECK(doc.planeCount() == 4);
    const PlaneView p2 = planeView(doc, 2);
    FV_CHECK(p2.width == 3 && p2.height == 2);
    FV_CHECK(sampleAt(p2, 1, 1) == 16.0);   // 2*6 + 1*3 + 1

    ImageDocument line = makeDoc<float>({5}, dip::DT_SFLOAT, {1, 2, 3, 4, 5});
    const PlaneView lv = planeView(line);
    FV_CHECK(lv.width == 5 && lv.height == 1);
    FV_CHECK(sampleAt(lv, 4, 0) == 5.0);
}

void testComplexDisplaysModulus() {
    ImageDocument doc = makeDoc<std::complex<float>>({2}, dip::DT_SCOMPLEX, {{3, 4}, {0, -2}});
    FV_CHECK(doc.image().DataType().IsComplex());
    FV_CHECK(!doc.displayImage().DataType().IsComplex());
    const PlaneView view = planeView(doc);
    FV_CHECK_NEAR(*sampleAt(view, 0, 0), 5.0, 1e-6);
    FV_CHECK_NEAR(*sampleAt(view, 1, 0), 2.0, 1e-6);
}

void testVersionBumps() {
    ImageDocument doc = makeDoc<float>({2}, dip::DT_SFLOAT, {1, 2});
    const auto v0 = doc.version();
    doc.setImage(dip::Image({4}, 1, dip::DT_SFLOAT));
    FV_CHECK(doc.version() == v0 + 1);
    FV_CHECK(doc.width() == 4);
}

void testColorMaps() {
    const ColorMap g;
    FV_CHECK(g.name() == "grey");
    FV_CHECK(g.colorAt(0.0) == (Rgba{0, 0, 0, 255}));
    FV_CHECK(g.colorAt(1.0) == (Rgba{255, 255, 255, 255}));
    FV_CHECK(g.colorAt(0.5).r == 128);
    FV_CHECK(g.colorAt(-1.0) == g.colorAt(0.0));
    FV_CHECK(g.colorAt(std::numeric_limits<double>::quiet_NaN()) == g.colorAt(0.0));

    FV_CHECK(ColorMap::preset("no-such-map").name() == "grey");
    const ColorMap viridis = ColorMap::preset("viridis");
    FV_CHECK(viridis.name() == "viridis");
    FV_CHECK(viridis.colorAt(0.0) == (Rgba{0x44, 0x01, 0x54, 255}));
    for (const auto& name : ColorMap::presetNames()) FV_CHECK(ColorMap::preset(name).name() == name);

    ColorMap custom({{1.5, {255, 0, 0, 255}}, {0.0, {0, 0, 255, 255}}, {0.5, {0, 255, 0, 255}}}, "mine");
    FV_CHECK(custom.name() == "mine");
    FV_CHECK(custom.stops().front().position == 0.0);
    FV_CHECK(custom.stops().back().position == 1.0);   // clamped
    FV_CHECK(custom.colorAt(0.5) == (Rgba{0, 255, 0, 255}));
    custom.setStops(custom.stops());
    FV_CHECK(custom.name().empty());   // edited maps are no longer presets

    const auto table = g.lut(256);
    FV_CHECK(table.size() == 256);
    FV_CHECK(table.front() == 0xFF000000u && table.back() == 0xFFFFFFFFu);
    FV_CHECK_THROWS(ColorMap(std::vector<ColorStop>{}), std::invalid_argument);

    // Reversed maps: "<preset>_r", and reversed() on any map.
    const ColorMap greyR = ColorMap::preset("grey_r");
    FV_CHECK(greyR.name() == "grey_r");
    FV_CHECK(greyR.colorAt(0.0) == (Rgba{255, 255, 255, 255}) && greyR.colorAt(1.0) == (Rgba{0, 0, 0, 255}));
    FV_CHECK(g.reversed() == greyR && greyR.reversed().name() == "grey" && greyR.reversed() == g);
    FV_CHECK(ColorMap::preset("viridis_r").colorAt(1.0) == viridis.colorAt(0.0));
    FV_CHECK(ColorMap::isPresetName("magma_r") && ColorMap::isPresetName("magma"));
    FV_CHECK(!ColorMap::isPresetName("magma_r_r") && !ColorMap::isPresetName("_r") && !ColorMap::isPresetName("x_r"));
    FV_CHECK(ColorMap::preset("x_r").name() == "grey");
    const ColorMap customR = custom.reversed();
    FV_CHECK(customR.name().empty() && customR.colorAt(0.0) == custom.colorAt(1.0));
    FV_CHECK(customR.colorAt(0.25) == custom.colorAt(0.75));
    FV_CHECK(customR.reversed() == custom);
}

void testStretches() {
    for (Stretch s : allStretches()) {
        FV_CHECK(applyStretch(s, 0.0) == 0.0);
        FV_CHECK_NEAR(applyStretch(s, 1.0), 1.0, 1e-12);
        FV_CHECK(applyStretch(s, 2.0) == applyStretch(s, 1.0));   // clamped
        double prev = 0.0;
        for (int i = 1; i <= 100; ++i) {
            const double v = applyStretch(s, i / 100.0);
            FV_CHECK(v > prev);
            prev = v;
        }
        FV_CHECK(stretchFromName(stretchName(s)) == s);
    }
    FV_CHECK(!stretchFromName("bogus").has_value());
    FV_CHECK(applyStretch(Stretch::Sqrt, 0.25) == 0.5);
    FV_CHECK(applyStretch(Stretch::Log, 0.1) > 0.6);   // log lifts faint values strongly
}

void testRender() {
    ImageDocument doc = makeDoc<float>({2, 2}, dip::DT_SFLOAT, {0.f, 1.f, 2.f, kNaN});
    const PlaneView view = planeView(doc);
    DisplaySettings s;
    s.levels = {0.0, 2.0};

    std::vector<std::uint32_t> out(4, 0x12345678u);
    renderPlane(view, s, out.data(), 2, /*flipY=*/false);
    FV_CHECK(out[0] == grey(0));
    FV_CHECK(out[1] == grey(127) || out[1] == grey(128));
    FV_CHECK(out[2] == grey(255));
    FV_CHECK(out[3] == 0x00000000u);   // NaN -> transparent

    renderPlane(view, s, out.data(), 2, /*flipY=*/true);
    FV_CHECK(out[0] == grey(255));     // data row 1 is now on top
    FV_CHECK(out[2] == grey(0));

    // Clamping outside the levels, and a padded output stride.
    s.levels = {0.5, 1.5};
    std::vector<std::uint32_t> padded(2 * 5, 0xDEADBEEFu);
    renderPlane(view, s, padded.data(), 5, false);
    FV_CHECK(padded[0] == grey(0) && padded[5] == grey(255));
    FV_CHECK(padded[2] == 0xDEADBEEFu);   // padding untouched

    // Stretch applied: sqrt maps a quarter of the range to the midpoint.
    ImageDocument q = makeDoc<float>({1}, dip::DT_SFLOAT, {0.25f});
    s.levels = {0.0, 1.0};
    s.stretch = Stretch::Sqrt;
    std::uint32_t px = 0;
    renderPlane(planeView(q), s, &px, 1);
    FV_CHECK(px == grey(127) || px == grey(128));

    // Degenerate levels must not divide by zero.
    s.levels = {1.0, 1.0};
    s.stretch = Stretch::Linear;
    renderPlane(view, s, out.data(), 2, false);
    FV_CHECK(out[0] == grey(0) && out[1] == grey(255));
}

void testContrastBias() {
    // The transform itself: the defaults change nothing, contrast squeezes
    // the map about the bias, bad contrasts are ignored.
    for (double v : {0.0, 0.3, 0.5, 1.0})
        FV_CHECK_NEAR(applyContrastBias(v, kDefaultColorContrast, kDefaultColorBias), v, 1e-15);
    FV_CHECK_NEAR(applyContrastBias(0.25, 2.0, 0.5), 0.0, 1e-15);
    FV_CHECK_NEAR(applyContrastBias(0.75, 2.0, 0.5), 1.0, 1e-15);
    FV_CHECK_NEAR(applyContrastBias(0.6, 2.0, 0.5), 0.7, 1e-12);
    FV_CHECK(applyContrastBias(0.1, 2.0, 0.5) == 0.0);   // clipped
    FV_CHECK_NEAR(applyContrastBias(0.5, 1.0, 0.7), 0.3, 1e-12);   // bias up: colours move to higher values
    FV_CHECK_NEAR(applyContrastBias(0.3, 0.0, 0.5), 0.3, 1e-15);
    FV_CHECK_NEAR(applyContrastBias(0.3, -1.0, 0.5), 0.3, 1e-15);

    // Inverse stretches: round trips in [0, 1], increasing beyond it.
    for (Stretch st : allStretches()) {
        for (int i = 0; i <= 100; ++i) {
            const double t = i / 100.0;
            FV_CHECK_NEAR(inverseStretch(st, applyStretch(st, t)), t, 1e-12);
        }
        double prev = inverseStretch(st, -2.0);
        for (int i = -19; i <= 40; ++i) {
            const double v = inverseStretch(st, i / 10.0);
            FV_CHECK(std::isfinite(v) && v > prev);
            prev = v;
        }
    }
    FV_CHECK(inverseStretch(Stretch::Sqrt, -0.5) == -0.25);
    FV_CHECK(inverseStretch(Stretch::Log, -50.0) >= -1.0 / 1000.0);   // its limit, reached in doubles

    // Window/level from contrast/bias.
    const Levels start{0.0, 100.0};
    for (Stretch st : allStretches())
        FV_CHECK(contrastBiasLevels(start, st, kDefaultColorContrast, kDefaultColorBias) == start);
    Levels l = contrastBiasLevels(start, Stretch::Linear, 2.0, 0.5);
    FV_CHECK_NEAR(l.low, 25.0, 1e-9);
    FV_CHECK_NEAR(l.high, 75.0, 1e-9);
    l = contrastBiasLevels(start, Stretch::Linear, 1.0, 0.6);   // bias up: levels up
    FV_CHECK_NEAR(l.low, 10.0, 1e-9);
    FV_CHECK_NEAR(l.high, 110.0, 1e-9);
    l = contrastBiasLevels(start, Stretch::Linear, 0.5, 0.5);   // contrast below 1 widens them
    FV_CHECK_NEAR(l.low, -50.0, 1e-9);
    FV_CHECK_NEAR(l.high, 150.0, 1e-9);
    FV_CHECK(contrastBiasLevels(start, Stretch::Linear, 0.0, 0.5) == start);
    FV_CHECK(contrastBiasLevels({5.0, 5.0}, Stretch::Linear, 2.0, 0.5) == (Levels{5.0, 5.0}));
    for (Stretch st : allStretches()) {
        // The values that reach the map's ends match the contrast/bias ones:
        // with contrast 2 and bias 0.5 they are where the stretch gives 0.25
        // and 0.75 at the start levels.
        l = contrastBiasLevels(start, st, 2.0, 0.5);
        FV_CHECK(l.low < l.high);
        FV_CHECK_NEAR(applyStretch(st, (l.low - start.low) / 100.0), 0.25, 1e-9);
        FV_CHECK_NEAR(applyStretch(st, (l.high - start.low) / 100.0), 0.75, 1e-9);
        // Extreme drags stay finite and ordered.
        for (double c : {0.05, 50.0})
            for (double b : {-1.0, 0.5, 2.0}) {
                l = contrastBiasLevels(start, st, c, b);
                FV_CHECK(std::isfinite(l.low) && std::isfinite(l.high) && l.low < l.high);
            }
    }

    // displayColorAt follows the map, with the transform.
    DisplaySettings d;
    d.colorMap = ColorMap::preset("viridis");
    FV_CHECK(toArgb32(displayColorAt(d, 0.3)) == toArgb32(d.colorMap.colorAt(0.3)));
    d.colorContrast = 2.0;
    FV_CHECK(toArgb32(displayColorAt(d, 0.2)) == toArgb32(d.colorMap.colorAt(0.0)));
    FV_CHECK(toArgb32(displayColorAt(d, 0.6)) == toArgb32(d.colorMap.colorAt(0.7)));
}

void testContrastBiasRender() {
    // A ramp rendered with contrast/bias, and with the levels the
    // window/level drag gives for the same contrast/bias: with a linear
    // stretch the two pictures agree, up to the table's rounding, for the
    // values inside the start levels. Outside them they differ: contrast/
    // bias clips at the start levels first, window/level doesn't.
    std::vector<float> ramp(200);
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<float>(i) * 0.5f - 10.0f;
    ImageDocument doc = makeDoc<float>({200}, dip::DT_SFLOAT, ramp);
    const PlaneView view = planeView(doc);
    for (const char* map : {"grey", "viridis"}) {
        for (const auto& [contrast, bias] : {std::pair{1.7, 0.45}, std::pair{0.6, 0.3}, std::pair{4.0, 0.8}}) {
            DisplaySettings a;
            a.colorMap = ColorMap::preset(map);
            a.levels = {0.0, 80.0};
            a.colorContrast = contrast;
            a.colorBias = bias;
            DisplaySettings b;
            b.colorMap = a.colorMap;
            b.levels = contrastBiasLevels(a.levels, Stretch::Linear, contrast, bias);
            std::vector<std::uint32_t> pa(ramp.size()), pb(ramp.size());
            renderPlane(view, a, pa.data(), ramp.size(), false);
            renderPlane(view, b, pb.data(), ramp.size(), false);
            int worst = 0;
            for (std::size_t i = 20; i <= 180; ++i)   // values 0 to 80
                for (int shift : {0, 8, 16}) {
                    const int ca = static_cast<int>((pa[i] >> shift) & 0xFFu);
                    const int cb = static_cast<int>((pb[i] >> shift) & 0xFFu);
                    worst = std::max(worst, std::abs(ca - cb));
                }
            FV_CHECK(worst <= 2);
        }
    }
    // The defaults render exactly as before.
    DisplaySettings d;
    d.levels = {0.0, 80.0};
    std::vector<std::uint32_t> p(ramp.size());
    renderPlane(view, d, p.data(), ramp.size(), false);
    FV_CHECK(p[20] == grey(0) && p[180] == grey(255));
}

void testStretchedHistogram() {
    // 0..99 plus a NaN; levels [10, 89] leave 10 below and 10 above.
    std::vector<float> values(101);
    for (int i = 0; i < 100; ++i) values[static_cast<std::size_t>(i)] = static_cast<float>(i);
    values[100] = kNaN;
    const ImageDocument doc = makeDoc<float>({101, 1}, dip::DT_SFLOAT, values);
    const PlaneView view = planeView(doc);

    const StretchedHistogram lin = computeStretchedHistogram(view, {10, 89}, Stretch::Linear, 4);
    FV_CHECK(lin.total == 100 && lin.below == 10 && lin.above == 10);
    FV_CHECK_NEAR(lin.belowFraction(), 0.1, 1e-12);
    std::uint64_t inside = 0;
    for (auto c : lin.counts) inside += c;
    FV_CHECK(inside == 80);
    FV_CHECK(lin.counts[0] == 20 && lin.counts[3] == 20);   // uniform data stays uniform

    // Log pushes faint pixels up the colour map: the bottom bin empties out.
    const StretchedHistogram log = computeStretchedHistogram(view, {10, 89}, Stretch::Log, 4);
    FV_CHECK(log.counts[0] < lin.counts[0]);
    FV_CHECK(log.counts[3] > lin.counts[3]);

    // Degenerate input gives an empty histogram, not a crash.
    FV_CHECK(computeStretchedHistogram(view, {5, 5}, Stretch::Linear, 4).total == 0);
    FV_CHECK(computeStretchedHistogram(view, {0, 1}, Stretch::Linear, 0).counts.empty());

    // Sampling: a 2000 x 2000 plane with a 10k sample budget visits ~10k pixels.
    const ImageDocument big(dip::Image({2000, 2000}, 1, dip::DT_UINT16));
    const StretchedHistogram sampled = computeStretchedHistogram(planeView(big), {0, 1}, Stretch::Linear, 8, 10'000);
    FV_CHECK(sampled.total >= 10'000 / 4 && sampled.total <= 10'000);
    // maxSamples = 0: every pixel.
    FV_CHECK(computeStretchedHistogram(planeView(big), {0, 1}, Stretch::Linear, 8, 0).total == 2000u * 2000u);
}

void testLevelsAndHistogram() {
    std::vector<std::uint16_t> ramp(1000);
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<std::uint16_t>(i);
    ImageDocument doc = makeDoc<std::uint16_t>({1000}, dip::DT_UINT16, ramp);
    const PlaneView view = planeView(doc);

    const Levels mm = autoLevels(view, AutoLevelMode::MinMax);
    FV_CHECK(mm.low == 0.0 && mm.high == 999.0);
    const Levels pc = autoLevels(view, AutoLevelMode::Percentile);
    FV_CHECK_NEAR(pc.low, 5.0, 1.0);
    FV_CHECK_NEAR(pc.high, 994.0, 1.0);

    const Histogram h = computeHistogram(view, 0.0, 999.0, 10);
    std::uint64_t total = 0;
    for (auto c : h.counts) total += c;
    FV_CHECK(total == 1000);
    FV_CHECK(h.counts.back() == 100);   // includes the value equal to `high`
    FV_CHECK_NEAR(h.binWidth(), 99.9, 1e-9);

    // Large image: percentile sampling path (more than 1M pixels).
    std::vector<float> big(2000 * 1000);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<float>(i % 2000);
    ImageDocument bigDoc = makeDoc<float>({2000, 1000}, dip::DT_SFLOAT, big);
    const Levels bp = autoLevels(planeView(bigDoc), AutoLevelMode::Percentile);
    FV_CHECK_NEAR(bp.low, 10.0, 4.0);
    FV_CHECK_NEAR(bp.high, 1990.0, 4.0);

    // Constant and empty planes still give low < high.
    ImageDocument flat = makeDoc<float>({3}, dip::DT_SFLOAT, {7.f, 7.f, 7.f});
    const Levels fl = autoLevels(planeView(flat), AutoLevelMode::Percentile);
    FV_CHECK(fl.low == 7.0 && fl.high > fl.low);
    ImageDocument empty = makeDoc<float>({2}, dip::DT_SFLOAT, {kNaN, kNaN});
    FV_CHECK(planeStats(planeView(empty)).validCount == 0);
    const Levels el = autoLevels(planeView(empty), AutoLevelMode::MinMax);
    FV_CHECK(el.high > el.low);
}

/// Gaussian noise (mean, sigma) on w x h pixels, with a fraction of hot
/// pixels at `hot`; deterministic.
std::vector<float> noisyImage(std::size_t w, std::size_t h, double mean, double sigma, double hotFraction,
                              float hot) {
    std::uint64_t state = 12345;
    auto uniform = [&state] {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (static_cast<double>(state >> 11) + 0.5) / 9007199254740992.0;   // (0, 1)
    };
    std::vector<float> values(w * h);
    for (float& v : values) {
        const double u1 = uniform(), u2 = uniform();
        const double z = std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
        v = static_cast<float>(mean + sigma * z);
        if (uniform() < hotFraction) v = hot;
    }
    return values;
}

void testAutoLevelMethods() {
    // Names round-trip.
    for (AutoLevelMode m : allAutoLevelModes()) FV_CHECK(autoLevelModeFromName(autoLevelModeName(m)) == m);
    FV_CHECK(autoLevelModeFromName("sigma") == AutoLevelMode::SigmaClip);
    FV_CHECK(!autoLevelModeFromName("nope"));

    // A ramp 0..999: chosen percentiles; ZScale's line has slope 1 per rank.
    std::vector<std::uint16_t> ramp(1000);
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<std::uint16_t>(i);
    const ImageDocument rampDoc = makeDoc<std::uint16_t>({1000}, dip::DT_UINT16, ramp);
    const PlaneView rv = planeView(rampDoc);
    AutoLevels pc;
    pc.lowPercent = 10;
    pc.highPercent = 90;
    const Levels p10 = autoLevels(rv, pc);
    FV_CHECK_NEAR(p10.low, 100.0, 1.0);
    FV_CHECK_NEAR(p10.high, 899.0, 1.0);
    AutoLevels zs;
    zs.mode = AutoLevelMode::ZScale;
    const Levels z25 = autoLevels(rv, zs);   // contrast 0.25 spreads past the data: clamped to it
    FV_CHECK(z25.low == 0.0 && z25.high == 999.0);
    zs.contrast = 1.0;   // median 499.5 ∓ 499 and + 500 ranks
    const Levels z1 = autoLevels(rv, zs);
    FV_CHECK_NEAR(z1.low, 0.5, 1e-6);
    FV_CHECK_NEAR(z1.high, 999.0, 1e-6);
    zs.contrast = 2.0;
    const Levels z2 = autoLevels(rv, zs);
    FV_CHECK_NEAR(z2.low, 499.5 - 499.0 / 2.0, 1e-6);
    FV_CHECK_NEAR(z2.high, 499.5 + 500.0 / 2.0, 1e-6);

    // Noise about 1000 (σ 10) with 2 % hot pixels at 60000: the 99.5th
    // percentile lands on them, ZScale and σ-clipping ignore them.
    const ImageDocument noisy =
        makeDoc<float>({200, 200}, dip::DT_SFLOAT, noisyImage(200, 200, 1000.0, 10.0, 0.02, 60000.f));
    const PlaneView nv = planeView(noisy);
    FV_CHECK(autoLevels(nv, AutoLevelMode::Percentile).high == 60000.0);
    zs.contrast = 0.25;
    const Levels nz = autoLevels(nv, zs);
    FV_CHECK(nz.low > 900.0 && nz.low < 1000.0);
    FV_CHECK(nz.high > 1000.0 && nz.high < 1100.0);
    AutoLevels sc;
    sc.mode = AutoLevelMode::SigmaClip;
    const Levels ns = autoLevels(nv, sc);
    FV_CHECK_NEAR(ns.low, 970.0, 3.0);
    FV_CHECK_NEAR(ns.high, 1030.0, 3.0);
    sc.sigma = 1.0;
    const Levels ns1 = autoLevels(nv, sc);
    FV_CHECK_NEAR(ns1.low, 990.0, 2.0);
    FV_CHECK_NEAR(ns1.high, 1010.0, 2.0);

    // A flat field of 500 with hot pixels: both see a constant image.
    const ImageDocument flatHot =
        makeDoc<float>({200, 200}, dip::DT_SFLOAT, noisyImage(200, 200, 500.0, 0.0, 0.01, 30000.f));
    const Levels fz = autoLevels(planeView(flatHot), zs);
    FV_CHECK(fz.low == 500.0 && fz.high > fz.low && fz.high < 600.0);
    const Levels fs = autoLevels(planeView(flatHot), AutoLevelMode::SigmaClip);
    FV_CHECK(fs.low == 500.0 && fs.high > fs.low && fs.high < 600.0);

    // Several planes: the budget is shared; empty input gives low < high.
    const Levels both = autoLevels(std::vector<PlaneView>{nv, rv}, sc);
    FV_CHECK(both.high > both.low);
    const ImageDocument empty = makeDoc<float>({2}, dip::DT_SFLOAT, {kNaN, kNaN});
    for (AutoLevelMode m : allAutoLevelModes()) {
        AutoLevels e;
        e.mode = m;
        const Levels el = autoLevels(planeView(empty), e);
        FV_CHECK(el.high > el.low);
    }
    // A single valid pixel.
    const ImageDocument one = makeDoc<float>({3}, dip::DT_SFLOAT, {kNaN, 4.f, kNaN});
    const Levels oz = autoLevels(planeView(one), zs);
    FV_CHECK(oz.low == 4.0 && oz.high > 4.0);
}

} // namespace

int main() {
    test::run("metadata", testMetadata);
    test::run("planes and strides", testPlanesAndStrides);
    test::run("complex -> modulus", testComplexDisplaysModulus);
    test::run("version bumps", testVersionBumps);
    test::run("colour maps", testColorMaps);
    test::run("stretches", testStretches);
    test::run("render", testRender);
    test::run("contrast and bias", testContrastBias);
    test::run("contrast/bias rendering", testContrastBiasRender);
    test::run("levels and histogram", testLevelsAndHistogram);
    test::run("stretched histogram", testStretchedHistogram);
    test::run("auto level methods", testAutoLevelMethods);
    return test::report();
}
