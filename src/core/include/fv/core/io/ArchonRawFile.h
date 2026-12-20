#pragma once
// Frames the Archon GUI saves as .raw: the frame buffer as it is, with no
// header. Checked on sample files: the same pixels and row order as the
// GUI's FITS files (the buffer's first line is FITS row 1, our row 0),
// little-endian unsigned 16-bit pixels, or 32-bit words for HDR frames
// (SAMPLEMODE = 1). The size is only in the file name, name_WxH_N.raw (N
// the frame number), and the bit depth follows from the file size. The
// Archon plugin splits such a frame into taps as it does the FITS file.
//
// Not read here: the GUI's raw ADC captures (*_raw.raw, RAWSAMPLES x lines
// of 16-bit samples), whose size is not in the name.

#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fv::io {

class FV_CORE_EXPORT ArchonRawError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// What the name of a .raw frame says.
struct FV_CORE_EXPORT ArchonRawName {
    std::string stem;                 ///< the part before _WxH
    long long width = 0;
    long long height = 0;
    std::optional<long long> frame;   ///< N of _N, if there
};

/// Parses a file name (not a path) of the form name_WxH_N.raw or
/// name_WxH.raw, the extension in any case. nullopt if it does not match.
FV_CORE_EXPORT std::optional<ArchonRawName> parseArchonRawName(std::string_view fileName);

class FV_CORE_EXPORT ArchonRawFile : public ImageFile {
public:
    /// True if the path ends in .raw (any case): such files are Archon
    /// frames or nothing we can read, so open() gives the reason.
    static bool hasRawExtension(const std::string& path);

    /// Checks the name and the file size (W x H x 2 or x 4 bytes); the
    /// pixels are read by readImage. Throws ArchonRawError.
    static ArchonRawFile open(const std::string& path);

    ArchonRawFile(ArchonRawFile&&) noexcept;
    ArchonRawFile& operator=(ArchonRawFile&&) noexcept;
    ~ArchonRawFile() override;

    const std::string& path() const override;
    std::string formatName() const override { return "Archon raw"; }
    /// A single entry: the frame.
    const std::vector<ImageFileEntry>& hdus() const override;

    /// A made-up header: the size, bit depth and frame number from the name.
    Metadata readHeader(int hdu) override;
    /// Reads the frame as uint16 or uint32. Throws ArchonRawError.
    std::shared_ptr<ImageDocument> readImage(int hdu) override;

    const ArchonRawName& name() const;
    int bitsPerPixel() const;

private:
    struct Impl;
    explicit ArchonRawFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::io
