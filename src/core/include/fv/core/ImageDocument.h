#pragma once

#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace fv {

/// Where an image came from, for display names and reloading.
struct Provenance {
    std::string path;      ///< File path, or remote channel name
    int hdu = -1;          ///< 0-based FITS HDU index, -1 if not applicable
    std::string hduName;   ///< EXTNAME / dataset path
};

/// An image plus everything known about it. The pixel data keeps its native
/// type (no conversion to float on load); see docs/DESIGN.md §3.
class FV_CORE_EXPORT ImageDocument {
public:
    explicit ImageDocument(dip::Image image, Metadata metadata = {}, Provenance provenance = {});

    /// The image as loaded (native type, N-dimensional).
    const dip::Image& image() const { return image_; }

    /// Real-valued image used for display: identical to image() (shared
    /// data) unless the image is complex, in which case it is the modulus.
    const dip::Image& displayImage() const { return display_; }

    /// Replaces the pixel data and bumps version().
    void setImage(dip::Image image);

    const Metadata& metadata() const { return metadata_; }
    Metadata& metadata() { return metadata_; }

    const Provenance& provenance() const { return provenance_; }

    /// Physical pixel value that marks "no data" (e.g. FITS BLANK after
    /// BSCALE/BZERO). NaN is always treated as no data for float images.
    std::optional<double> blankValue() const { return blank_; }
    void setBlankValue(std::optional<double> blank) { blank_ = blank; }

    /// Incremented on every data change; drives re-rendering and caches.
    std::uint64_t version() const { return version_; }

    std::size_t width() const;
    std::size_t height() const;
    /// Number of 2-D planes (product of the sizes of dimensions 3..N).
    std::size_t planeCount() const;

    /// Short name for titles, e.g. "image.fits[1] SCI".
    std::string displayName() const;

private:
    void updateDisplayImage();

    dip::Image image_;
    dip::Image display_;
    Metadata metadata_;
    Provenance provenance_;
    std::optional<double> blank_;
    std::uint64_t version_ = 1;
};

} // namespace fv
