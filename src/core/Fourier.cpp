#include "fv/core/Fourier.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImagePlane.h"

#include <diplib/generation.h>
#include <diplib/transform.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace fv {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// Unit-scale, axis-aligned placement (offsets, flips, 90° turns): each
/// layer pixel lands on one frame pixel, so layers can be copied pixel by
/// pixel instead of looking up every frame pixel.
bool pixelAligned(const Affine2D& t) {
    const auto unit = [](double v) { return std::abs(std::abs(v) - 1.0) < 1e-9; };
    const auto zero = [](double v) { return std::abs(v) < 1e-9; };
    return (unit(t.a) && unit(t.d) && zero(t.b) && zero(t.c)) || (zero(t.a) && zero(t.d) && unit(t.b) && unit(t.c));
}

/// Replaces NaN by the mean of the rest, optionally subtracts the mean;
/// returns the number of valid values.
std::size_t fillAndCentre(double* data, std::size_t n, bool subtractMean) {
    double sum = 0.0;
    std::size_t valid = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (std::isfinite(data[i])) {
            sum += data[i];
            ++valid;
        }
    if (valid == 0) return 0;
    const double mean = sum / static_cast<double>(valid);
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(data[i])) data[i] = mean;
        if (subtractMean) data[i] -= mean;
    }
    return valid;
}

void applyWindow(dip::Image& image, FftWindow window) {
    switch (window) {
    case FftWindow::Hann: dip::ApplyWindow(image, image, "Hamming", 0.5); break;
    case FftWindow::Hamming: dip::ApplyWindow(image, image, "Hamming", 25.0 / 46.0); break;
    case FftWindow::None: break;
    }
}

} // namespace

FrameRaster frameRaster(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame)) return server->raster(frame, plane, area);
    FrameRaster r;
    const Bounds b = frame.bounds();
    if (!b.valid) return r;
    double xMin = b.xMin, xMax = b.xMax, yMin = b.yMin, yMax = b.yMax;
    if (area) {
        xMin = std::max(xMin, area->xMin);
        xMax = std::min(xMax, area->xMax);
        yMin = std::max(yMin, area->yMin);
        yMax = std::min(yMax, area->yMax);
    }
    // Pixel centres (integers) inside the rectangle.
    const auto x0 = static_cast<long long>(std::ceil(xMin - 1e-9));
    const auto x1 = static_cast<long long>(std::floor(xMax + 1e-9));
    const auto y0 = static_cast<long long>(std::ceil(yMin - 1e-9));
    const auto y1 = static_cast<long long>(std::floor(yMax + 1e-9));
    if (x1 < x0 || y1 < y0) return r;
    const auto w = static_cast<std::size_t>(x1 - x0 + 1);
    const auto h = static_cast<std::size_t>(y1 - y0 + 1);
    r.image = dip::Image({w, h}, 1, dip::DT_DFLOAT);
    r.x0 = x0;
    r.y0 = y0;
    auto* out = static_cast<double*>(r.image.Origin());
    std::fill(out, out + w * h, kNaN);
    // Strides of a fresh image are 1 and w.
    const auto at = [&](long long fx, long long fy) -> double* {
        if (fx < x0 || fx > x1 || fy < y0 || fy > y1) return nullptr;
        return out + static_cast<std::size_t>(fy - y0) * w + static_cast<std::size_t>(fx - x0);
    };

    bool aligned = true;
    for (const Layer& layer : frame.layers())
        if (layer.visible && layer.document && !pixelAligned(layer.toFrame)) aligned = false;

    if (aligned) {
        // Copy each layer's shown pixels to where they land; later layers on top.
        for (const Layer& layer : frame.layers()) {
            if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
            const PixelRect p = layer.shownPixels();
            if (p.empty()) continue;
            const PlaneView view = planeView(*layer.document, plane);
            for (long long y = p.y0; y <= p.y1; ++y)
                for (long long x = p.x0; x <= p.x1; ++x) {
                    const auto [fx, fy] = layer.toFrame.apply(static_cast<double>(x), static_cast<double>(y));
                    double* dst = at(std::llround(fx), std::llround(fy));
                    if (!dst) continue;
                    const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                    // A layer without a valid value here leaves the one below.
                    if (v && std::isfinite(*v)) *dst = *v;
                }
        }
    } else {
        // Rotated or scaled layers: the nearest pixel of the topmost layer at each centre.
        std::vector<std::optional<PlaneView>> views(frame.layers().size());
        for (long long fy = y0; fy <= y1; ++fy)
            for (long long fx = x0; fx <= x1; ++fx) {
                const auto hit = frame.hitTest(static_cast<double>(fx), static_cast<double>(fy));
                if (!hit) continue;
                const Layer& layer = frame.layers()[hit->layer];
                if (plane >= layer.document->planeCount()) continue;
                if (!views[hit->layer]) views[hit->layer] = planeView(*layer.document, plane);
                const auto v = sampleAt(*views[hit->layer], static_cast<std::size_t>(hit->pixelX),
                                        static_cast<std::size_t>(hit->pixelY));
                if (v && std::isfinite(*v)) *at(fx, fy) = *v;
            }
    }
    for (std::size_t i = 0; i < w * h; ++i) r.valid += std::isfinite(out[i]) ? 1 : 0;
    return r;
}

