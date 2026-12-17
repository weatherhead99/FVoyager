#pragma once

#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <optional>
#include <vector>

namespace fv {

class ImageDocument;

/// Non-owning view of one 2-D plane of an image, in its native pixel type.
/// Strides are in samples. Row y = 0 is the first row in memory, which for
/// FITS is the bottom of the image. The owning dip::Image must outlive it.
///
/// Hidden visibility, matching dip::DataType (DIP_NO_EXPORT): the struct is
/// plain data with inline members, so nothing needs exporting, and GCC warns
/// if a default-visibility type has a hidden-visibility field.
struct FV_CORE_NO_EXPORT PlaneView {
    const void* data = nullptr;
    dip::DataType type;
    std::size_t width = 0;
    std::size_t height = 0;
    std::ptrdiff_t strideX = 0;
    std::ptrdiff_t strideY = 0;
    std::optional<double> blank;   ///< Pixel value meaning "no data"

    bool valid() const { return data != nullptr && width > 0 && height > 0; }
    std::size_t pixelCount() const { return width * height; }
};

/// View of plane `plane` (0-based, dimensions 3..N flattened) of the
/// document's display image. Throws for non-scalar images or out-of-range
/// planes.
FV_CORE_EXPORT PlaneView planeView(const ImageDocument& doc, std::size_t plane = 0);

/// The w × h part of `view` starting at pixel (x0, y0), clamped to the view.
FV_CORE_EXPORT PlaneView cropView(const PlaneView& view, std::size_t x0, std::size_t y0, std::size_t w,
                                  std::size_t h);

/// Every `factor`-th pixel in x and y, from (0, 0): a decimated pyramid
/// level (factor 2^n for level n) as a view of the same data, no copy.
/// Unlike the mean levels it keeps the distribution of pixel values (noise
/// spread, hot pixels), so it is what histograms are sampled from.
FV_CORE_EXPORT PlaneView decimatedView(const PlaneView& view, std::size_t factor);

/// Decimated views of several planes with one power-of-two factor, the
/// smallest that brings them to at most `maxPixels` pixels together (1,
/// i.e. the views themselves, when they already fit). `factor` receives it.
FV_CORE_EXPORT std::vector<PlaneView> sampledViews(const std::vector<PlaneView>& views, std::size_t maxPixels,
                                                   std::size_t* factor = nullptr);

/// Pixel value as double, or nullopt if out of range or no data (NaN/blank).
FV_CORE_EXPORT std::optional<double> sampleAt(const PlaneView& view, std::size_t x, std::size_t y);

} // namespace fv
