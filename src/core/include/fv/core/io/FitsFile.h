#pragma once

#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv::io {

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
class FV_CORE_EXPORT FitsFile : public ImageFile {
public:
    /// Opens the file and scans its HDUs. Throws FitsError.
    static FitsFile open(const std::string& path);

    FitsFile(FitsFile&&) noexcept;
    FitsFile& operator=(FitsFile&&) noexcept;
    ~FitsFile() override;

    const std::string& path() const override;
    std::string formatName() const override { return "FITS"; }
    const std::vector<ImageFileEntry>& hdus() const override;

    /// Header of an HDU. For compressed images this is the header of the
    /// uncompressed image, as fpack/funpack would show it.
    Metadata readHeader(int hdu) override;

    /// Reads an image HDU into a dip::Image of the matching native type
    /// (BSCALE/BZERO applied: unsigned 16/32-bit stay integer, other
    /// scaled data become float). Throws FitsError.
    std::shared_ptr<ImageDocument> readImage(int hdu) override;

    /// ASCII and binary tables (not tile-compressed images): all column
    /// types, including bits (X), logicals, complex, string arrays,
    /// multi-dimensional cells (TDIMn) and variable-length arrays (P/Q).
    /// TSCALn/TZEROn are applied (unsigned conventions stay integer); TNULLn
    /// marks nulls. Throws FitsError.
    std::unique_ptr<TableReader> openTable(int hdu) const override;
    /// Images of files not gzip-compressed (tile-compressed ones too: only
    /// the tiles needed are unpacked).
    bool canReadRegion(int hdu) const override;
    void readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                    std::size_t step, float* out) override;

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
