#pragma once
// HDF5 files, including MATLAB v7.3 MAT-files (HDF5 behind a 512-byte
// user block). Every dataset is one entry, named by its path ("/entry/data");
// numeric datasets are images, the rest (strings, references, compound
// records, ...) are listed with their attributes but hold no image.
//
// Orientation, as for NumPy files and fv.show(): the last HDF5 dimension
// (the fastest varying) is x, row 0 is the bottom image row, and leading
// dimensions are planes. MATLAB stores arrays column-major, so its HDF5
// dimensions are reversed; MATLAB variables are shown as imagesc(A) shows
// them instead: columns along x, row 1 at the top, pages as planes.
//
// Not thread-safe (nor is the HDF5 library unless built thread-safe).

#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv::io {

class FV_CORE_EXPORT Hdf5Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// The descriptive text at the start of a MAT-file ("MATLAB 7.3 MAT-file,
/// Platform: ..."), or empty if `path` does not start like one.
FV_CORE_EXPORT std::string matFileHeaderText(const std::string& path);

class FV_CORE_EXPORT Hdf5File : public ImageFile {
public:
    /// True if the file carries the HDF5 signature (at offset 0, or after a
    /// user block at 512, 1024, 2048, ... bytes).
    static bool isHdf5(const std::string& path);

    /// Opens the file and lists its datasets. Throws Hdf5Error.
    static Hdf5File open(const std::string& path);

    Hdf5File(Hdf5File&&) noexcept;
    Hdf5File& operator=(Hdf5File&&) noexcept;
    ~Hdf5File() override;

    const std::string& path() const override;
    /// "MATLAB" for MAT-files, else "HDF5".
    std::string formatName() const override;
    bool isMatlab() const;
    const std::vector<ImageFileEntry>& hdus() const override;

    /// Dataset description (path, type, shape, layout, filters) followed by
    /// its attributes. Throws Hdf5Error.
    Metadata readHeader(int hdu) override;
    /// Reads a numeric dataset in its native type (bool, integers, float32/64,
    /// complex). A numeric "_FillValue" attribute becomes the blank value.
    /// Throws Hdf5Error.
    std::shared_ptr<ImageDocument> readImage(int hdu) override;
    /// Compound datasets (h5py structured arrays, PyTables/pandas tables,
    /// astropy tables) of any rank, flattened to rows; members are columns,
    /// nested compounds flattened as "outer.inner", array members as array
    /// cells, enums by name. 1-D string datasets are one-column tables.
    /// Not for MATLAB files. Throws Hdf5Error.
    std::unique_ptr<TableReader> openTable(int hdu) const override;
    /// Numeric datasets of plain HDF5 files (not MATLAB's, which are
    /// transposed): a hyperslab, with the stride, converted by HDF5.
    bool canReadRegion(int hdu) const override;
    void readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                    std::size_t step, float* out) override;

private:
    struct Impl;
    explicit Hdf5File(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::io
