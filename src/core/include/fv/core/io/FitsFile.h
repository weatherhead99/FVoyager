#pragma once

#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv::io {

enum class FitsHduKind { Image, AsciiTable, BinaryTable };

/// Summary of one HDU, gathered when the file is opened.
struct FV_CORE_EXPORT FitsHduInfo {
    int index = 0;                  ///< 0-based (0 = primary HDU)
    FitsHduKind kind = FitsHduKind::Image;
    std::string extName;            ///< EXTNAME, if present
    int bitpix = 0;                 ///< Stored BITPIX (images only)
    int equivBitpix = 0;            ///< BITPIX after BSCALE/BZERO (images only)
    std::vector<long long> axes;    ///< NAXISn (images only)
    bool compressed = false;        ///< Tile-compressed image (fpack)

    bool hasImageData() const;
    /// Pixel type after scaling, e.g. "uint16", "float32"; empty for tables.
    std::string pixelTypeName() const;
    /// e.g. "[1] SCI  6144 x 6160  uint16  (compressed)"
    std::string describe() const;
};

class FV_CORE_EXPORT FitsError : public std::runtime_error {
public:
    FitsError(const std::string& message, int status) : std::runtime_error(message), status_(status) {}
    int status() const noexcept { return status_; }

private:
    int status_;
};

/// Read-only FITS file, a thin RAII wrapper around CFITSIO. Accepts
/// anything fits_open_file does, including gzip-compressed files and
/// tile-compressed (fpack) images. Not thread-safe: use one FitsFile per
/// thread.
class FV_CORE_EXPORT FitsFile {
public:
    /// Opens the file and scans its HDUs. Throws FitsError.
    static FitsFile open(const std::string& path);

    FitsFile(FitsFile&&) noexcept;
    FitsFile& operator=(FitsFile&&) noexcept;
    ~FitsFile();

    const std::string& path() const;
    const std::vector<FitsHduInfo>& hdus() const;

    /// The HDU to show by default: the first image HDU with at least two
    /// non-empty axes, else the first with any image data. -1 if none.
    int defaultImageHdu() const;

    /// Header of an HDU. For compressed images this is the header of the
    /// uncompressed image, as fpack/funpack would show it.
    Metadata readHeader(int hdu);

    /// Reads an image HDU into a dip::Image of the matching native type
    /// (BSCALE/BZERO applied: unsigned 16/32-bit stay integer, other
    /// scaled data become float). Throws FitsError.
    std::shared_ptr<ImageDocument> readImage(int hdu);

private:
    struct Impl;
    explicit FitsFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Translates the binary-table header of a tile-compressed image into the
/// header of the original image (FITS standard §10): ZBITPIX -> BITPIX,
/// ZNAXISn -> NAXISn, …; table and compression keywords are dropped and the
/// mandatory keywords put first. Independent of keyword order in the input.
FV_CORE_EXPORT Metadata uncompressedImageHeader(const Metadata& tableHeader);

/// Convenience: open `path` and read `hdu` (or the default image HDU if -1).
FV_CORE_EXPORT std::shared_ptr<ImageDocument> loadFits(const std::string& path, int hdu = -1);

} // namespace fv::io
