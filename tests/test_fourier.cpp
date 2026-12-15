// Fourier transforms: frames resampled onto their pixel grid, 1-D and 2-D FFTs.

#include "testing.h"

#include "fv/core/Fourier.h"
#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"

#include <cmath>
#include <complex>
#include <memory>
#include <numbers>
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

} // namespace

int main() {
    test::run("frame raster", testRaster);
    test::run("fft 1-D", testFft1D);
    test::run("fft 2-D", testFft2D);
    return test::report();
}
