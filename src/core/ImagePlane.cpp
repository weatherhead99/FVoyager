#include "fv/core/ImagePlane.h"

#include "PlaneAccess.h"
#include "fv/core/ImageDocument.h"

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
