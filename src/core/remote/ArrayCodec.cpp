#include "fv/core/remote/ArrayCodec.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace fv::remote {

namespace {

constexpr std::size_t kMaxDims = 8;

bool nativeLittle() { return std::endian::native == std::endian::little; }

struct TypeInfo {
    dip::DataType type;
    bool swap = false;   ///< buffer byte order differs from native
};

TypeInfo parseTypestr(const std::string& s) {
    if (s.size() < 3) throw ArrayError("bad dtype '" + s + "'");
    const char order = s[0];
    const char kind = s[1];
    std::size_t bytes = 0;
    try {
        std::size_t used = 0;
        bytes = std::stoul(s.substr(2), &used);
        if (used != s.size() - 2) throw ArrayError("bad dtype '" + s + "'");
    } catch (const std::logic_error&) {
        throw ArrayError("bad dtype '" + s + "'");
    }

    dip::DataType type;
    switch (kind) {
    case 'b':
        if (bytes != 1) throw ArrayError("unsupported dtype '" + s + "'");
        type = dip::DT_BIN;
        break;
    case 'u':
        switch (bytes) {
        case 1: type = dip::DT_UINT8; break;
        case 2: type = dip::DT_UINT16; break;
        case 4: type = dip::DT_UINT32; break;
        case 8: type = dip::DT_UINT64; break;
        default: throw ArrayError("unsupported dtype '" + s + "'");
        }
        break;
    case 'i':
        switch (bytes) {
        case 1: type = dip::DT_SINT8; break;
        case 2: type = dip::DT_SINT16; break;
        case 4: type = dip::DT_SINT32; break;
        case 8: type = dip::DT_SINT64; break;
        default: throw ArrayError("unsupported dtype '" + s + "'");
        }
        break;
    case 'f':
        switch (bytes) {
        case 4: type = dip::DT_SFLOAT; break;
        case 8: type = dip::DT_DFLOAT; break;
        default: throw ArrayError("unsupported dtype '" + s + "' (float16/float128 are not supported)");
        }
        break;
    case 'c':
        switch (bytes) {
        case 8: type = dip::DT_SCOMPLEX; break;
        case 16: type = dip::DT_DCOMPLEX; break;
        default: throw ArrayError("unsupported dtype '" + s + "'");
        }
        break;
    default:
        throw ArrayError("unsupported dtype '" + s + "'");
    }

    bool swap = false;
    switch (order) {
    case '|':
    case '=': break;
    case '<': swap = !nativeLittle(); break;
    case '>': swap = nativeLittle(); break;
    default: throw ArrayError("bad byte order in dtype '" + s + "'");
    }
    if (bytes == 1) swap = false;
    return {type, swap};
}

// Size of one byte-swappable unit: the component of a complex value.
std::size_t swapUnit(dip::DataType type) {
    return type.IsComplex() ? type.SizeOf() / 2 : type.SizeOf();
}

void byteSwap(std::byte* p, std::size_t bytes, std::size_t unit) {
    if (unit <= 1) return;
    for (std::size_t i = 0; i + unit <= bytes; i += unit) std::reverse(p + i, p + i + unit);
}

std::uint64_t checkedMul(std::uint64_t a, std::uint64_t b) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) throw ArrayError("array size overflows");
    return a * b;
}

} // namespace

dip::DataType dataTypeFromTypestr(const std::string& typestr) {
    return parseTypestr(typestr).type;
}

std::string typestrFromDataType(dip::DataType type) {
    const char order = nativeLittle() ? '<' : '>';
    const std::string bytes = std::to_string(type.SizeOf());
    if (type == dip::DT_BIN) return "|b1";
    if (type == dip::DT_UINT8) return "|u1";
    if (type == dip::DT_SINT8) return "|i1";
    if (type.IsUnsigned()) return order + std::string("u") + bytes;
    if (type.IsSigned() && type.IsInteger()) return order + std::string("i") + bytes;
    if (type.IsComplex()) return order + std::string("c") + bytes;
    if (type.IsFloat()) return order + std::string("f") + bytes;
    throw ArrayError(std::string("no numpy dtype for DIPlib type ") + type.Name());
}

