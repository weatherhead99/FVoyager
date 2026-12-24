#include "fv/core/Render.h"

#include "PlaneAccess.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace fv {

namespace {
// Resolution of the combined stretch + colour-map lookup table.
constexpr std::size_t kTableSize = 4096;
} // namespace

Rgba displayColorAt(const DisplaySettings& settings, double s) {
    return settings.colorMap.colorAt(applyContrastBias(s, settings.colorContrast, settings.colorBias));
}

void renderPlane(const PlaneView& view, const DisplaySettings& settings, std::uint32_t* out,
                 std::size_t outStride, bool flipY) {
    if (!view.valid() || out == nullptr) return;

    // Fold the stretch into the colour table, so the per-pixel work is one
    // multiply-add and one lookup.
    const std::vector<std::uint32_t> colours = settings.colorMap.lut(kTableSize);
    std::vector<std::uint32_t> table(kTableSize);
    constexpr double top = static_cast<double>(kTableSize - 1);
    for (std::size_t i = 0; i < kTableSize; ++i) {
        const double stretched = applyStretch(settings.stretch, static_cast<double>(i) / top);
        const double index = applyContrastBias(stretched, settings.colorContrast, settings.colorBias);
        table[i] = colours[static_cast<std::size_t>(std::lround(index * top))];
    }

    const double low = settings.levels.low;
    const double high = settings.levels.high;
    const bool flat = !(high > low);
    const double scale = flat ? 0.0 : top / (high - low);

    detail::visitPlane(view, [&](const auto* data) {
        for (std::size_t y = 0; y < view.height; ++y) {
            const auto* row = data + static_cast<std::ptrdiff_t>(y) * view.strideY;
            std::uint32_t* dst = out + (flipY ? view.height - 1 - y : y) * outStride;
            for (std::size_t x = 0; x < view.width; ++x) {
                const auto v = row[static_cast<std::ptrdiff_t>(x) * view.strideX];
                if (!detail::isValidSample(v, view.blank)) {
                    dst[x] = settings.invalidColor;
                    continue;
                }
                const double value = static_cast<double>(v);
                double index = flat ? (value >= high ? top : 0.0) : (value - low) * scale;
                index = std::clamp(index, 0.0, top);
                dst[x] = table[static_cast<std::size_t>(index + 0.5)];
            }
        }
    });
}

} // namespace fv
