#include "fv/core/Fourier.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Roi.h"

#include <diplib/multithreading.h>
#include <diplib/transform.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <thread>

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

/// The taper along an axis of n samples; ones along an axis too short for one.
std::vector<double> windowValues(FftWindow window, std::size_t n) {
    std::vector<double> w(n, 1.0);
    if (window == FftWindow::None || n < 3) return w;
    const double a = window == FftWindow::Hann ? 0.5 : 25.0 / 46.0;
    const double step = 2.0 * std::numbers::pi / static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i) w[i] = a - (1.0 - a) * std::cos(step * static_cast<double>(i));
    return w;
}

/// Tapers `width` × `height` contiguous values along both axes.
void applyWindow(double* data, std::size_t width, std::size_t height, FftWindow window) {
    if (window == FftWindow::None) return;
    const std::vector<double> wx = windowValues(window, width), wy = windowValues(window, height);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) data[y * width + x] *= wx[x] * wy[y];
}

/// The DCOMPLEX transform of real values. DIPlib 3.6.1 swaps the highest
/// positive and negative frequencies of real input along an odd-sized axis
/// (each is the other's conjugate), but not those of complex input.
dip::Image transform(const dip::Image& real) {
    dip::Image ft;
    bool odd = false;
    for (dip::uint size : real.Sizes()) odd = odd || (size > 1 && size % 2 == 1);
    if (odd) {
        dip::Image complex;
        dip::Convert(real, complex, dip::DT_DCOMPLEX);
        ft = dip::FourierTransform(complex);
    } else {
        ft = dip::FourierTransform(real);
    }
    ft.Convert(dip::DT_DCOMPLEX);
    return ft;
}

/// Zero-filled width × height doubles, contiguous (strides 1 and width).
dip::Image zeros(std::size_t width, std::size_t height) {
    dip::Image image({width, height}, 1, dip::DT_DFLOAT);
    image.Fill(0.0);
    return image;
}

double* values(dip::Image& image) { return static_cast<double*>(image.Origin()); }

/// |transform of `input`|² into `power` (contiguous, as zeros() makes).
void powerOf(const dip::Image& input, dip::Image& power) {
    const dip::Image ft = transform(input);
    const auto* c = static_cast<const dip::dcomplex*>(ft.Origin());
    const auto sx = ft.Stride(0), sy = ft.Stride(1);
    double* out = values(power);
    const std::size_t w = power.Size(0), h = power.Size(1);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x)
            out[y * w + x] = std::norm(c[static_cast<std::ptrdiff_t>(y) * sy + static_cast<std::ptrdiff_t>(x) * sx]);
}

/// sum += image * weight
void addTo(dip::Image& sum, dip::Image& image, double weight = 1.0) {
    double* s = values(sum);
    const double* v = values(image);
    const std::size_t n = sum.NumberOfPixels();
    for (std::size_t i = 0; i < n; ++i) s[i] += weight * v[i];
}

/// Calls job(i) for i < n on up to `threads` threads, each running DIPlib on
/// itself alone; one thread is this one, with DIPlib's own threads.
void inParallel(std::size_t n, std::size_t threads, const std::function<void(std::size_t)>& job) {
    if (n <= 1 || threads <= 1) {
        for (std::size_t i = 0; i < n; ++i) job(i);
        return;
    }
    std::atomic<std::size_t> next{0};
    std::mutex errorMutex;
    std::exception_ptr error;
    const auto work = [&] {
        dip::SetNumberOfThreads(1);   // of this thread
        try {
            for (std::size_t i = next++; i < n; i = next++) job(i);
        } catch (...) {
            const std::lock_guard lock(errorMutex);
            if (!error) error = std::current_exception();
            next = n;   // the others stop too
        }
    };
    std::vector<std::thread> pool;
    for (std::size_t t = 0; t < std::min(n, threads); ++t) pool.emplace_back(work);
    for (std::thread& t : pool) t.join();
    if (error) std::rethrow_exception(error);
}

/// The sums of products at each lag whose transform is `power`: the middle
/// w × h of the inverse transform, zero lag at (w/2, h/2).
dip::Image lagSums(const dip::Image& power, std::size_t w, std::size_t h) {
    dip::Image all = dip::InverseFourierTransform(power, {"real"});
    all.Convert(dip::DT_DFLOAT);
    const std::size_t x0 = power.Size(0) / 2 - w / 2, y0 = power.Size(1) / 2 - h / 2;
    const auto* in = static_cast<const double*>(all.Origin());
    const auto sx = all.Stride(0), sy = all.Stride(1);
    dip::Image out = zeros(w, h);
    double* o = values(out);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x)
            o[y * w + x] = in[static_cast<std::ptrdiff_t>(y0 + y) * sy + static_cast<std::ptrdiff_t>(x0 + x) * sx];
    return out;
}

