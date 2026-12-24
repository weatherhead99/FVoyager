#pragma once
// A file the viewer can open: one or more entries (FITS HDUs, arrays of a
// NumPy file, ...), some of which hold images. The window, the HDU list and
// mosaics work through this interface, so they do not care about the format.

#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/core/Table.h"
#include "fv/core/export.h"

#include <optional>
#include <memory>
#include <string>
#include <vector>

namespace fv::io {

/// Other: an entry of a non-FITS format that holds no image (an HDF5
/// string dataset, a MATLAB cell array, ...); kindName says what it is.
enum class FitsHduKind { Image, AsciiTable, BinaryTable, Other };

/// Summary of one entry, gathered when the file is opened. Named after FITS
/// HDUs, the richest case; other formats fill in the fields that apply
/// (kind Image, extName, axes, pixelType).
struct FV_CORE_EXPORT FitsHduInfo {
    int index = 0;                  ///< 0-based (0 = primary HDU)
    FitsHduKind kind = FitsHduKind::Image;
    std::string extName;            ///< EXTNAME / array name / HDF5 dataset path, if any
    int bitpix = 0;                 ///< Stored BITPIX (FITS images only)
    int equivBitpix = 0;            ///< BITPIX after BSCALE/BZERO (FITS images only)
    std::vector<long long> axes;    ///< NAXISn order: x first (images only)
    bool compressed = false;        ///< Tile-compressed image (fpack)
    std::string pixelType;          ///< Non-FITS formats: e.g. "float32"; overrides equivBitpix
    std::string kindName;           ///< Non-FITS formats: e.g. "dataset", "string"; shown as the kind
    long long tableRows = -1;       ///< Tables (ImageFile::openTable works): rows; -1 if not a table
    int tableColumns = 0;           ///< Tables: columns
    /// The entry this one is inside (an HDF5 group), -1 at the top. Entries
    /// come in tree order: a group before what it holds. FITS: always -1.
    int parent = -1;

    bool hasImageData() const;
    /// The entry can be read as a table (ImageFile::openTable).
    bool isTable() const { return tableRows >= 0; }
    /// Pixel type after scaling, e.g. "uint16", "float32"; empty for tables.
    std::string pixelTypeName() const;
    /// e.g. "[1] SCI  6144 x 6160  uint16  (compressed)"
    std::string describe() const;
};

using ImageFileEntry = FitsHduInfo;

class FV_CORE_EXPORT ImageFile {
public:
    virtual ~ImageFile();

    virtual const std::string& path() const = 0;
    /// Short format name for messages, e.g. "FITS", "NumPy".
    virtual std::string formatName() const = 0;
    virtual const std::vector<ImageFileEntry>& hdus() const = 0;

    /// Header / attributes of an entry, shown in the header dock.
    virtual Metadata readHeader(int hdu) = 0;
    /// Reads an image entry in its native pixel type. Throws std::runtime_error
    /// (or a subclass) when it cannot.
    virtual std::shared_ptr<ImageDocument> readImage(int hdu) = 0;
    /// Opens a table entry (isTable()) for reading. The reader has its own
    /// file handle and may outlive this object. The default throws: the
    /// format has no tables. Throws std::runtime_error (or a subclass).
    virtual std::unique_ptr<TableReader> openTable(int hdu) const;

    /// Whether readRegion() reads this image entry in parts, from disk
    /// (docs/DESIGN.md, milestone 7, step 4). False by default, and for
    /// files a library unpacks whole (gzip).
    virtual bool canReadRegion(int hdu) const;
    /// Reads pixels (x0 + i·step, y0 + j·step) of `plane` (0 for 2-D
    /// images; the higher axes flattened, x fastest), for x0 ≤ x < x0 + w
    /// and y0 ≤ y < y0 + h, into `out` as float: ceil(w/step) ×
    /// ceil(h/step) values, row-major. Blank and non-finite pixels are
    /// NaN; scaling (BSCALE/BZERO) is applied. The rect must lie inside
    /// the image. Throws std::runtime_error (or a subclass); the default
    /// throws as canReadRegion() is false.
    virtual void readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                            std::size_t step, float* out);

    /// The entry to show by default: the first image with at least two
    /// non-empty axes, else the first with any image data. -1 if none.
    int defaultImageHdu() const;
    /// The first table entry, -1 if none.
    int firstTableHdu() const;
    /// The entry called `name` (its extName: a FITS EXTNAME, an HDF5 path
    /// such as "/exposure/ccd5"; exact first, then ignoring case), -1 if
    /// none. With several (FITS EXTVER), the first.
    int findHdu(const std::string& name) const;

protected:
    ImageFile() = default;
    ImageFile(const ImageFile&) = default;
    ImageFile(ImageFile&&) noexcept = default;
    ImageFile& operator=(const ImageFile&) = default;
    ImageFile& operator=(ImageFile&&) noexcept = default;
};

/// Opens `path` with the reader matching its contents (magic bytes, not the
/// extension): NumPy .npy, HDF5 (including MATLAB v7.3 MAT-files), else
/// FITS (which also covers gzip- and tile-compressed FITS). Older MAT-files
/// are refused with a message saying how to re-save them. Archon GUI .raw
/// frames have no magic bytes: any file ending in .raw goes to that reader,
/// which checks the size in its name against the file size. Throws the
/// reader's error type.
FV_CORE_EXPORT std::unique_ptr<ImageFile> openImageFile(const std::string& path);

/// A file name with one entry picked in brackets, as ds9 and ginga take it:
/// "flat.fits[0]" (by index), "flat.fits[AMPE]" (by EXTNAME, quotes
/// allowed), "run.h5[/entry/data]" (an HDF5 path).
struct EntrySpec {
    std::string path;
    std::optional<int> hdu;   ///< by index
    std::string name;         ///< or by name; neither: no entry given
    bool picked() const { return hdu.has_value() || !name.empty(); }
};

/// Splits a trailing "[entry]" off `text` (no check against the disk);
/// without one, or with "[]", the path is the whole text.
FV_CORE_EXPORT EntrySpec splitEntrySuffix(const std::string& text);

/// As splitEntrySuffix, but only when `text` is not itself an existing
/// file, so a file whose name ends in brackets still opens.
FV_CORE_EXPORT EntrySpec parseEntrySpec(const std::string& text);

} // namespace fv::io
