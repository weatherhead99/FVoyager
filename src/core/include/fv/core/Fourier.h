#pragma once
// Fourier transforms of what a frame shows (an area of it, resampled onto
// the frame's pixel grid) and of 1-D series such as line profiles. No GUI
// dependency. Transforms are the standard, unnormalised DFT with zero
// frequency in the middle: index N/2 (integer division) along each axis, as
// dip::FourierTransform places it.

#include "fv/core/Frame.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace fv {

/// The pixels of the visible layers on `plane` on the frame's pixel grid
/// (pixel centres at integer frame coordinates) whose centres lie in `area`
/// (all of the frame if unset): a DFLOAT image, NaN where no layer shows a
/// valid pixel. Where layers overlap, the topmost (last) wins.
struct FV_CORE_EXPORT FrameRaster {
    dip::Image image;   ///< sizes {width, height}, x right and y up (row 0 at the bottom)
    long long x0 = 0;   ///< frame coordinates of pixel (0, 0)
    long long y0 = 0;
    std::size_t valid = 0;   ///< pixels with data
};
FV_CORE_EXPORT FrameRaster frameRaster(const Frame& frame, std::size_t plane,
                                       const std::optional<Region>& area = std::nullopt);

/// The pixel centres frameRaster covers: those of the visible layers' bounds
/// inside `area`; empty if none.
FV_CORE_EXPORT PixelRect rasterPixels(const Frame& frame, const std::optional<Region>& area = std::nullopt);

enum class FftWindow { None, Hann, Hamming };
FV_CORE_EXPORT const char* fftWindowName(FftWindow window);   ///< "none", "hann", "hamming"
FV_CORE_EXPORT std::optional<FftWindow> fftWindowFromName(const std::string& name);

struct FftOptions {
    bool subtractMean = true;          ///< remove the mean first (no spike at zero frequency)
    FftWindow window = FftWindow::None;
};

/// The 2-D transform of a real image. NaN pixels (no data) are replaced by
/// the mean of the others first. Returns a DCOMPLEX image of the same
/// sizes; frequency of pixel (i, j): ((i - w/2) / w, (j - h/2) / h) cycles
/// per pixel. Throws std::invalid_argument for an image without valid
/// pixels or larger than `maxPixels`.
FV_CORE_EXPORT dip::Image fft2D(const dip::Image& image, const FftOptions& options = {},
                                std::size_t maxPixels = 64ull << 20);

struct Spectrum1D {
    std::vector<double> frequency;   ///< cycles per unit of the sample spacing; increasing, 0 at index n/2
    std::vector<double> real;
    std::vector<double> imag;
};

/// The transform of equally spaced samples (`spacing` apart, > 0). NaN
/// samples are replaced by the mean of the others first. Empty without
/// valid samples.
FV_CORE_EXPORT Spectrum1D fft1D(const std::vector<double>& samples, double spacing, const FftOptions& options = {});

// --- power spectral density and autocorrelation ---------------------------------

enum class SpectralQuantity {
    /// Power spectral density: two-sided, in data units² per unit of
    /// frequency (per (cycle/pixel)² in 2-D), so that its sum times the
    /// frequency step is the variance (the mean square if the mean is kept).
    Psd,
    /// Autocovariance against lag, in data units²: the mean product of pairs
    /// of samples a lag apart, the variance at lag 0. Divided by that value it
    /// is the autocorrelation. It is the inverse transform of the zero-padded
    /// PSD (so opposite edges do not meet) over the same for the window and
    /// the samples with data, which undoes the taper of both. Lags reach half
    /// the segment; NaN where no pair has data.
    Autocovariance,
};
FV_CORE_EXPORT const char* spectralQuantityName(SpectralQuantity quantity);   ///< "psd", "autocovariance"
FV_CORE_EXPORT std::optional<SpectralQuantity> spectralQuantityFromName(const std::string& name);

