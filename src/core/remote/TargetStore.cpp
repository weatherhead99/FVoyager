#include "fv/core/remote/TargetStore.h"

#include "fv/core/ColorMap.h"
#include "fv/core/Layout.h"
#include "fv/core/io/FitsMosaic.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace fv::remote {

namespace {

RemoteError badRequest(const std::string& message) { return RemoteError(RemoteError::Code::BadRequest, message); }

} // namespace

const Target* TargetStore::find(const std::string& name) const {
    auto it = std::find_if(targets_.begin(), targets_.end(), [&](const Target& t) { return t.name == name; });
    return it == targets_.end() ? nullptr : &*it;
}

Target* TargetStore::find(const std::string& name) {
    return const_cast<Target*>(std::as_const(*this).find(name));
}

void TargetStore::setDisplayed(const std::string& name) {
    if (displayed_ == name || !find(name)) return;
    displayed_ = name;
    notifyEvent(name, TargetEvent::Displayed);
}

Target& TargetStore::resolve(const std::string& name) {
    const std::string& wanted = name.empty() ? displayed_ : name;
    if (wanted.empty()) throw RemoteError(RemoteError::Code::NotFound, "no target is displayed");
    Target* t = find(wanted);
    if (!t) throw RemoteError(RemoteError::Code::NotFound, "no target named '" + wanted + "'");
    return *t;
}

void TargetStore::notifyEvent(const std::string& target, TargetEvent event) {
    if (listener_) listener_(target, event);
}

void TargetStore::emitRegions(const std::string& target) {
    if (regionsListener_) regionsListener_(target);
}

Frame TargetStore::buildFrame(const ShowCommand& command) {
    if (command.target.empty()) throw badRequest("show needs a target name");
    if (command.layers.empty()) throw badRequest("show needs at least one array");
    const std::string layout = command.layout.empty() ? "auto" : command.layout;
    if (layout != "auto" && layout != "grid" && layout != "detsec" && layout != "explicit")
        throw badRequest("unknown layout '" + command.layout + "'");

    Frame frame;
    bool anyTransform = false;
    for (std::size_t i = 0; i < command.layers.size(); ++i) {
        const LayerData& in = command.layers[i];
        if (!in.image.IsForged() || in.image.Dimensionality() < 2)
            throw badRequest("array " + std::to_string(i) + " is not an image (needs at least 2 dimensions)");
        Layer layer;
        layer.name = in.name.empty() ? (command.layers.size() == 1 ? command.target : "layer " + std::to_string(i))
                                     : in.name;
        layer.source = SourceRef{"remote:" + command.target, -1};
        layer.document = std::make_shared<ImageDocument>(in.image, in.metadata,
                                                         Provenance{command.target, -1, layer.name});
        if (in.toFrame) {
            if (!in.toFrame->invertible()) throw badRequest("transform of array " + std::to_string(i) + " is singular");
            layer.toFrame = *in.toFrame;
            anyTransform = true;
        }
        layer.crop = in.crop;
        frame.layers().push_back(std::move(layer));
    }

    if (layout == "explicit" || anyTransform) {
        frame.setLayoutName("explicit");
        return frame;
    }
    if (frame.layers().size() == 1 && layout == "auto") {
        frame.setLayoutName("single");
        return frame;
    }

    std::vector<LayoutInput> inputs;
    for (const Layer& l : frame.layers()) inputs.push_back({&l.document->metadata(), l.width(), l.height()});
    LayoutResult placed;
    if (layout == "grid") {
        placed = {"grid", *GridLayout().place(inputs)};
    } else if (layout == "detsec") {
        auto p = DetsecLayout().place(inputs);
        if (!p) throw badRequest("layout 'detsec' needs DETSEC in every array's metadata");
        placed = {"DETSEC", std::move(*p)};
    } else {
        placed = autoLayout(inputs);
    }
    for (std::size_t i = 0; i < frame.layers().size() && i < placed.placements.size(); ++i) {
        frame.layers()[i].toFrame = placed.placements[i].toFrame;
        // An explicit crop wins over the layout's (e.g. DATASEC).
        if (!frame.layers()[i].crop) frame.layers()[i].crop = placed.placements[i].crop;
    }
    frame.setLayoutName(placed.name);
    return frame;
}

bool TargetStore::sameGeometry(const Frame& a, const Frame& b) {
    if (a.layers().size() != b.layers().size()) return false;
    for (std::size_t i = 0; i < a.layers().size(); ++i) {
        const Layer& x = a.layers()[i];
        const Layer& y = b.layers()[i];
        if (x.name != y.name || x.width() != y.width() || x.height() != y.height() || !(x.toFrame == y.toFrame) ||
            x.crop != y.crop)
            return false;
    }
    return true;
}

void TargetStore::show(ShowCommand command) {
    Frame frame = buildFrame(command);
    Target* existing = find(command.target);
    if (existing) {
        // Keep per-layer visibility for layers that still exist.
        for (Layer& layer : frame.layers())
            for (const Layer& old : existing->frame.layers())
                if (old.name == layer.name) layer.visible = old.visible;
        existing->frame = std::move(frame);
        if (command.resetLevels) existing->display.levels.reset();
        notifyEvent(command.target, TargetEvent::Updated);
    } else {
        Target t;
        t.name = command.target;
        t.frame = std::move(frame);
        targets_.push_back(std::move(t));
        notifyEvent(command.target, TargetEvent::Added);
    }
    setDisplayed(command.target);
}