/// The size to transform n samples at for lags up to ±n/2 without wrapping
/// round: a lag of n/2 and one of -(n - 1) must stay apart.
std::size_t paddedSize(std::size_t n) { return n < 2 ? n : dip::OptimalFourierTransformSize(n + n / 2 + 1); }

/// Every segment's power at each frequency, for their median. A real
/// input's power is the same at f and -f, so half of it is kept.
class SegmentPowers {
public:
    static constexpr double kMaxValues = 268435456.0;   // floats: 1 GiB

    SegmentPowers(std::size_t w, std::size_t h, std::size_t segments) : w_(w), h_(h), half_(w / 2 + 1) {
        if (static_cast<double>(half_ * h_) * static_cast<double>(segments) > kMaxValues)
            throw std::invalid_argument("too many segments (" + std::to_string(segments) +
                                        ") for a median; use the mean, a smaller overlap or a smaller ROI");
        values_.reserve(half_ * h_ * segments);
    }

    void add(dip::Image& power, double norm) {
        const double* p = values(power);
        for (std::size_t y = 0; y < h_; ++y)
            for (std::size_t x = 0; x < half_; ++x) values_.push_back(static_cast<float>(p[y * w_ + x] / norm));
        ++count_;
    }

    dip::Image median() {
        const std::size_t bins = half_ * h_;
        std::vector<double> middle(bins);
        std::vector<float> block(kBlock * count_);
        const double scale = 1.0 / medianBias(count_);
        for (std::size_t from = 0; from < bins; from += kBlock) {
            const std::size_t n = std::min(kBlock, bins - from);
            for (std::size_t s = 0; s < count_; ++s)
                for (std::size_t i = 0; i < n; ++i) block[i * count_ + s] = values_[s * bins + from + i];
            for (std::size_t i = 0; i < n; ++i) {
                const auto first = block.begin() + static_cast<std::ptrdiff_t>(i * count_);
                const auto last = first + static_cast<std::ptrdiff_t>(count_);
                const auto mid = first + static_cast<std::ptrdiff_t>(count_ / 2);
                std::nth_element(first, mid, last);
                double m = *mid;
                if (count_ % 2 == 0) m = (m + *std::max_element(first, mid)) / 2.0;
                middle[from + i] = m * scale;
            }
        }
        dip::Image out = zeros(w_, h_);
        double* o = values(out);
        for (std::size_t y = 0; y < h_; ++y)
            for (std::size_t x = 0; x < w_; ++x) {
                const bool kept = x < half_;   // else at minus this frequency
                const std::size_t mx = kept ? x : 2 * (w_ / 2) - x, my = kept ? y : (2 * (h_ / 2) + h_ - y) % h_;
                o[y * w_ + x] = middle[my * half_ + mx];
            }
        return out;
    }

private:
    static constexpr std::size_t kBlock = 1024;

    /// The expected median of n periodograms of noise over their mean
    /// (exponentially distributed values), as scipy.signal.welch corrects it.
    static double medianBias(std::size_t n) {
        double bias = 1.0;
        for (std::size_t i = 1; i <= (n - 1) / 2; ++i) {
            const double k = 2.0 * static_cast<double>(i);
            bias += 1.0 / (k + 1.0) - 1.0 / k;
        }
        return bias;
    }

    std::size_t w_, h_, half_, count_ = 0;
    std::vector<float> values_;
};

struct SegmentLayout {
    std::size_t size = 0;    ///< along the axis
    std::size_t step = 1;
    std::size_t count = 0;
    std::size_t covered() const { return count == 0 ? 0 : (count - 1) * step + size; }
};

SegmentLayout layOut(std::size_t n, const SpectralSpec& spec) {
    if (spec.method == SpectralMethod::Periodogram) return {n, n, 1};
    SegmentLayout l;
    l.size = std::min(n, spec.segment);
    const double overlap = spec.method == SpectralMethod::Welch ? spec.overlap : 0.0;
    l.step = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(static_cast<double>(l.size) * (1.0 - overlap))));
    l.count = (n - l.size) / l.step + 1;
    return l;
}