/// Over segments: less noise for coarser frequencies.
enum class SpectralMethod {
    Periodogram,   ///< one, of everything
    Bartlett,   ///< segments side by side, without a window
    Welch,      ///< overlapping segments, each with the window
};
FV_CORE_EXPORT const char* spectralMethodName(SpectralMethod method);   ///< "periodogram", "bartlett", "welch"
FV_CORE_EXPORT std::optional<SpectralMethod> spectralMethodFromName(const std::string& name);

/// How the segments' power is combined at each frequency.
enum class SpectralAverage {
    Mean,
    /// Not raised by a few segments with something bright in them (a cosmic
    /// ray, a star). Scaled as SciPy does, so that noise gives the mean's
    /// level; a steady line comes out up to 1/ln 2 too high. Segments with
    /// data in less than half their pixels are left out.
    Median,
};
FV_CORE_EXPORT const char* spectralAverageName(SpectralAverage average);   ///< "mean", "median"
FV_CORE_EXPORT std::optional<SpectralAverage> spectralAverageFromName(const std::string& name);

struct FV_CORE_EXPORT SpectralSpec {
    static constexpr double kMaxOverlap = 0.95;

    SpectralQuantity quantity = SpectralQuantity::Psd;
    FftWindow window = FftWindow::None;   ///< not used by Bartlett's method
    bool subtractMean = true;             ///< each segment's own mean
    SpectralMethod method = SpectralMethod::Periodogram;
    SpectralAverage average = SpectralAverage::Mean;
    std::size_t segment = 256;            ///< samples along each axis (fewer along a shorter one); >= 2
    double overlap = 0.5;                 ///< of neighbouring segments (Welch), 0 to kMaxOverlap

    /// The window used: none for Bartlett's method.
    FftWindow usedWindow() const { return method == SpectralMethod::Bartlett ? FftWindow::None : window; }
};

/// A PSD or autocovariance, zero frequency or lag at index n/2 of each axis.
/// Segments start at the first pixel; what is left over at the far edges is
/// not used. Samples without data count for nothing: in a mean, segments
/// weigh by what they hold.
struct FV_CORE_NO_EXPORT SpectralEstimate {
    dip::Image values;          ///< DFLOAT, one segment's size {width, height}
    std::size_t segments = 0;   ///< averaged
    long long x0 = 0;           ///< frame coordinates of the first pixel used
    long long y0 = 0;
    std::size_t width = 0;      ///< of the area the segments cover
    std::size_t height = 0;
    std::size_t valid = 0;      ///< pixels with data in it
};

/// The estimate for what a frame shows in `area` (all of it if unset).
/// Averages read the area in strips, so it can be of any size (a median
/// keeps every segment's power: up to 1 GiB, or it throws); computed by
/// the server for a server's frame. Throws std::invalid_argument for a bad
/// spec, an area without data, or transforms over `maxPixels`.
FV_CORE_EXPORT SpectralEstimate frameSpectral(const Frame& frame, std::size_t plane,
                                              const std::optional<Region>& area, const SpectralSpec& spec,
                                              std::size_t maxPixels = 64ull << 20);

struct SpectralSeries {
    std::vector<double> axis;     ///< frequency (cycles per unit of the spacing) or lag (in its units), increasing
    std::vector<double> values;   ///< per cycle per unit for a PSD
    std::size_t segments = 0;
};

/// The same for equally spaced samples (`spacing` apart, > 0). Empty without
/// valid samples.
FV_CORE_EXPORT SpectralSeries seriesSpectral(const std::vector<double>& samples, double spacing,
                                             const SpectralSpec& spec);

/// Lags of an n-point autocovariance, zero at index n/2.
FV_CORE_EXPORT std::vector<double> spectralLags(std::size_t n, double spacing = 1.0);

/// Frequencies of an n-point transform with zero at index n/2.
FV_CORE_EXPORT std::vector<double> fftFrequencies(std::size_t n, double spacing = 1.0);

} // namespace fv
