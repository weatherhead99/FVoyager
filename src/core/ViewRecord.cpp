#include "fv/core/ViewRecord.h"

#include <utility>

namespace fv {

const std::vector<KeepPart>& keepParts() {
    static const std::vector<KeepPart> parts{KeepPart::View,   KeepPart::Plane, KeepPart::Levels,
                                             KeepPart::StretchColor, KeepPart::Layers, KeepPart::Trims,
                                             KeepPart::Orientation,  KeepPart::World};
    return parts;
}

const char* keepPartId(KeepPart part) {
    switch (part) {
    case KeepPart::View: return "view";
    case KeepPart::Plane: return "plane";
    case KeepPart::Levels: return "levels";
    case KeepPart::StretchColor: return "stretch_color";
    case KeepPart::Layers: return "layers";
    case KeepPart::Trims: return "trims";
    case KeepPart::Orientation: return "orientation";
    case KeepPart::World: return "world";
    }
    return "";
}

std::vector<std::string> keepPartIds(unsigned parts) {
    std::vector<std::string> ids;
    for (KeepPart part : keepParts())
        if (keeps(parts, part)) ids.emplace_back(keepPartId(part));
    return ids;
}

const char* keepPartName(KeepPart part) {
    switch (part) {
    case KeepPart::View: return "view";
    case KeepPart::Plane: return "plane";
    case KeepPart::Levels: return "levels";
    case KeepPart::StretchColor: return "stretch and colour map";
    case KeepPart::Layers: return "layers shown";
    case KeepPart::Trims: return "trims";
    case KeepPart::Orientation: return "orientation";
    case KeepPart::World: return "world coordinates";
    }
    return "";
}

namespace {

bool sameBounds(const Bounds& a, const Bounds& b) {
    return a.valid && b.valid && a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax;
}

/// Pairs (window layer, next layer) of the layers both frames have.
std::vector<std::pair<std::string, std::string>> matchLayers(const KeepFrame& window, const KeepFrame& next) {
    std::vector<std::pair<std::string, std::string>> out;
    if (window.layerNames.size() == 1 && next.layerNames.size() == 1) {
        out.emplace_back(window.layerNames.front(), next.layerNames.front());
        return out;
    }
    for (const std::string& name : next.layerNames)
        for (const std::string& w : window.layerNames)
            if (w == name) {
                out.emplace_back(name, name);
                break;
            }
    return out;
}

} // namespace

KeepResult keepView(const ViewRecord& next, const ViewRecord& window, const KeepFrame& windowFrame, unsigned parts,
                    const KeepFrame& nextFrame) {
    KeepResult out;
    out.record = next;
    ViewRecord& r = out.record;
    const auto keep = [&](KeepPart part, bool applies, bool nextHad) {
        if (applies) {
            out.kept.push_back(part);
            out.replaced = out.replaced || nextHad;
        } else {
            out.notKept.push_back(part);
        }
        return applies;
    };

    if (keeps(parts, KeepPart::View) && window.view &&
        keep(KeepPart::View, sameBounds(windowFrame.bounds, nextFrame.bounds), next.view && next.view != window.view))
        r.view = window.view;

    if (keeps(parts, KeepPart::Plane) && window.plane &&
        keep(KeepPart::Plane, *window.plane < nextFrame.planes, next.plane && next.plane != window.plane))
        r.plane = window.plane;

    if (keeps(parts, KeepPart::Levels) && (window.levels || window.perLayerLevels) &&
        keep(KeepPart::Levels, true,
             (next.levels && next.levels != window.levels) ||
                 (next.perLayerLevels && next.perLayerLevels != window.perLayerLevels))) {
        if (window.levels) r.levels = window.levels;
        if (window.perLayerLevels) r.perLayerLevels = window.perLayerLevels;
    }

    if (keeps(parts, KeepPart::StretchColor) && (window.stretch || window.colorMap || window.contrastBias) &&
        keep(KeepPart::StretchColor, true,
             (next.stretch && next.stretch != window.stretch) || (next.colorMap && next.colorMap != window.colorMap) ||
                 (next.contrastBias && next.contrastBias != window.contrastBias))) {
        if (window.stretch) r.stretch = window.stretch;
        if (window.colorMap) r.colorMap = window.colorMap;
        if (window.contrastBias) r.contrastBias = window.contrastBias;
    }

    const auto layers = matchLayers(windowFrame, nextFrame);

    if (keeps(parts, KeepPart::Layers) && window.visible) {
        std::map<std::string, bool> visible = next.visible.value_or(std::map<std::string, bool>{});
        bool any = false, changed = false;
        for (const auto& [from, to] : layers) {
            const auto it = window.visible->find(from);
            if (it == window.visible->end()) continue;
            any = true;
            const auto old = visible.find(to);
            changed = changed || (next.visible && old != visible.end() && old->second != it->second);
            visible[to] = it->second;
        }
        if (keep(KeepPart::Layers, any, changed)) r.visible = std::move(visible);
    }

    if (keeps(parts, KeepPart::Trims) && window.settings.trims &&
        keep(KeepPart::Trims, true, next.settings.trims && next.settings.trims != window.settings.trims))
        r.settings.trims = window.settings.trims;

    if (keeps(parts, KeepPart::Orientation) && window.settings.turns) {
        std::map<std::string, Affine2D> turns = next.settings.turns.value_or(std::map<std::string, Affine2D>{});
        bool changed = false;
        for (const auto& [from, to] : layers) {
            const auto mine = window.settings.turns->find(from);
            const Affine2D turn = mine == window.settings.turns->end() ? Affine2D{} : mine->second;
            const auto old = turns.find(to);
            const Affine2D before = old == turns.end() ? Affine2D{} : old->second;
            changed = changed || (next.settings.turns && before != turn);
            if (turn == Affine2D{}) turns.erase(to);
            else turns[to] = turn;
        }
        if (keep(KeepPart::Orientation, !layers.empty(), changed)) r.settings.turns = std::move(turns);
    }

    if (keeps(parts, KeepPart::World) && window.settings.world) {
        const auto& a = next.settings.world;
        const auto& b = *window.settings.world;
        const bool differs = a && (a->manual != b.manual || a->useHeader != b.useHeader || a->headerAlt != b.headerAlt);
        if (keep(KeepPart::World, true, differs)) r.settings.world = window.settings.world;
    }
    return out;
}

} // namespace fv