void checkSpec(const SpectralSpec& spec) {
    if (spec.method == SpectralMethod::Periodogram) return;
    if (spec.segment < 2) throw std::invalid_argument("segments need at least 2 samples");
    if (!(spec.overlap >= 0.0 && spec.overlap <= SpectralSpec::kMaxOverlap))
        throw std::invalid_argument("the overlap must be from 0 to 0.95");
}

/// `rows(y, h)`: rows y to y + h - 1 of the input, contiguous doubles `width` wide, NaN for no data.
SpectralEstimate estimate(std::size_t width, std::size_t height, const SpectralSpec& spec, std::size_t maxPixels,
                          const std::function<dip::Image(std::size_t y, std::size_t h)>& rows) {
    checkSpec(spec);
    const SegmentLayout lx = layOut(width, spec), ly = layOut(height, spec);
    const bool lags = spec.quantity == SpectralQuantity::Autocovariance;
    const bool median = spec.average == SpectralAverage::Median && lx.count * ly.count > 1;
    const std::size_t w = lx.size, h = ly.size;
    const std::size_t pw = lags ? paddedSize(w) : w, ph = lags ? paddedSize(h) : h;
    if (static_cast<double>(pw) * static_cast<double>(ph) > static_cast<double>(maxPixels))
        throw std::invalid_argument("the area is too large (" + std::to_string(w) + " × " + std::to_string(h) +
                                    " pixels) for one transform; average over segments or choose a smaller ROI");
    if (static_cast<double>(width) * static_cast<double>(h) > 4.0 * static_cast<double>(maxPixels))
        throw std::invalid_argument("the segments are too large for so wide an area");

    const std::vector<double> wx = windowValues(spec.usedWindow(), w), wy = windowValues(spec.usedWindow(), h);
    struct Segment {
        dip::Image input, power;
        dip::Image mask, pairs;   // lags: the weights of the samples with data, if some have none
        double norm = 0.0;        // sum of the squared weights
        bool used = false;
        bool gaps = false;
    };
    // `in`: the segment's first sample in a strip.
    const auto compute = [&](const double* in, Segment& s) {
        s.used = false;
        double sum = 0.0;
        std::size_t n = 0;
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x)
                if (const double v = in[y * width + x]; std::isfinite(v)) {
                    sum += v;
                    ++n;
                }
        if (n == 0 || (median && 2 * n < w * h)) return;
        const double mean = sum / static_cast<double>(n), offset = spec.subtractMean ? mean : 0.0;
        // A gap holds the mean, which weighs nothing once the mean is
        // removed; lags count their pairs, so there it is nothing.
        const double gap = lags || spec.subtractMean ? 0.0 : mean;
        s.gaps = n < w * h;
        if (!s.input.IsForged()) {
            s.input = zeros(pw, ph);
            s.power = zeros(pw, ph);
        }
        if (lags && s.gaps && !s.mask.IsForged()) {
            s.mask = zeros(pw, ph);
            s.pairs = zeros(pw, ph);
        }
        double* out = values(s.input);
        double* m = lags && s.gaps ? values(s.mask) : nullptr;
        s.norm = 0.0;
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) {
                const double v = in[y * width + x], weight = wx[x] * wy[y];
                const bool data = std::isfinite(v);
                out[y * pw + x] = weight * (data ? v - offset : gap);
                if (m) m[y * pw + x] = data ? weight : 0.0;
                if (data || !spec.subtractMean) s.norm += weight * weight;
            }
        if (!(s.norm > 0.0)) return;   // data only where the window is zero
        powerOf(s.input, s.power);
        if (m) powerOf(s.mask, s.pairs);
        s.used = true;
    };

    // A few segments at a time, added up in order: the sums do not depend on
    // the threads. At most 256 MB of them.
    const std::size_t threads = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 8);
    const std::size_t batch = std::clamp<std::size_t>((std::size_t{1} << 23) / (pw * ph), 1, std::min(4 * threads, lx.count));
    std::vector<Segment> segments(batch);
    dip::Image power = zeros(pw, ph);                         // of the samples
    dip::Image pairs = lags ? zeros(pw, ph) : dip::Image{};   // of the weights of those with data
    std::optional<SegmentPowers> powers;
    if (median) powers.emplace(pw, ph, lx.count * ly.count);
    double norm = 0.0;
    std::size_t complete = 0;   // segments without gaps: their weights' transform is added once
    SpectralEstimate out;
    std::size_t counted = 0;    // rows whose pixels are in out.valid
    for (std::size_t j = 0; j < ly.count; ++j) {
        const std::size_t y0 = j * ly.step;
        const dip::Image strip = rows(y0, h);
        const auto* in = static_cast<const double*>(strip.Origin());
        for (std::size_t y = std::max(counted, y0); y < y0 + h; ++y)
            for (std::size_t x = 0; x < lx.covered(); ++x) out.valid += std::isfinite(in[(y - y0) * width + x]) ? 1 : 0;
        counted = y0 + h;
        for (std::size_t first = 0; first < lx.count; first += batch) {
            const std::size_t n = std::min(batch, lx.count - first);
            inParallel(n, threads, [&](std::size_t i) { compute(in + (first + i) * lx.step, segments[i]); });
            for (std::size_t i = 0; i < n; ++i) {
                Segment& s = segments[i];
                if (!s.used) continue;
                norm += s.norm;
                if (powers) powers->add(s.power, s.norm);
                else addTo(power, s.power);
                if (lags && s.gaps) addTo(pairs, s.pairs);
                else ++complete;
                ++out.segments;
            }
        }
    }
    segments.clear();
    if (out.segments == 0 || !(norm > 0.0)) return out;   // no data
    if (powers) {   // back to a sum, as the mean's
        power = powers->median();
        powers.reset();
        double* p = values(power);
        for (std::size_t i = 0; i < pw * ph; ++i) p[i] *= norm;
    }
    out.width = lx.covered();
    out.height = ly.covered();
    if (!lags) {
        double* p = values(power);
        for (std::size_t i = 0; i < pw * ph; ++i) p[i] /= norm;
        out.values = std::move(power);
        return out;
    }
    if (complete > 0) {
        dip::Image weights = zeros(pw, ph), of = zeros(pw, ph);
        double* m = values(weights);
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) m[y * pw + x] = wx[x] * wy[y];
        powerOf(weights, of);
        addTo(pairs, of, static_cast<double>(complete));
    }
    out.values = lagSums(power, w, h);
    power.Strip();
    dip::Image weights = lagSums(pairs, w, h);
    double* v = values(out.values);
    const double* q = values(weights);
    const double least = q[(h / 2) * w + w / 2] * 1e-9;   // round-off where no pair has data
    for (std::size_t i = 0; i < w * h; ++i) v[i] = q[i] > least ? v[i] / q[i] : kNaN;
    return out;
}

} // namespace

