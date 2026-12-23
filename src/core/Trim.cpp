#include "fv/core/Trim.h"

#include <algorithm>

namespace fv {

PixelRect layerRegionPixels(const Frame& frame, std::size_t layer, const std::vector<Region>& regions,
                            const std::string& name, const std::optional<PixelRect>& shown) {
    if (layer >= frame.layers().size()) return {};
    const Layer& l = frame.layers()[layer];
    if (!l.document || !l.toFrame.invertible()) return {};
    const Affine2D toLayer = l.toFrame.inverse();
    PixelRect out;   // empty
    for (const Region& r : regions) {
        if (r.name != name || (r.layer >= 0 && std::size_t(r.layer) != layer)) continue;
        if (!r.isAxisRectangle()) continue;   // other shapes are annotations, not crops
        PixelRect p = regionPixels(transformed(r, toLayer), l.width(), l.height());
        if (r.layer < 0 && shown) p = p.intersected(*shown);
        if (p.empty()) continue;
        out = out.empty() ? p
                          : PixelRect{std::min(out.x0, p.x0), std::max(out.x1, p.x1), std::min(out.y0, p.y0),
                                      std::max(out.y1, p.y1)};
    }
    return out;
}

std::optional<PixelRect> trimOff(const PixelRect& shown, const PixelRect& cut) {
    const PixelRect c = cut.intersected(shown);
    if (c.empty()) return shown;
    std::optional<PixelRect> best;
    const auto consider = [&](PixelRect keep) {
        if (keep.empty()) return;
        if (!best || keep.width() * keep.height() > best->width() * best->height()) best = keep;
    };
    if (c.x0 == shown.x0) consider({c.x1 + 1, shown.x1, shown.y0, shown.y1});
    if (c.x1 == shown.x1) consider({shown.x0, c.x0 - 1, shown.y0, shown.y1});
    if (c.y0 == shown.y0) consider({shown.x0, shown.x1, c.y1 + 1, shown.y1});
    if (c.y1 == shown.y1) consider({shown.x0, shown.x1, shown.y0, c.y0 - 1});
    return best;
}

TrimResult applyTrims(const Frame& frame, const std::vector<std::optional<PixelRect>>& base,
                      const std::vector<Region>& regions, const std::vector<Trim>& trims) {
    TrimResult out;
    const std::size_t n = frame.layers().size();
    out.crops.resize(n);
    for (std::size_t i = 0; i < n; ++i) out.crops[i] = i < base.size() ? base[i] : std::nullopt;
    for (const Trim& t : trims) {
        for (std::size_t i = 0; i < n; ++i) {
            const Layer& layer = frame.layers()[i];
            const PixelRect region = layerRegionPixels(frame, i, regions, t.region, i < base.size() ? base[i] : std::nullopt);
            if (region.empty()) continue;   // not on this layer
            const std::string where = n > 1 ? t.region + " of " + (layer.name.empty() ? "layer " + std::to_string(i + 1) : layer.name)
                                            : t.region;
            const PixelRect image{0, static_cast<long long>(layer.width()) - 1, 0, static_cast<long long>(layer.height()) - 1};
            if (t.mode == TrimMode::ShowOnly) {
                out.crops[i] = region;
                continue;
            }
            const PixelRect shown = out.crops[i] ? out.crops[i]->intersected(image) : image;
            const std::optional<PixelRect> kept = trimOff(shown, region);
            if (!kept) {
                out.notes.push_back(where + (region.intersected(shown) == shown ? ": covers everything shown"
                                                                                 : ": not at an edge of what is shown"));
                continue;
            }
            if (*kept != shown) out.crops[i] = *kept;
        }
    }
    return out;
}

} // namespace fv
