#include "fv/core/World.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace fv {

namespace {

bool finite(double v) { return std::isfinite(v); }

/// "RA---TAN" -> "RA", "FOCX" -> "FOCX", "" -> fallback.
std::string axisName(const std::string& ctype, const char* fallback) {
    std::string name = ctype.substr(0, ctype.find('-'));
    return name.empty() ? std::string(fallback) : name;
}

std::string altLabel(char alt) { return alt == ' ' ? std::string() : std::string(" '") + alt + "'"; }

/// The layer's pixels where agreement is checked: corners and centre.
std::vector<std::pair<double, double>> checkPoints(const PixelRect& r) {
    const auto x0 = static_cast<double>(r.x0), x1 = static_cast<double>(r.x1);
    const auto y0 = static_cast<double>(r.y0), y1 = static_cast<double>(r.y1);
    return {{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}, {std::round((x0 + x1) / 2), std::round((y0 + y1) / 2)}};
}

} // namespace

bool LinearWorld::valid() const {
    return finite(scaleX) && finite(scaleY) && finite(offsetX) && finite(offsetY) && scaleX != 0.0 && scaleY != 0.0;
}

const char* worldSourceName(WorldSource source) {
    switch (source) {
    case WorldSource::None: return "none";
    case WorldSource::Manual: return "manual";
    case WorldSource::Profile: return "profile";
    case WorldSource::Header: return "header";
    }
    return "none";
}

// --- FrameWorld ----------------------------------------------------------------------

FrameWorld FrameWorld::fromLinear(const LinearWorld& world, WorldSource source) {
    FrameWorld w;
    w.source_ = source;
    w.linear_ = world;
    w.description_ = source == WorldSource::Manual ? "set by hand" : "instrument profile";
    return w;
}

FrameWorld FrameWorld::fromHeader(std::shared_ptr<const Wcs> wcs, const Affine2D& layerToFrame, std::string description) {
    FrameWorld w;
    if (!wcs || !layerToFrame.invertible()) return w;
    w.source_ = WorldSource::Header;
    w.wcs_ = std::move(wcs);
    w.frameToLayer_ = layerToFrame.inverse();
    w.description_ = std::move(description);
    return w;
}

std::vector<WorldAxisInfo> FrameWorld::axes() const {
    if (wcs_) {
        std::vector<WorldAxisInfo> out;
        static const char* const kFallback[] = {"x", "y", "z"};
        for (std::size_t i = 0; i < wcs_->axes().size(); ++i) {
            const WcsAxis& a = wcs_->axes()[i];
            out.push_back({axisName(a.type, i < 3 ? kFallback[i] : "axis"), a.unit});
        }
        return out;
    }
    if (empty()) return {};
    return {{linear_.nameX, linear_.unit}, {linear_.nameY, linear_.unit}};
}

std::optional<std::vector<double>> FrameWorld::toWorld(double frameX, double frameY, std::size_t plane) const {
    if (empty()) return std::nullopt;
    if (!wcs_) {
        const auto [wx, wy] = linear_.affine().apply(frameX, frameY);
        return std::vector<double>{wx, wy};
    }
    const auto [px, py] = frameToLayer_.apply(frameX, frameY);
    const double pixel[3] = {px, py, static_cast<double>(plane)};
    return wcs_->pixelToWorld(std::span<const double>(pixel, wcs_->axisCount() > 2 ? 3 : 2));
}

std::optional<std::pair<double, double>> FrameWorld::toFrame(std::span<const double> world) const {
    if (empty()) return std::nullopt;
    if (!wcs_) {
        if (world.size() < 2) return std::nullopt;
        return linear_.affine().inverse().apply(world[0], world[1]);
    }
    const auto pixel = wcs_->worldToPixel(world);
    if (!pixel || pixel->size() < 2) return std::nullopt;
    return frameToLayer_.inverse().apply((*pixel)[0], (*pixel)[1]);
}

std::optional<Affine2D> FrameWorld::linearMap() const {
    if (empty()) return std::nullopt;
    if (!wcs_) return linear_.affine();
    const auto map = wcs_->linearMap();
    if (!map) return std::nullopt;
    return *map * frameToLayer_;
}

bool FrameWorld::axisAligned() const {
    const auto map = linearMap();
    return map && map->b == 0.0 && map->c == 0.0 && map->a != 0.0 && map->d != 0.0;
}

