// Fourier transforms: frames resampled onto their pixel grid, 1-D and 2-D FFTs.

#include "testing.h"

#include "fv/core/Fourier.h"
#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <numbers>
#include <random>
#include <stdexcept>
#include <vector>

using namespace fv;

namespace {

// w x h float image, value = 10 * y + x + offset.
std::shared_ptr<ImageDocument> grid(dip::uint w, dip::uint h, float offset = 0) {
    dip::Image img({w, h}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (dip::uint y = 0; y < h; ++y)
        for (dip::uint x = 0; x < w; ++x) p[y * w + x] = offset + static_cast<float>(10 * y + x);
    return std::make_shared<ImageDocument>(img);
}

double px(const FrameRaster& r, dip::uint x, dip::uint y) { return r.image.At(x, y).As<double>(); }

void testRaster() {
    // One layer: the image itself.
    Frame f = Frame::single(grid(4, 3));
    FrameRaster r = frameRaster(f, 0);
    FV_CHECK(r.image.Sizes() == dip::UnsignedArray({4, 3}) && r.x0 == 0 && r.y0 == 0 && r.valid == 12);
    FV_CHECK(px(r, 3, 2) == 23);
    // An ROI: pixels 1..2 x 1..2.
    r = frameRaster(f, 0, Region::pixelRect("a", 1, 2, 1, 2));
    FV_CHECK(r.image.Sizes() == dip::UnsignedArray({2, 2}) && r.x0 == 1 && r.y0 == 1);
    FV_CHECK(px(r, 0, 0) == 11 && px(r, 1, 1) == 22);

    // Two layers with a one-pixel gap; the second flipped in x.
    Frame m;
    Layer a;
    a.document = grid(2, 2);
    Layer b;
    b.document = grid(2, 2, 100);
    b.toFrame = {-1, 0, 0, 1, 4, 0};   // x -> 4 - x: pixels 0, 1 at 4, 3
    m.layers() = {a, b};
    r = frameRaster(m, 0);
    FV_CHECK(r.image.Sizes() == dip::UnsignedArray({5, 2}) && r.valid == 8);
    FV_CHECK(px(r, 0, 0) == 0 && px(r, 1, 1) == 11);
    FV_CHECK(std::isnan(px(r, 2, 0)));                  // the gap
    FV_CHECK(px(r, 4, 0) == 100 && px(r, 3, 1) == 111);   // flipped

    // A rotated layer goes through hitTest: same values as rotating by hand.
    Frame rot;
    Layer c;
    c.document = grid(3, 2);
    c.toFrame = {0, -1, 1, 0, 0, 0};   // 90°: (x, y) -> (-y, x)
    rot.layers() = {c};
    r = frameRaster(rot, 0);
    FV_CHECK(r.image.Sizes() == dip::UnsignedArray({2, 3}) && r.valid == 6);
    FV_CHECK(px(r, 0, 2) == 12);   // frame (-1, 2) <- layer (2, 1)
}

void testFft1D() {
    // cos(2π·3x/16): peaks of n/2 at ±3/16 cycles per sample, nothing at 0.
    const std::size_t n = 16;
    std::vector<double> s(n);
    for (std::size_t i = 0; i < n; ++i) s[i] = 5.0 + std::cos(2 * std::numbers::pi * 3 * double(i) / double(n));
    Spectrum1D f = fft1D(s, 1.0);
    FV_CHECK(f.frequency.size() == n);
    FV_CHECK_NEAR(f.frequency[8], 0.0, 1e-15);
    FV_CHECK_NEAR(f.frequency[11], 3.0 / 16, 1e-15);
    FV_CHECK_NEAR(std::hypot(f.real[11], f.imag[11]), 8.0, 1e-9);
    FV_CHECK_NEAR(std::hypot(f.real[5], f.imag[5]), 8.0, 1e-9);
    FV_CHECK_NEAR(std::hypot(f.real[8], f.imag[8]), 0.0, 1e-9);   // mean removed
    FV_CHECK_NEAR(std::hypot(f.real[9], f.imag[9]), 0.0, 1e-9);
    // Without removing the mean: DC = sum.
    f = fft1D(s, 1.0, {false, FftWindow::None});
    FV_CHECK_NEAR(f.real[8], 80.0, 1e-9);
    // Spacing scales the frequencies; NaN is filled with the mean.
    s[2] = std::nan("");
    f = fft1D(s, 0.5);
    FV_CHECK_NEAR(f.frequency[11], 3.0 / 8, 1e-15);
    FV_CHECK(std::isfinite(f.real[11]));
    // A window keeps the peak where it is but lowers it.
    s[2] = 5.0 + std::cos(2 * std::numbers::pi * 3 * 2 / 16.0);
    f = fft1D(s, 1.0, {true, FftWindow::Hann});
    FV_CHECK(std::hypot(f.real[11], f.imag[11]) < 8.0 && std::hypot(f.real[11], f.imag[11]) > 2.0);
    FV_CHECK(fft1D({}, 1.0).frequency.empty());
    FV_CHECK(fft1D({std::nan("")}, 1.0).frequency.empty());
    FV_CHECK(fftFrequencies(5)[2] == 0.0 && fftFrequencies(5)[0] == -0.4);
}

// Every frequency against the definition (origin at the middle sample), for
// odd and even sizes along each axis.
void testDefinition() {
    for (const auto& [w, h] : {std::pair{9L, 1L}, {8L, 1L}, {7L, 6L}, {6L, 7L}, {5L, 9L}, {8L, 4L}}) {
        dip::Image img({dip::uint(w), dip::uint(h)}, 1, dip::DT_DFLOAT);
        auto* p = static_cast<double*>(img.Origin());
        for (long i = 0; i < w * h; ++i) p[i] = double((i * i * 7 + 3 * i) % 11);
        const dip::Image ft = fft2D(img, {false, FftWindow::None});
        const Spectrum1D row = fft1D({p, p + w}, 1.0, {false, FftWindow::None});
        for (long v = 0; v < h; ++v)
            for (long u = 0; u < w; ++u) {
                const auto sum = [&, w = w](long rows, double fy) {
                    std::complex<double> s = 0;
                    for (long y = 0; y < rows; ++y)
                        for (long x = 0; x < w; ++x)
                            s += p[y * w + x] * std::polar(1.0, -2 * std::numbers::pi *
                                                                    (double((u - w / 2) * (x - w / 2)) / double(w) + fy * double(y - rows / 2)));
                    return s;
                };
                const std::complex<double> want = sum(h, double(v - h / 2) / double(h));
                const auto got = ft.At(dip::uint(u), dip::uint(v)).As<dip::dcomplex>();
                FV_CHECK_NEAR(std::abs(got - want), 0.0, 1e-9);
                if (v == 0) FV_CHECK_NEAR(std::abs(std::complex(row.real[size_t(u)], row.imag[size_t(u)]) - sum(1, 0.0)), 0.0, 1e-9);
            }
    }
}

void testFft2D() {
    // A plane wave along x, 3 cycles over 16 columns, on 16 x 8.
    dip::Image img({16, 8}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 16; ++x) p[y * 16 + x] = 2.0f + float(std::cos(2 * std::numbers::pi * 3 * x / 16.0));
    dip::Image ft = fft2D(img);
    FV_CHECK(ft.Sizes() == dip::UnsignedArray({16, 8}) && ft.DataType().IsComplex());
    const auto mag = [&](dip::uint x, dip::uint y) { return std::abs(ft.At(x, y).As<dip::dcomplex>()); };
    FV_CHECK_NEAR(mag(11, 4), 64.0, 1e-3);   // centre (8, 4) + 3
    FV_CHECK_NEAR(mag(5, 4), 64.0, 1e-3);
    FV_CHECK_NEAR(mag(8, 4), 0.0, 1e-3);
    FV_CHECK_NEAR(mag(11, 5), 0.0, 1e-3);
    // Too big, and nothing valid.
    bool threw = false;
    try {
        fft2D(img, {}, 100);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    FV_CHECK(threw);
    dip::Image empty({4, 4}, 1, dip::DT_DFLOAT);
    empty.Fill(std::nan(""));
    threw = false;
    try {
        fft2D(empty);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    FV_CHECK(threw);
    FV_CHECK(fftWindowFromName("hann") == FftWindow::Hann && !fftWindowFromName("x"));
}

// w x h noise (mean 100, sigma 3), the same each time.
dip::Image noise(dip::uint w, dip::uint h) {
    dip::Image img({w, h}, 1, dip::DT_DFLOAT);
    std::mt19937 random(5);
    std::normal_distribution<double> normal(100.0, 3.0);
    auto* p = static_cast<double*>(img.Origin());
    for (dip::uint i = 0; i < w * h; ++i) p[i] = normal(random);
    return img;
}

std::vector<double> noiseSeries(std::size_t n) {
    const dip::Image img = noise(n, 1);
    const auto* p = static_cast<const double*>(img.Origin());
    return {p, p + n};
}

double variance(const std::vector<double>& v) {
    double sum = 0, squares = 0;
    std::size_t n = 0;
    for (double x : v)
        if (std::isfinite(x)) {
            sum += x;
            squares += x * x;
            ++n;
        }
    return squares / double(n) - (sum / double(n)) * (sum / double(n));
}

double total(const dip::Image& image) {
    double sum = 0;
    for (dip::uint y = 0; y < image.Size(1); ++y)
        for (dip::uint x = 0; x < image.Size(0); ++x) sum += image.At(x, y).As<double>();
    return sum;
}

std::vector<double> taper(std::size_t n) {   // Hann
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / double(n - 1));
    return w;
}

void testPsd1D() {
    // The sum times the frequency step is the variance, whatever the spacing.
    std::vector<double> s = noiseSeries(101);
    for (double spacing : {1.0, 0.25}) {
        const SpectralSeries p = seriesSpectral(s, spacing, {});
        FV_CHECK(p.values.size() == 101 && p.axis == fftFrequencies(101, spacing) && p.segments == 1);
        double sum = 0;
        for (double v : p.values) sum += v;
        FV_CHECK_NEAR(sum * (p.axis[1] - p.axis[0]), variance(s), 1e-9);
    }
    // Keeping the mean: the mean square.
    SpectralSpec keep;
    keep.subtractMean = false;
    double sum = 0, square = 0;
    for (double v : seriesSpectral(s, 1.0, keep).values) sum += v / 101;
    for (double v : s) square += v * v / 101;
    FV_CHECK_NEAR(sum, square, 1e-6);
    // Samples without data do not lower it.
    for (std::size_t i = 20; i < 60; ++i) s[i] = std::nan("");
    sum = 0;
    for (double v : seriesSpectral(s, 1.0, {}).values) sum += v / 101;
    FV_CHECK_NEAR(sum, variance(s), 1e-9);

    FV_CHECK(seriesSpectral({}, 1.0, {}).values.empty());
    FV_CHECK(seriesSpectral({std::nan(""), std::nan("")}, 1.0, {}).values.empty());
}

void testWelch1D() {
    // The average of the segments' periodograms, made one by one with fft1D.
    const std::vector<double> s = noiseSeries(200);
    const auto byHand = [&s](std::size_t size, std::size_t step, FftWindow window) {
        std::vector<double> mean(size, 0.0);
        double norm = size;
        if (window == FftWindow::Hann) {
            norm = 0;
            for (double w : taper(size)) norm += w * w;
        }
        std::size_t n = 0;
        for (std::size_t at = 0; at + size <= s.size(); at += step, ++n) {
            const Spectrum1D f = fft1D({s.begin() + long(at), s.begin() + long(at + size)}, 1.0, {true, window});
            for (std::size_t i = 0; i < size; ++i) mean[i] += (f.real[i] * f.real[i] + f.imag[i] * f.imag[i]) / norm;
        }
        for (double& v : mean) v /= double(n);
        return std::pair{mean, n};
    };
    const auto same = [](const SpectralSeries& got, const std::pair<std::vector<double>, std::size_t>& want) {
        FV_CHECK(got.segments == want.second && got.values.size() == want.first.size());
        for (std::size_t i = 0; i < got.values.size() && i < want.first.size(); ++i)
            FV_CHECK_NEAR(got.values[i], want.first[i], 1e-9);
    };
    SpectralSpec spec;
    spec.method = SpectralMethod::Welch;
    spec.window = FftWindow::Hann;
    spec.segment = 32;
    same(seriesSpectral(s, 1.0, spec), byHand(32, 16, FftWindow::Hann));
    FV_CHECK(seriesSpectral(s, 1.0, spec).segments == 11);
    spec.overlap = 0.75;
    same(seriesSpectral(s, 1.0, spec), byHand(32, 8, FftWindow::Hann));
    // The median of the same periodograms, over its bias for noise: 1 - 1/2 + 1/3 ...
    for (std::size_t length : {200u, 184u}) {   // 11 and 10 segments
        spec.overlap = 0.5;
        spec.average = SpectralAverage::Median;
        const std::vector<double> part(s.begin(), s.begin() + long(length));
        const SpectralSeries m = seriesSpectral(part, 1.0, spec);
        const std::size_t n = m.segments;
        FV_CHECK(n == (length - 32) / 16 + 1);
        double bias = 1;
        for (std::size_t k = 2; k < n; k += 2) bias += 1.0 / double(k + 1) - 1.0 / double(k);
        double norm = 0;
        for (double w : taper(32)) norm += w * w;
        for (std::size_t i = 0; i < 32; ++i) {
            std::vector<double> at;
            for (std::size_t j = 0; j < n; ++j) {
                const Spectrum1D f = fft1D({part.begin() + long(16 * j), part.begin() + long(16 * j + 32)}, 1.0,
                                           {true, FftWindow::Hann});
                at.push_back((f.real[i] * f.real[i] + f.imag[i] * f.imag[i]) / norm);
            }
            std::sort(at.begin(), at.end());
            const double median = n % 2 ? at[n / 2] : (at[n / 2 - 1] + at[n / 2]) / 2;
            FV_CHECK_NEAR(m.values[i], median / bias, 1e-4);
        }
    }
    spec.average = SpectralAverage::Mean;
    // Bartlett: side by side, and the window is not used.
    spec.method = SpectralMethod::Bartlett;
    same(seriesSpectral(s, 1.0, spec), byHand(32, 32, FftWindow::None));
    // A segment longer than the series is all of it.
    spec.segment = 1000;
    same(seriesSpectral(s, 1.0, spec), byHand(200, 200, FftWindow::None));

    spec.segment = 1;
    FV_CHECK_THROWS(seriesSpectral(s, 1.0, spec), std::invalid_argument);
    spec.segment = 32;
    spec.overlap = 1.0;
    FV_CHECK_THROWS(seriesSpectral(s, 1.0, spec), std::invalid_argument);
}

// Autocovariance by its definition: pairs a lag apart, weighted by the window.
double pairMean(const std::vector<double>& v, const std::vector<double>& w, std::size_t width, long lx, long ly) {
    double mean = 0, n = 0;
    for (double x : v)
        if (std::isfinite(x)) {
            mean += x;
            ++n;
        }
    mean /= n;
    const long W = long(width), H = long(v.size() / width);
    double sum = 0, weights = 0;
    for (long y = std::max(0L, -ly); y < std::min(H, H - ly); ++y)
        for (long x = std::max(0L, -lx); x < std::min(W, W - lx); ++x) {
            const auto a = std::size_t(y * W + x), b = std::size_t((y + ly) * W + x + lx);
            if (!std::isfinite(v[a]) || !std::isfinite(v[b])) continue;
            sum += w[a] * w[b] * (v[a] - mean) * (v[b] - mean);
            weights += w[a] * w[b];
        }
    return sum / weights;
}

void testAutocovariance() {
    SpectralSpec spec;
    spec.quantity = SpectralQuantity::Autocovariance;
    // 1-D, whole and with a gap, even and odd lengths, with and without a window.
    for (std::size_t n : {30u, 31u})
        for (bool gap : {false, true})
            for (FftWindow window : {FftWindow::None, FftWindow::Hann}) {
                std::vector<double> s = noiseSeries(n);
                if (gap) s[4] = s[5] = s[17] = std::nan("");
                spec.window = window;
                const SpectralSeries a = seriesSpectral(s, 0.5, spec);
                FV_CHECK(a.values.size() == n && a.axis == spectralLags(n, 0.5) && a.axis[n / 2] == 0.0);
                const std::vector<double> w = window == FftWindow::Hann ? taper(n) : std::vector<double>(n, 1.0);
                for (std::size_t i = 0; i < a.values.size(); ++i)
                    FV_CHECK_NEAR(a.values[i], pairMean(s, w, n, long(i) - long(n / 2), 0), 1e-9);
                if (window == FftWindow::None) FV_CHECK_NEAR(a.values[n / 2], variance(s), 1e-9);
            }
    // 2-D with a gap.
    dip::Image img = noise(12, 9);
    auto* p = static_cast<double*>(img.Origin());
    p[3 * 12 + 4] = p[3 * 12 + 5] = std::nan("");
    const std::vector<double> v(p, p + 12 * 9);
    spec.window = FftWindow::None;
    const SpectralEstimate e = frameSpectral(Frame::single(std::make_shared<ImageDocument>(img)), 0, std::nullopt, spec);
    FV_CHECK(e.values.Sizes() == dip::UnsignedArray({12, 9}) && e.valid == 12 * 9 - 2 && e.segments == 1);
    for (long y = 0; y < 9; ++y)
        for (long x = 0; x < 12; ++x)
            FV_CHECK_NEAR(e.values.At(dip::uint(x), dip::uint(y)).As<double>(),
                          pairMean(v, std::vector<double>(v.size(), 1.0), 12, x - 6, y - 4), 1e-9);
    // Opposite edges do not meet: with only the first and last sample set, a
    // circular autocorrelation would peak at lag 1.
    std::vector<double> alternate(64, 0.0);
    alternate.front() = alternate.back() = 1.0;
    FV_CHECK(seriesSpectral(alternate, 1.0, spec).values[33] < 0.01);
}

void testFramePsd() {
    // Correlated neighbours: each pixel shares a tenth with the next along x.
    dip::Image img = noise(200, 150);
    auto* p = static_cast<double*>(img.Origin());
    for (std::size_t y = 0; y < 150; ++y)
        for (std::size_t x = 0; x + 1 < 200; ++x) p[y * 200 + x] = 0.9 * p[y * 200 + x] + 0.1 * p[y * 200 + x + 1];
    const Frame whole = Frame::single(std::make_shared<ImageDocument>(img));
    const SpectralEstimate one = frameSpectral(whole, 0, std::nullopt, {});
    FV_CHECK(one.values.Sizes() == dip::UnsignedArray({200, 150}) && one.width == 200 && one.height == 150);
    FV_CHECK_NEAR(total(one.values) / (200 * 150), variance({p, p + 200 * 150}), 1e-9);

    SpectralSpec welch;
    welch.method = SpectralMethod::Welch;
    welch.window = FftWindow::Hann;
    welch.segment = 64;
    // The area may be over the limit of one transform.
    const SpectralEstimate avg = frameSpectral(whole, 0, std::nullopt, welch, 64 * 64);
    FV_CHECK(avg.values.Sizes() == dip::UnsignedArray({64, 64}) && avg.segments == 5 * 3);
    FV_CHECK(avg.width == 4 * 32 + 64 && avg.height == 2 * 32 + 64 && avg.valid == avg.width * avg.height);
    FV_CHECK_NEAR(total(avg.values) / (64 * 64), variance({p, p + 200 * 150}), 0.5);
    FV_CHECK_THROWS(frameSpectral(whole, 0, std::nullopt, {}, 64 * 64), std::invalid_argument);

    // The same pixels as two layers with a shift, read in strips.
    Frame split;
    Layer left, right;
    left.document = right.document = whole.layers()[0].document;
    left.crop = PixelRect{0, 89, 0, 149};
    right.crop = PixelRect{90, 199, 0, 149};
    left.toFrame = right.toFrame = {1, 0, 0, 1, 1000, -40};
    split.layers() = {left, right};
    const SpectralEstimate moved = frameSpectral(split, 0, std::nullopt, welch);
    FV_CHECK(moved.x0 == 1000 && moved.y0 == -40 && moved.segments == avg.segments && moved.valid == avg.valid);
    for (dip::uint y = 0; y < 64; y += 7)
        for (dip::uint x = 0; x < 64; ++x)
            FV_CHECK_NEAR(moved.values.At(x, y).As<double>(), avg.values.At(x, y).As<double>(), 1e-9);

    // Averaged autocovariance finds the correlation: 0.9 * 0.1 of the variance.
    welch.quantity = SpectralQuantity::Autocovariance;
    const SpectralEstimate a = frameSpectral(whole, 0, std::nullopt, welch);
    const double zero = a.values.At(32, 32).As<double>();
    FV_CHECK_NEAR(a.values.At(33, 32).As<double>() / zero, 0.09 / 0.82, 0.03);
    FV_CHECK_NEAR(a.values.At(33, 32).As<double>(), a.values.At(31, 32).As<double>(), 1e-9);
    FV_CHECK_NEAR(a.values.At(32, 33).As<double>() / zero, 0.0, 0.03);

    // The median: the same level for noise, and hardly moved by a cosmic ray
    // that lifts the mean everywhere.
    welch.quantity = SpectralQuantity::Psd;
    welch.segment = 32;
    welch.average = SpectralAverage::Median;
    const SpectralEstimate median = frameSpectral(whole, 0, std::nullopt, welch);
    const double level = variance({p, p + 200 * 150});
    FV_CHECK_NEAR(total(median.values) / (32 * 32), level, 0.05 * level);
    for (dip::uint y = 1; y < 32; ++y)   // the power is the same at f and -f
        for (dip::uint x = 1; x < 32; ++x)
            FV_CHECK(median.values.At(x, y).As<double>() == median.values.At(32 - x, 32 - y).As<double>());
    dip::Image hit = img.Copy();
    static_cast<double*>(hit.Origin())[75 * 200 + 100] += 3000.0;
    const Frame struck = Frame::single(std::make_shared<ImageDocument>(hit));
    FV_CHECK(total(frameSpectral(struck, 0, std::nullopt, welch).values) / (32 * 32) < 1.2 * level);
    welch.average = SpectralAverage::Mean;
    FV_CHECK(total(frameSpectral(struck, 0, std::nullopt, welch).values) / (32 * 32) > 10 * level);
    welch.average = SpectralAverage::Median;
    welch.quantity = SpectralQuantity::Autocovariance;
    FV_CHECK_NEAR(frameSpectral(whole, 0, std::nullopt, welch).values.At(16, 16).As<double>(), level, 0.05 * level);

    // Only part of it, an area with nothing in it, and no data at all.
    const SpectralEstimate part = frameSpectral(whole, 0, Region::pixelRect("r", 10, 40, 20, 29), {});
    FV_CHECK(part.values.Sizes() == dip::UnsignedArray({31, 10}) && part.x0 == 10 && part.y0 == 20);
    FV_CHECK_THROWS(frameSpectral(whole, 0, Region::pixelRect("r", 500, 540, 20, 29), {}), std::invalid_argument);
    dip::Image empty({8, 8}, 1, dip::DT_DFLOAT);
    empty.Fill(std::nan(""));
    FV_CHECK_THROWS(frameSpectral(Frame::single(std::make_shared<ImageDocument>(empty)), 0, std::nullopt, {}),
                    std::invalid_argument);
    FV_CHECK(spectralMethodFromName("bartlett") == SpectralMethod::Bartlett && !spectralMethodFromName("x"));
    FV_CHECK(spectralQuantityFromName("autocovariance") == SpectralQuantity::Autocovariance);
}

} // namespace

int main() {
    test::run("frame raster", testRaster);
    test::run("fft 1-D", testFft1D);
    test::run("fft 2-D", testFft2D);
    test::run("fft against its definition", testDefinition);
    test::run("psd 1-D", testPsd1D);
    test::run("welch and bartlett 1-D", testWelch1D);
    test::run("autocovariance", testAutocovariance);
    test::run("psd of frames", testFramePsd);
    return test::report();
}