const char* fftWindowName(FftWindow window) {
    switch (window) {
    case FftWindow::Hann: return "hann";
    case FftWindow::Hamming: return "hamming";
    default: return "none";
    }
}

std::optional<FftWindow> fftWindowFromName(const std::string& name) {
    for (FftWindow w : {FftWindow::None, FftWindow::Hann, FftWindow::Hamming})
        if (name == fftWindowName(w)) return w;
    return std::nullopt;
}

dip::Image fft2D(const dip::Image& image, const FftOptions& options, std::size_t maxPixels) {
    if (image.Dimensionality() != 2 || !image.IsScalar())
        throw std::invalid_argument("FFT: expected a 2-D scalar image");
    if (image.NumberOfPixels() > maxPixels)
        throw std::invalid_argument("FFT: the area is too large (" + std::to_string(image.Size(0)) + " × " +
                                    std::to_string(image.Size(1)) + " pixels); choose a smaller ROI");
    dip::Image work({image.Size(0), image.Size(1)}, 1, dip::DT_DFLOAT);
    work.Copy(image);   // converts; a fresh contiguous buffer
    if (fillAndCentre(static_cast<double*>(work.Origin()), work.NumberOfPixels(), options.subtractMean) == 0)
        throw std::invalid_argument("FFT: no valid pixels");
    applyWindow(work, options.window);
    return dip::FourierTransform(work);
}

std::vector<double> fftFrequencies(std::size_t n, double spacing) {
    std::vector<double> f(n);
    const auto half = static_cast<double>(n / 2);
    for (std::size_t i = 0; i < n; ++i)
        f[i] = (static_cast<double>(i) - half) / (static_cast<double>(n) * spacing);
    return f;
}

Spectrum1D fft1D(const std::vector<double>& samples, double spacing, const FftOptions& options) {
    Spectrum1D s;
    if (samples.empty() || !(spacing > 0.0)) return s;
    const std::size_t n = samples.size();
    dip::Image work({n}, 1, dip::DT_DFLOAT);
    auto* data = static_cast<double*>(work.Origin());
    std::copy(samples.begin(), samples.end(), data);
    if (fillAndCentre(data, n, options.subtractMean) == 0) return s;
    applyWindow(work, options.window);
    dip::Image ft = dip::FourierTransform(work);
    ft.Convert(dip::DT_DCOMPLEX);
    const auto* c = static_cast<const dip::dcomplex*>(ft.Origin());
    const auto stride = ft.Stride(0);
    s.frequency = fftFrequencies(n, spacing);
    s.real.resize(n);
    s.imag.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const dip::dcomplex v = c[static_cast<std::ptrdiff_t>(i) * stride];
        s.real[i] = v.real();
        s.imag[i] = v.imag();
    }
    return s;
}

} // namespace fv