// --- formatting ----------------------------------------------------------------------

std::string formatSexagesimal(double degrees, bool hours, int decimals) {
    if (!std::isfinite(degrees)) return "nan";
    decimals = std::clamp(decimals, 0, 6);
    double v = degrees;
    if (hours) {
        v = std::fmod(v, 360.0);
        if (v < 0.0) v += 360.0;
        v /= 15.0;
    }
    const bool negative = v < 0.0;
    // Work in whole units of the last digit, so rounding carries into
    // minutes and degrees/hours.
    const double unit = std::pow(10.0, decimals);
    auto total = static_cast<long long>(std::llround(std::abs(v) * 3600.0 * unit));
    if (hours) total %= static_cast<long long>(24 * 3600 * unit);   // 23:59:59.999 -> 00:00:00.00
    const auto perSecond = static_cast<long long>(unit);
    const long long fraction = total % perSecond;
    long long seconds = total / perSecond;
    const long long whole = seconds / 3600;
    const long long minutes = (seconds / 60) % 60;
    seconds %= 60;
    char buffer[64];
    if (decimals > 0)
        std::snprintf(buffer, sizeof buffer, "%s%02lld:%02lld:%02lld.%0*lld", hours ? "" : (negative ? "-" : "+"), whole,
                      minutes, seconds, decimals, fraction);
    else
        std::snprintf(buffer, sizeof buffer, "%s%02lld:%02lld:%02lld", hours ? "" : (negative ? "-" : "+"), whole,
                      minutes, seconds);
    return buffer;
}

std::string formatWorld(const std::vector<WorldAxisInfo>& axes, std::span<const double> world) {
    std::string out;
    for (std::size_t i = 0; i < world.size(); ++i) {
        const WorldAxisInfo axis = i < axes.size() ? axes[i] : WorldAxisInfo{"axis" + std::to_string(i + 1), ""};
        std::string upper = axis.name;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        std::string text;
        if (upper == "RA") {
            text = "RA " + formatSexagesimal(world[i], true, 2);
        } else if (upper == "DEC") {
            text = "Dec " + formatSexagesimal(world[i], false, 1);
        } else {
            char buffer[64];
            const bool celestialDegrees = axis.unit == "deg" && (upper.size() == 4 && (upper.ends_with("LON") ||
                                                                                       upper.ends_with("LAT")));
            if (celestialDegrees)
                std::snprintf(buffer, sizeof buffer, "%.6f", world[i]);
            else
                std::snprintf(buffer, sizeof buffer, "%.7g", world[i]);
            text = axis.name + " " + buffer + (axis.unit.empty() ? "" : " " + axis.unit);
        }
        if (!out.empty()) out += "  ";
        out += text;
    }
    return out;
}

// --- resolveWorld --------------------------------------------------------------------

