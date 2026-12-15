#pragma once
// Internal helpers for typed access to a PlaneView. Not installed.

#include "fv/core/ImagePlane.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace fv::detail {

/// False for NaN/Inf (float types) and for the blank value.
template <typename T>
inline bool isValidSample(T v, const std::optional<double>& blank) {
    if constexpr (std::is_floating_point_v<T>) {
        if (!std::isfinite(v)) return false;
    }
    return !(blank && static_cast<double>(v) == *blank);
}

/// Calls f(const T* data) with T the plane's native sample type.
template <typename F>
decltype(auto) visitPlane(const PlaneView& p, F&& f) {
    using DT = dip::DataType::DT;
    switch (p.type.dt) {
    case DT::BIN:   // dip::bin is one byte holding 0/1
    case DT::UINT8:  return f(static_cast<const std::uint8_t*>(p.data));
    case DT::SINT8:  return f(static_cast<const std::int8_t*>(p.data));
    case DT::UINT16: return f(static_cast<const std::uint16_t*>(p.data));
    case DT::SINT16: return f(static_cast<const std::int16_t*>(p.data));
    case DT::UINT32: return f(static_cast<const std::uint32_t*>(p.data));
    case DT::SINT32: return f(static_cast<const std::int32_t*>(p.data));
    case DT::UINT64: return f(static_cast<const std::uint64_t*>(p.data));
    case DT::SINT64: return f(static_cast<const std::int64_t*>(p.data));
    case DT::SFLOAT: return f(static_cast<const float*>(p.data));
    case DT::DFLOAT: return f(static_cast<const double*>(p.data));
    default:
        throw std::invalid_argument("pixel type not supported for display (complex images must be "
                                    "converted with ImageDocument::displayImage())");
    }
}

} // namespace fv::detail
