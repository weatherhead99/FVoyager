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

/// Frequencies of an n-point transform with zero at index n/2.
FV_CORE_EXPORT std::vector<double> fftFrequencies(std::size_t n, double spacing = 1.0);

} // namespace fv
