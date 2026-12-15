#pragma once
// NumPy .npy files (numpy.save): one array, read through the remote API's
// ArrayCodec so a saved array looks exactly as it does when sent with
// fv.show(): the last numpy axis is x, row 0 is the bottom image row
// (origin='lower'), and further axes are planes.
//
// Format: https://numpy.org/doc/stable/reference/generated/numpy.lib.format.html
// (versions 1.0, 2.0 and 3.0; plain dtypes only, no structured or object
// arrays).

#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv::io {

class FV_CORE_EXPORT NpyError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// The header of a .npy file.
struct FV_CORE_EXPORT NpyHeader {
    int majorVersion = 0;
    int minorVersion = 0;
    std::string descr;                  ///< numpy typestr, e.g. "<f8"
    bool fortranOrder = false;
    std::vector<std::uint64_t> shape;   ///< numpy order (slowest axis first)
    std::size_t dataOffset = 0;         ///< bytes from the start of the file
};

/// Parses the start of a .npy file (magic, version, header dict). `size`
/// may cover just the header; the data are not needed. Throws NpyError.
FV_CORE_EXPORT NpyHeader parseNpyHeader(const void* data, std::size_t size);

class FV_CORE_EXPORT NpyFile : public ImageFile {
public:
    /// True if the file starts with the .npy magic string.
    static bool isNpy(const std::string& path);

    /// Opens the file and reads its header (not yet the data). Throws NpyError.
    static NpyFile open(const std::string& path);

    NpyFile(NpyFile&&) noexcept;
    NpyFile& operator=(NpyFile&&) noexcept;
    ~NpyFile() override;

    const std::string& path() const override;
    std::string formatName() const override { return "NumPy"; }
    /// A single entry: the array.
    const std::vector<ImageFileEntry>& hdus() const override;

    /// The array's description (format version, dtype, shape, order).
    Metadata readHeader(int hdu) override;
    /// Reads the array in its native type (bool, integers, float32/64,
    /// complex64/128). Throws NpyError.
    std::shared_ptr<ImageDocument> readImage(int hdu) override;

    const NpyHeader& header() const;

private:
    struct Impl;
    explicit NpyFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::io
