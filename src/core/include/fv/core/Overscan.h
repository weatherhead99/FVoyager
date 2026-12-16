#pragma once
// Overscan (bias) subtraction for CCD images: estimate the bias level from
// an overscan region (a header BIASSEC or an ROI) and subtract it from the
// whole image as a constant, per row/column, or as a smooth Chebyshev
// polynomial along the readout direction. No GUI dependency.

#include "fv/core/Geometry.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace fv {

/// How the bias is modelled from the overscan pixels.
enum class OverscanMethod {
    Constant,     ///< one value: the statistic of all overscan pixels
    PerLine,      ///< one value per row (or column): the statistic of that line's overscan pixels
    Polynomial,   ///< a Chebyshev polynomial fitted to the per-line values
};

enum class OverscanStatistic { Median, Mean };

/// Which way the model varies. A serial overscan (extra columns beside the
/// data) gives one value per row; a parallel overscan (extra rows above or
/// below the data) one value per column. Auto: per row if the overscan is
/// taller than wide, otherwise per column.
enum class OverscanAxis { Auto, Rows, Columns };

FV_CORE_EXPORT const char* overscanMethodName(OverscanMethod m);        ///< "constant", "line", "polynomial"
FV_CORE_EXPORT std::optional<OverscanMethod> overscanMethodFromName(const std::string& name);
FV_CORE_EXPORT const char* overscanStatisticName(OverscanStatistic s);  ///< "median", "mean"
FV_CORE_EXPORT std::optional<OverscanStatistic> overscanStatisticFromName(const std::string& name);
FV_CORE_EXPORT const char* overscanAxisName(OverscanAxis a);            ///< "auto", "rows", "columns"
FV_CORE_EXPORT std::optional<OverscanAxis> overscanAxisFromName(const std::string& name);

struct OverscanOptions {
    OverscanMethod method = OverscanMethod::PerLine;
    OverscanStatistic statistic = OverscanStatistic::Median;
    OverscanAxis axis = OverscanAxis::Auto;
    /// Overscan pixels to ignore at the start of each line, counted from the
    /// edge next to the data (where charge-transfer-inefficiency trails
    /// from the data spill into the overscan): columns for a per-row model,
    /// rows for a per-column one.
    int skip = 0;
    int order = 3;              ///< polynomial degree (Polynomial)
    double clipSigma = 3.0;     ///< reject lines this many robust sigmas off the fit; 0: none (Polynomial)
    int clipIterations = 5;
};

/// The bias model for one image plane.
struct FV_CORE_EXPORT OverscanModel {
    bool perRow = true;              ///< true: varies along y (one value per row); false: along x
    PixelRect region;                ///< overscan pixels as given (clipped to the image)
    PixelRect used;                  ///< after skipping; the pixels the estimate comes from
    std::size_t pixelsUsed = 0;      ///< valid pixels in `used`
    double level = 0.0;              ///< the mean of `model` over the overscan's lines (Constant: the value)

    /// Per line of the overscan (rows used.y0..y1 if perRow, else columns
    /// used.x0..x1): the line index and its statistic (NaN without valid
    /// pixels); for Constant too, to show how flat the overscan is.
    std::vector<double> lines;
    std::vector<double> measured;
    std::vector<bool> rejected;      ///< Polynomial: lines left out of the final fit

    /// The value subtracted, per image row (perRow) or column. PerLine:
    /// lines without a value are interpolated between their neighbours and
    /// lines beyond the overscan take the nearest end's value; Polynomial:
    /// the polynomial everywhere (extrapolated beyond the overscan).
    std::vector<double> model;

    std::vector<double> coefficients;   ///< Polynomial: Chebyshev T0..Tn on lines mapped to [-1, 1]
    double domainMin = 0.0;             ///< line index mapped to -1 …
    double domainMax = 0.0;             ///< … and to +1
    double rms = 0.0;                   ///< of measured - model over the lines kept

    /// The value subtracted at pixel (x, y).
    double at(std::size_t x, std::size_t y) const;
};

/// Fits the bias model to `overscan` of `plane`. `data` (e.g. DATASEC) tells
/// which side of the overscan the data is on, for `skip`; without it, the
/// side towards the image centre. NaN and BLANK pixels are ignored. Throws
/// std::invalid_argument for an empty region, a skip that leaves nothing,
/// or no valid pixels.
FV_CORE_EXPORT OverscanModel fitOverscan(const PlaneView& plane, PixelRect overscan,
                                         const std::optional<PixelRect>& data, const OverscanOptions& options);

/// `plane` minus the model: SFLOAT for 8- and 16-bit integer and SFLOAT
/// input, DFLOAT otherwise; NaN where the input has no data. Sizes {width, height}.
FV_CORE_EXPORT dip::Image subtractOverscan(const PlaneView& plane, const OverscanModel& model);

/// Chebyshev series sum_k c[k] T_k(t), t in [-1, 1].
FV_CORE_EXPORT double chebyshevValue(const std::vector<double>& c, double t);

/// Least-squares Chebyshev fit of degree `order` (lowered to fit the number
/// of points) to (t, y), t in [-1, 1]. Empty for no points.
FV_CORE_EXPORT std::vector<double> chebyshevFit(const std::vector<double>& t, const std::vector<double>& y, int order);

} // namespace fv
