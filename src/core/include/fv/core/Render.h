#pragma once

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>

namespace fv {

/// Everything that determines how data values become colours.
struct DisplaySettings {
    Levels levels;
    Stretch stretch = Stretch::Linear;
    ColorMap colorMap;                        ///< grey by default, as in pyqtgraph
    std::uint32_t invalidColor = 0x00000000;  ///< ARGB32 for NaN/blank pixels (transparent)
};

/// Renders a plane to ARGB32 pixels (QImage::Format_ARGB32 layout).
/// `out` holds view.height rows of at least view.width pixels, `outStride`
/// pixels apart. With flipY (the default) output row 0 is the top of the
/// image, i.e. the highest y, matching FITS orientation on screen.
FV_CORE_EXPORT void renderPlane(const PlaneView& view, const DisplaySettings& settings,
                                std::uint32_t* out, std::size_t outStride, bool flipY = true);

} // namespace fv