PixelRect rasterPixels(const Frame& frame, const std::optional<Region>& area) {
    const Bounds b = frame.bounds();
    if (!b.valid) return {};
    double xMin = b.xMin, xMax = b.xMax, yMin = b.yMin, yMax = b.yMax;
    if (area) {
        xMin = std::max(xMin, area->xMin);
        xMax = std::min(xMax, area->xMax);
        yMin = std::max(yMin, area->yMin);
        yMax = std::min(yMax, area->yMax);
    }
    // Pixel centres (integers) inside the rectangle.
    return {static_cast<long long>(std::ceil(xMin - 1e-9)), static_cast<long long>(std::floor(xMax + 1e-9)),
            static_cast<long long>(std::ceil(yMin - 1e-9)), static_cast<long long>(std::floor(yMax + 1e-9))};
}

FrameRaster frameRaster(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame)) return server->raster(frame, plane, area);
    FrameRaster r;
    const PixelRect box = rasterPixels(frame, area);
    if (box.empty()) return r;
    const long long x0 = box.x0, x1 = box.x1, y0 = box.y0, y1 = box.y1;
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
        // Copy each layer's shown pixels to where they land; later layers on
        // top. A pixel to spare: one between grid points lands on the nearest.
        Region reach;
        reach.xMin = static_cast<double>(x0) - 1.0;
        reach.xMax = static_cast<double>(x1) + 1.0;
        reach.yMin = static_cast<double>(y0) - 1.0;
        reach.yMax = static_cast<double>(y1) + 1.0;
        for (const Layer& layer : frame.layers()) {
            if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
            const PixelRect p = layerPixelsInside(layer, reach);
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
    applyWindow(values(work), work.Size(0), work.Size(1), options.window);
    return transform(work);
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
    applyWindow(data, n, 1, options.window);
    const dip::Image ft = transform(work);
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

// --- power spectral density and autocorrelation ---------------------------------

const char* spectralQuantityName(SpectralQuantity quantity) {
    return quantity == SpectralQuantity::Autocovariance ? "autocovariance" : "psd";
}

std::optional<SpectralQuantity> spectralQuantityFromName(const std::string& name) {
    for (SpectralQuantity q : {SpectralQuantity::Psd, SpectralQuantity::Autocovariance})
        if (name == spectralQuantityName(q)) return q;
    return std::nullopt;
}

const char* spectralMethodName(SpectralMethod method) {
    switch (method) {
    case SpectralMethod::Bartlett: return "bartlett";
    case SpectralMethod::Welch: return "welch";
    default: return "periodogram";
    }
}

std::optional<SpectralMethod> spectralMethodFromName(const std::string& name) {
    for (SpectralMethod a : {SpectralMethod::Periodogram, SpectralMethod::Bartlett, SpectralMethod::Welch})
        if (name == spectralMethodName(a)) return a;
    return std::nullopt;
}

const char* spectralAverageName(SpectralAverage average) {
    return average == SpectralAverage::Median ? "median" : "mean";
}

std::optional<SpectralAverage> spectralAverageFromName(const std::string& name) {
    for (SpectralAverage a : {SpectralAverage::Mean, SpectralAverage::Median})
        if (name == spectralAverageName(a)) return a;
    return std::nullopt;
}

SpectralEstimate frameSpectral(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                               const SpectralSpec& spec, std::size_t maxPixels) {
    checkSpec(spec);
    if (const std::shared_ptr<FrameServer> server = frameServer(frame))
        if (std::optional<SpectralEstimate> done = server->spectral(frame, plane, area, spec)) return *std::move(done);
    const PixelRect box = rasterPixels(frame, area);
    if (box.empty()) throw std::invalid_argument("no pixels with data there");
    const auto width = static_cast<std::size_t>(box.width()), height = static_cast<std::size_t>(box.height());
    // One row of segments at a time. Overlapping rows are kept from the last.
    dip::Image strip;
    std::size_t stripY = 0;
    const auto rows = [&](std::size_t y, std::size_t h) -> dip::Image {
        std::size_t have = 0;
        if (!strip.IsForged()) {
            strip = zeros(width, h);
        } else if (y < stripY + h) {
            have = stripY + h - y;
            double* v = values(strip);
            std::copy(v + (y - stripY) * width, v + h * width, v);
        }
        stripY = y;
        std::fill(values(strip) + have * width, values(strip) + h * width, kNaN);
        Region missing;
        missing.xMin = static_cast<double>(box.x0) - 0.25;
        missing.xMax = static_cast<double>(box.x1) + 0.25;
        missing.yMin = static_cast<double>(box.y0) + static_cast<double>(y + have) - 0.25;
        missing.yMax = static_cast<double>(box.y0) + static_cast<double>(y + h) - 0.75;
        const FrameRaster r = frameRaster(frame, plane, missing);
        if (r.image.IsForged()) {   // it can be smaller: no layer all the way across
            const auto* in = static_cast<const double*>(r.image.Origin());
            const auto dx = static_cast<std::size_t>(r.x0 - box.x0);
            const auto dy = static_cast<std::size_t>(r.y0 - box.y0) - y;
            for (std::size_t j = 0; j < r.image.Size(1); ++j)
                std::copy_n(in + j * r.image.Size(0), r.image.Size(0), values(strip) + (j + dy) * width + dx);
        }
        return strip;
    };
    SpectralEstimate out = estimate(width, height, spec, maxPixels, rows);
    if (!out.values.IsForged()) throw std::invalid_argument("no pixels with data there");
    out.x0 = box.x0;
    out.y0 = box.y0;
    return out;
}

std::vector<double> spectralLags(std::size_t n, double spacing) {
    std::vector<double> lag(n);
    for (std::size_t i = 0; i < n; ++i) lag[i] = (static_cast<double>(i) - static_cast<double>(n / 2)) * spacing;
    return lag;
}

SpectralSeries seriesSpectral(const std::vector<double>& samples, double spacing, const SpectralSpec& spec) {
    SpectralSeries s;
    if (samples.empty() || !(spacing > 0.0)) return s;
    dip::Image row = zeros(samples.size(), 1);
    std::copy(samples.begin(), samples.end(), values(row));
    const SpectralEstimate e = estimate(samples.size(), 1, spec, std::numeric_limits<std::size_t>::max() / 4,
                                        [&](std::size_t, std::size_t) { return row; });
    if (!e.values.IsForged()) return s;
    const std::size_t n = e.values.Size(0);
    const bool psd = spec.quantity == SpectralQuantity::Psd;
    s.axis = psd ? fftFrequencies(n, spacing) : spectralLags(n, spacing);
    const auto* v = static_cast<const double*>(e.values.Origin());
    s.values.assign(v, v + n);
    if (psd)   // per cycle per unit, not per sample
        for (double& x : s.values) x *= spacing;
    s.segments = e.segments;
    return s;
}

} // namespace fv