FrameWorld resolveWorld(std::span<const WorldLayer> layers, const WorldSettings& settings) {
    std::vector<std::string> notes;
    const auto done = [&notes](FrameWorld world) {
        for (std::string& n : notes) world.addNote(std::move(n));
        return world;
    };

    if (settings.manual) {
        if (settings.manual->valid()) return done(FrameWorld::fromLinear(*settings.manual, WorldSource::Manual));
        notes.push_back("the world coordinates set by hand are not usable (a scale is zero or not finite)");
    }
    if (settings.profile) {
        if (settings.profile->valid()) return done(FrameWorld::fromLinear(*settings.profile, WorldSource::Profile));
        notes.push_back("the instrument profile's world coordinates are not usable (a scale is zero or not finite)");
    }
    if (!settings.useHeader) return done(FrameWorld());

    // Every layer with pixels needs a WCS of the chosen description.
    struct Found {
        const WorldLayer* layer;
        std::shared_ptr<const Wcs> wcs;
    };
    std::vector<Found> found;
    std::size_t withPixels = 0, missing = 0;
    for (const WorldLayer& layer : layers) {
        if (layer.pixels.empty() || !layer.toFrame.invertible()) continue;
        ++withPixels;
        if (!layer.header) {
            ++missing;
            continue;
        }
        const std::vector<char> alts = Wcs::alternates(*layer.header);
        if (std::find(alts.begin(), alts.end(), settings.headerAlt) == alts.end()) {
            ++missing;   // no such description at all: not worth a note per layer
            continue;
        }
        try {
            found.push_back({&layer, std::make_shared<const Wcs>(Wcs::fromHeader(*layer.header, settings.headerAlt))});
        } catch (const WcsError& e) {
            ++missing;
            notes.push_back((layer.name.empty() ? std::string("header") : layer.name) + ": " + e.what());
        }
    }
    if (found.empty()) return done(FrameWorld());
    if (missing > 0) {
        notes.push_back("only " + std::to_string(found.size()) + " of " + std::to_string(withPixels) +
                        " layers have a usable header WCS" + altLabel(settings.headerAlt) + ", so none is used");
        return done(FrameWorld());
    }

    // They must agree: each layer's check points, mapped to world by its own
    // WCS and back to the frame through the first layer's, must land within
    // half a frame pixel of where the layer is drawn.
    const Found& ref = found.front();
    const FrameWorld refWorld = FrameWorld::fromHeader(ref.wcs, ref.layer->toFrame, "");
    for (std::size_t i = 1; i < found.size(); ++i) {
        const Found& f = found[i];
        double worst = 0.0;
        bool lost = f.wcs->axisCount() != ref.wcs->axisCount();
        for (const auto& [px, py] : lost ? std::vector<std::pair<double, double>>{} : checkPoints(f.layer->pixels)) {
            const auto world = f.wcs->pixelToWorld(px, py);
            const auto back = world ? refWorld.toFrame(*world) : std::nullopt;
            if (!back) {
                lost = true;
                break;
            }
            const auto [fx, fy] = f.layer->toFrame.apply(px, py);
            worst = std::max(worst, std::hypot(back->first - fx, back->second - fy));
        }
        if (lost || worst > 0.5) {
            std::string why = f.layer->name + "'s header WCS does not match " + ref.layer->name + "'s";
            if (!lost) why += " (off by " + std::to_string(std::llround(worst)) + " frame pixels)";
            notes.push_back(why + ", so the layers' header WCS is not used");
            return done(FrameWorld());
        }
    }

    std::string description = "header WCS" + altLabel(settings.headerAlt);
    if (!ref.wcs->name().empty()) description += " (" + ref.wcs->name() + ")";
    if (found.size() > 1)
        description += ", the same in all " + std::to_string(found.size()) + " layers";
    else if (!ref.layer->name.empty() && layers.size() > 1)
        description += " of " + ref.layer->name;
    return done(FrameWorld::fromHeader(ref.wcs, ref.layer->toFrame, description));
}

std::vector<WorldOutline> worldOutlines(const FrameWorld& world, std::span<const WorldLayer> layers, int perEdge) {
    perEdge = std::max(perEdge, 1);
    std::vector<WorldOutline> out;
    out.reserve(layers.size());
    for (const WorldLayer& layer : layers) {
        WorldOutline outline{layer.name, {}};
        if (!layer.pixels.empty()) {
            const double x0 = static_cast<double>(layer.pixels.x0) - 0.5, x1 = static_cast<double>(layer.pixels.x1) + 0.5;
            const double y0 = static_cast<double>(layer.pixels.y0) - 0.5, y1 = static_cast<double>(layer.pixels.y1) + 0.5;
            // Anticlockwise in the layer's pixels, from its lower-left corner.
            const double corners[5][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}, {x0, y0}};
            for (int side = 0; side < 4; ++side) {
                for (int i = 0; i < perEdge; ++i) {
                    const double t = static_cast<double>(i) / perEdge;
                    const double lx = corners[side][0] + t * (corners[side + 1][0] - corners[side][0]);
                    const double ly = corners[side][1] + t * (corners[side + 1][1] - corners[side][1]);
                    const auto [fx, fy] = layer.toFrame.apply(lx, ly);
                    if (world.empty()) {
                        outline.points.emplace_back(fx, fy);
                        continue;
                    }
                    const auto w = world.toWorld(fx, fy);
                    if (w && w->size() >= 2 && std::isfinite((*w)[0]) && std::isfinite((*w)[1]))
                        outline.points.emplace_back((*w)[0], (*w)[1]);
                }
            }
            if (outline.points.size() < 3) outline.points.clear();
        }
        out.push_back(std::move(outline));
    }
    return out;
}

} // namespace fv
