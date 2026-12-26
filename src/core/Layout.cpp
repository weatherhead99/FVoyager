#include "fv/core/Layout.h"

#include "fv/core/io/HeaderSections.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace fv {

namespace {

/// 1-D map of FITS pixel range [d0, d1] onto detector range [D0, D1].
/// Returns (scale, offset) for 0-based data coordinates: f = scale * x + offset.
std::pair<double, double> axisMap(long long d0, long long d1, long long D0, long long D1) {
    const double nData = static_cast<double>(std::llabs(d1 - d0) + 1);
    const double nDet = static_cast<double>(std::llabs(D1 - D0) + 1);
    const double dataDir = d1 >= d0 ? 1.0 : -1.0;
    const double detDir = D1 >= D0 ? 1.0 : -1.0;
    const double scale = detDir * dataDir * nDet / nData;
    // Centre of the first data pixel lands on the centre of the detector
    // pixels it covers (more than one when binned).
    const double firstCentre = static_cast<double>(D0 - 1) + detDir * (std::abs(scale) - 1.0) / 2.0;
    const double offset = firstCentre - scale * static_cast<double>(d0 - 1);
    return {scale, offset};
}

} // namespace

std::optional<std::vector<Placement>> DetsecLayout::place(const std::vector<LayoutInput>& inputs) const {
    if (inputs.empty()) return std::nullopt;
    const auto section = [this](const Metadata& header, const char* keyword) -> std::optional<io::HeaderSection> {
        if (std::find(ignored_.begin(), ignored_.end(), keyword) != ignored_.end()) return std::nullopt;
        return io::parseHeaderSection(header.value(keyword).value_or(""));
    };
    std::vector<Placement> placements;
    placements.reserve(inputs.size());
    for (const LayoutInput& in : inputs) {
        if (!in.header || in.width == 0 || in.height == 0) return std::nullopt;
        const auto det = section(*in.header, "DETSEC");
        if (!det) return std::nullopt;
        io::HeaderSection data{1, static_cast<long long>(in.width), 1, static_cast<long long>(in.height)};
        if (const auto ds = section(*in.header, "DATASEC")) data = *ds;

        const auto [sx, ox] = axisMap(data.x0, data.x1, det->x0, det->x1);
        const auto [sy, oy] = axisMap(data.y0, data.y1, det->y0, det->y1);
        Placement p;
        p.toFrame = Affine2D{sx, 0.0, 0.0, sy, ox, oy};
        p.crop = PixelRect{std::min(data.x0, data.x1) - 1, std::max(data.x0, data.x1) - 1,
                           std::min(data.y0, data.y1) - 1, std::max(data.y0, data.y1) - 1};
        placements.push_back(p);
    }
    return placements;
}

std::optional<std::vector<Placement>> GridLayout::place(const std::vector<LayoutInput>& inputs) const {
    if (inputs.empty()) return std::nullopt;
    std::size_t cellW = 0;
    std::size_t cellH = 0;
    for (const LayoutInput& in : inputs) {
        cellW = std::max(cellW, in.width);
        cellH = std::max(cellH, in.height);
    }
    const auto n = inputs.size();
    const auto cols = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(n))));
    const std::size_t rows = (n + cols - 1) / cols;
    const double gap = std::max(8.0, 0.02 * static_cast<double>(std::max(cellW, cellH)));

    std::vector<Placement> placements;
    placements.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t row = i / cols;   // row 0 at the top (highest y)
        const std::size_t col = i % cols;
        Placement p;
        p.toFrame = Affine2D::translation(static_cast<double>(col) * (static_cast<double>(cellW) + gap),
                                          static_cast<double>(rows - 1 - row) * (static_cast<double>(cellH) + gap));
        placements.push_back(p);
    }
    return placements;
}

LayoutResult autoLayout(const std::vector<LayoutInput>& inputs,
                        const std::vector<std::shared_ptr<ILayoutProvider>>& providers) {
    std::vector<std::shared_ptr<ILayoutProvider>> chain = providers;
    if (chain.empty()) chain = {std::make_shared<DetsecLayout>(), std::make_shared<GridLayout>()};
    for (const auto& provider : chain) {
        if (!provider) continue;
        if (auto placements = provider->place(inputs)) return {provider->name(), std::move(*placements)};
    }
    // Nothing applied (only possible with custom providers): identity placements.
    return {"none", std::vector<Placement>(inputs.size())};
}

} // namespace fv
