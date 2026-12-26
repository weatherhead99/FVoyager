#pragma once
// Analyses of a frame whose pixels live on a server (docs/DESIGN.md §8,
// Headless server): the viewer has only tiles of remote layers, so the
// histogram, line profiles, cut-outs, power spectra and ROI statistics are
// computed where the pixels are. frameHistogram, lineProfile, frameRaster,
// frameSpectral and roiStats hand a frame with remote layers to its server;
// callers need not care.

#include "fv/core/Analysis.h"
#include "fv/core/Fourier.h"
#include "fv/core/Frame.h"
#include "fv/core/Roi.h"
#include "fv/core/export.h"

#include <memory>
#include <optional>

namespace fv {

/// Answers for frames of one target on a server. The frame passed is the
/// viewer's copy: its layers' visibility and crops (trims) apply. Failures
/// throw (std::runtime_error).
class FV_CORE_EXPORT FrameServer {
public:
    virtual ~FrameServer();
    virtual FrameHistogram histogram(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                                     const HistogramSpec& spec) = 0;
    virtual LineProfile profile(const Frame& frame, std::size_t plane, double x0, double y0, double x1, double y1,
                                double width, ProfileReduce reduce) = 0;
    virtual FrameRaster raster(const Frame& frame, std::size_t plane, const std::optional<Region>& area) = 0;
    /// The PSD or autocovariance (frameSpectral); nothing (the default) to
    /// have it computed here from raster(), strip by strip.
    virtual std::optional<SpectralEstimate> spectral(const Frame& frame, std::size_t plane,
                                                     const std::optional<Region>& area, const SpectralSpec& spec);
    virtual RoiStats stats(const Frame& frame, const Region& roi, std::size_t plane) = 0;
};

/// The server of the frame's remote layers, if it has any and they have
/// one (local layers mixed in are then left out); null otherwise.
FV_CORE_EXPORT std::shared_ptr<FrameServer> frameServer(const Frame& frame);

} // namespace fv
