#include "fv/core/ImagePlane.h"

#include "PlaneAccess.h"
#include "fv/core/ImageDocument.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace fv {

PlaneView planeView(const ImageDocument& doc, std::size_t plane) {
    const dip::Image& img = doc.displayImage();
    if (!img.IsForged()) throw std::invalid_argument("image has no pixel data");
    if (!img.IsScalar()) throw std::invalid_argument("multi-channel images are not supported yet");
    if (plane >= doc.planeCount()) throw std::out_of_range("plane index out of range");

    const dip::uint nd = img.Dimensionality();
    dip::UnsignedArray coords(nd, 0);
    std::size_t rest = plane;
    for (dip::uint d = 2; d < nd; ++d) {
        coords[d] = rest % img.Size(d);
        rest /= img.Size(d);
    }

    PlaneView view;
    view.data = nd == 0 ? img.Origin() : img.Pointer(coords);
    view.type = img.DataType();
    view.width = nd >= 1 ? img.Size(0) : 1;
    view.height = nd >= 2 ? img.Size(1) : 1;
    view.strideX = nd >= 1 ? img.Stride(0) : 0;
    view.strideY = nd >= 2 ? img.Stride(1) : 0;
    view.blank = doc.blankValue();
    return view;
}

PlaneView cropView(const PlaneView& view, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h) {
    PlaneView out = view;
    x0 = std::min(x0, view.width);
    y0 = std::min(y0, view.height);
    out.width = std::min(w, view.width - x0);
    out.height = std::min(h, view.height - y0);
    if (out.width == 0 || out.height == 0) {
        out.data = nullptr;
        return out;
    }
    const auto offset = static_cast<std::ptrdiff_t>(x0) * view.strideX + static_cast<std::ptrdiff_t>(y0) * view.strideY;
    out.data = static_cast<const std::uint8_t*>(view.data) + offset * static_cast<std::ptrdiff_t>(view.type.SizeOf());
    return out;
}

PlaneView decimatedView(const PlaneView& view, std::size_t factor) {
    if (factor <= 1 || !view.valid()) return view;
    PlaneView out = view;
    out.width = (view.width + factor - 1) / factor;
    out.height = (view.height + factor - 1) / factor;
    out.strideX = view.strideX * static_cast<std::ptrdiff_t>(factor);
    out.strideY = view.strideY * static_cast<std::ptrdiff_t>(factor);
    return out;
}

std::vector<PlaneView> sampledViews(const std::vector<PlaneView>& views, std::size_t maxPixels, std::size_t* factor) {
    auto pixelsAt = [&](std::size_t f) {
        std::size_t total = 0;
        for (const PlaneView& v : views)
            if (v.valid()) total += ((v.width + f - 1) / f) * ((v.height + f - 1) / f);
        return total;
    };
    std::size_t f = 1;
    while (maxPixels > 0 && pixelsAt(f) > maxPixels && f < (std::size_t{1} << 30)) f *= 2;
    if (factor) *factor = f;
    std::vector<PlaneView> out;
    out.reserve(views.size());
    for (const PlaneView& v : views) out.push_back(decimatedView(v, f));
    return out;
}

std::optional<double> sampleAt(const PlaneView& view, std::size_t x, std::size_t y) {
    if (!view.valid() || x >= view.width || y >= view.height) return std::nullopt;
    return detail::visitPlane(view, [&](const auto* data) -> std::optional<double> {
        const auto v = data[static_cast<std::ptrdiff_t>(y) * view.strideY +
                            static_cast<std::ptrdiff_t>(x) * view.strideX];
        if (!detail::isValidSample(v, view.blank)) return std::nullopt;
        return static_cast<double>(v);
    });
}

} // namespace fv