dip::Image decodeArray(const ArraySpec& spec, std::shared_ptr<void> owner, const void* data, std::size_t size) {
    const TypeInfo info = parseTypestr(spec.dtype);
    const std::size_t item = info.type.SizeOf();
    const std::size_t nd = spec.shape.size();
    if (nd == 0) throw ArrayError("array has no dimensions");
    if (nd > kMaxDims) throw ArrayError("array has more than " + std::to_string(kMaxDims) + " dimensions");
    if (!spec.strides.empty() && spec.strides.size() != nd)
        throw ArrayError("strides and shape have different lengths");

    std::uint64_t count = 1;
    for (std::uint64_t n : spec.shape) {
        if (n == 0) throw ArrayError("array is empty");
        count = checkedMul(count, n);
    }
    checkedMul(count, item);

    // Byte strides in numpy order; C-contiguous when not given.
    std::vector<std::int64_t> strides(nd);
    if (spec.strides.empty()) {
        std::int64_t s = static_cast<std::int64_t>(item);
        for (std::size_t i = nd; i-- > 0;) {
            strides[i] = s;
            s *= static_cast<std::int64_t>(spec.shape[i]);
        }
    } else {
        strides = spec.strides;
    }

    // Extent reached from element [0, ..., 0]; every stride a whole number of items.
    std::int64_t lowest = 0, highest = 0;
    for (std::size_t i = 0; i < nd; ++i) {
        if (strides[i] % static_cast<std::int64_t>(item) != 0)
            throw ArrayError("stride is not a multiple of the item size");
        if (spec.shape[i] > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            throw ArrayError("array size overflows");
        const auto span = static_cast<std::int64_t>(spec.shape[i] - 1);
        if (strides[i] != 0 && span > std::numeric_limits<std::int64_t>::max() / std::abs(strides[i]))
            throw ArrayError("array size overflows");
        (strides[i] < 0 ? lowest : highest) += span * strides[i];
    }
    const std::uint64_t needed = static_cast<std::uint64_t>(highest - lowest) + item;
    if (size < needed)
        throw ArrayError("buffer too small: " + std::to_string(size) + " bytes for an array needing " +
                         std::to_string(needed));

    // Copy to an aligned, native-order staging buffer when the input is
    // neither (also for the copying overload: never alias caller memory).
    const auto* base = static_cast<const std::byte*>(data);
    const std::size_t align = swapUnit(info.type);
    const bool aligned = reinterpret_cast<std::uintptr_t>(base) % align == 0;
    std::shared_ptr<void> segment = std::move(owner);
    std::byte* start = const_cast<std::byte*>(base);
    if (!segment || info.swap || !aligned) {
        auto staging = std::shared_ptr<std::byte[]>(new std::byte[needed]);
        std::memcpy(staging.get(), base, needed);
        if (info.swap) byteSwap(staging.get(), needed, swapUnit(info.type));
        start = staging.get();
        segment = std::shared_ptr<void>(staging, staging.get());
    }

    // dip dims are numpy axes reversed; strides in samples.
    dip::UnsignedArray sizes(nd);
    dip::IntegerArray dipStrides(nd);
    for (std::size_t i = 0; i < nd; ++i) {
        sizes[i] = static_cast<dip::uint>(spec.shape[nd - 1 - i]);
        dipStrides[i] = static_cast<dip::sint>(strides[nd - 1 - i] / static_cast<std::int64_t>(item));
    }
    void* origin = start - lowest;
    dip::Image view(dip::DataSegment(segment), origin, info.type, sizes, dipStrides);
    if (spec.origin == Origin::Upper && nd >= 2) {
        dip::BooleanArray flip(nd, false);
        flip[1] = true;
        view.Mirror(flip);
    }
    if (view.HasNormalStrides()) return view;

    dip::Image out(view.Sizes(), 1, view.DataType());
    out.Copy(view);
    return out;
}

dip::Image decodeArray(const ArraySpec& spec, const void* data, std::size_t size) {
    return decodeArray(spec, nullptr, data, size);
}

EncodedArray encodeArray(const dip::Image& image, Origin origin) {
    if (!image.IsForged()) throw ArrayError("image has no data");
    if (image.TensorElements() != 1) throw ArrayError("multi-channel images are not supported yet");
    if (image.Dimensionality() == 0) throw ArrayError("image has no dimensions");

    EncodedArray out;
    out.spec.dtype = typestrFromDataType(image.DataType());
    out.spec.origin = origin;

    dip::Image view = image;
    if (origin == Origin::Upper && view.Dimensionality() >= 2) {
        dip::BooleanArray flip(view.Dimensionality(), false);
        flip[1] = true;
        view.Mirror(flip);
    }
    if (view.HasNormalStrides()) {
        out.image = view;
    } else {
        out.image = dip::Image(view.Sizes(), 1, view.DataType());
        out.image.Copy(view);
    }
    const dip::UnsignedArray& sizes = out.image.Sizes();
    for (std::size_t i = sizes.size(); i-- > 0;) out.spec.shape.push_back(sizes[i]);
    return out;
}

} // namespace fv::remote