std::vector<TargetSummary> TargetStore::targets() {
    std::vector<TargetSummary> out;
    for (const Target& t : targets_) {
        TargetSummary s;
        s.name = t.name;
        for (const Layer& l : t.frame.layers()) s.layers.push_back(l.name);
        s.layout = t.frame.layoutName();
        s.displayed = t.name == displayed_;
        s.source = "remote";
        out.push_back(std::move(s));
    }
    if (windowFrameSource_) {
        const std::optional<WindowFrame> w = windowFrameSource_();
        if (w && w->frame && !w->frame->empty() && !w->name.empty() && !find(w->name)) {
            TargetSummary s;
            s.name = w->name;
            for (const Layer& l : w->frame->layers()) s.layers.push_back(l.name);
            s.layout = w->frame->layoutName();
            s.displayed = w->shown && displayed_.empty();
            s.source = "file";
            out.push_back(std::move(s));
        }
    }
    return out;
}

const Frame* TargetStore::windowFrame(const std::string& target) const {
    if (!windowFrameSource_) return nullptr;
    const std::optional<WindowFrame> w = windowFrameSource_();
    if (!w || !w->frame || w->frame->empty()) return nullptr;
    const bool named = target.empty() ? w->shown && displayed_.empty()
                                      : !w->name.empty() && w->name == target && !find(target);
    return named ? w->frame : nullptr;
}

std::vector<Region> TargetStore::regions(const std::string& target) {
    if (const Frame* shown = windowFrame(target)) return io::frameSectionRegions(*shown);
    const Target& t = resolve(target);
    std::vector<Region> out = io::frameSectionRegions(t.frame);
    out.insert(out.end(), t.remoteRegions.begin(), t.remoteRegions.end());
    return out;
}

std::vector<LayerData> TargetStore::data(const std::string& target, const std::string& layer) {
    const Frame* frame = windowFrame(target);
    const std::string name = !frame            ? "target '" + resolve(target).name + "'"
                             : target.empty() ? std::string("the window")
                                              : "file '" + target + "'";
    if (!frame) frame = &resolve(target).frame;
    std::vector<LayerData> out;
    for (const Layer& l : frame->layers()) {
        if (!l.document) continue;
        if (!layer.empty() && l.name != layer) continue;
        const ImageDocument& doc = *l.document;
        out.push_back(LayerData{l.name, doc.image(), doc.metadata(), l.toFrame, l.crop});
    }
    if (out.empty())
        throw RemoteError(RemoteError::Code::NotFound, name + " has no layer '" + layer + "'");
    return out;
}

void TargetStore::setDisplay(const DisplayCommand& command) {
    Target& t = resolve(command.target);
    TargetDisplay d = t.display;
    if (command.low.has_value() != command.high.has_value())
        throw badRequest("give both level_low and level_high");
    if (command.low) {
        if (!(*command.low < *command.high)) throw badRequest("level_low must be below level_high");
        d.levels = Levels{*command.low, *command.high};
    }
    if (!command.autoLevels.empty()) {
        if (command.low) throw badRequest("give either levels or auto_levels, not both");
        if (command.autoLevels == "percentile") d.autoMode = AutoLevelMode::Percentile;
        else if (command.autoLevels == "minmax") d.autoMode = AutoLevelMode::MinMax;
        else throw badRequest("unknown auto_levels '" + command.autoLevels + "' (percentile, minmax)");
        d.levels.reset();
    }
    if (!command.stretch.empty()) {
        auto s = stretchFromName(command.stretch);
        if (!s) throw badRequest("unknown stretch '" + command.stretch + "'");
        d.stretch = *s;
    }
    if (!command.colormap.empty()) {
        const auto& names = ColorMap::presetNames();
        if (std::find(names.begin(), names.end(), command.colormap) == names.end())
            throw badRequest("unknown colormap '" + command.colormap + "'");
        d.colormap = command.colormap;
    }
    t.display = std::move(d);
    notifyEvent(t.name, TargetEvent::Updated);
}

void TargetStore::addRegions(RegionsCommand command) {
    Target& t = resolve(command.target);
    if (command.replace) t.remoteRegions.clear();
    for (Region& r : command.regions) {
        if (r.source.empty()) r.source = "remote";
        t.remoteRegions.push_back(std::move(r));
    }
    emitRegions(t.name);
}

void TargetStore::closeTarget(const std::string& target) {
    const std::string name = resolve(target).name;
    targets_.erase(std::remove_if(targets_.begin(), targets_.end(), [&](const Target& t) { return t.name == name; }),
                   targets_.end());
    notifyEvent(name, TargetEvent::Removed);
    if (displayed_ == name) {
        displayed_.clear();
        if (!targets_.empty()) setDisplayed(targets_.back().name);
    }
}

} // namespace fv::remote
