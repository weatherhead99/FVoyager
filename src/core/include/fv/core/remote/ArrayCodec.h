#pragma once
// Raw array encoding of the remote API (docs/DESIGN.md §8): numpy-style
// descriptions (typestr, shape, strides) of byte buffers <-> dip::Image.
//
// Axis convention: a numpy array of shape (rows, columns) in C order maps to
// a dip::Image of sizes {columns, rows}: the last numpy axis is DIPlib
// dimension 0 (x). Higher dimensions follow the same reversal, so shape
// (planes, rows, columns) becomes {columns, rows, planes}.
//
// Origin: with Origin::Lower (FITS and matplotlib origin='lower') array row 0
// is the bottom image row, i.e. DIPlib y = 0, as everywhere else in
// FVoyager. Origin::Upper (most image libraries) flips the rows.

#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv::remote {

enum class Origin { Lower, Upper };

/// numpy-style description of one buffer.
struct ArraySpec {
    std::string dtype;                  ///< numpy typestr, e.g. "<u2", ">f4", "|u1", "|b1", "<c8"
    std::vector<std::uint64_t> shape;   ///< numpy order (slowest axis first)
    std::vector<std::int64_t> strides;  ///< bytes, numpy order; empty = C-contiguous
    Origin origin = Origin::Lower;
};

/// Malformed or unsupported array description or buffer.
class FV_CORE_EXPORT ArrayError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// DIPlib type for a numpy typestr (byte order ignored); throws ArrayError.
FV_CORE_EXPORT dip::DataType dataTypeFromTypestr(const std::string& typestr);
/// numpy typestr in native byte order for a DIPlib type; throws ArrayError.
FV_CORE_EXPORT std::string typestrFromDataType(dip::DataType type);

/// Builds a scalar dip::Image with normal strides from a buffer. The buffer
/// starts at the lowest-addressed element (for negative strides, element
/// [0, ..., 0] lies further in). When the buffer already is native-endian,
/// aligned, C-contiguous and Origin::Lower, the image shares it and `owner`
/// keeps it alive; otherwise the pixels are copied (and byte-swapped).
FV_CORE_EXPORT dip::Image decodeArray(const ArraySpec& spec, std::shared_ptr<void> owner, const void* data,
                                      std::size_t size);
/// Always copies.
FV_CORE_EXPORT dip::Image decodeArray(const ArraySpec& spec, const void* data, std::size_t size);

/// An image ready to send: C-contiguous, native byte order. `image` shares
/// the source pixels when possible, so keep it alive while `data()` is used.
struct FV_CORE_EXPORT EncodedArray {
    ArraySpec spec;
    dip::Image image;

    const void* data() const { return image.Origin(); }
    std::size_t byteSize() const { return image.NumberOfPixels() * image.DataType().SizeOf(); }
};

/// Throws ArrayError for unforged or multi-channel (tensor) images.
FV_CORE_EXPORT EncodedArray encodeArray(const dip::Image& image, Origin origin = Origin::Lower);

} // namespace fv::remote
