#include "fv/core/remote/TargetStore.h"

#include "fv/core/ColorMap.h"
#include "fv/core/Layout.h"
#include "fv/core/io/FitsMosaic.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace fv::remote {

namespace {

RemoteError badRequest(const std::string& message) { return RemoteError(RemoteError::Code::BadRequest, message); }

/// One plane of `image` as a 2-D view: dimensions 2.. indexed as one number,
/// dimension 2 fastest (as planeView()).
dip::Image planeOf(const dip::Image& image, std::size_t plane) {
    const dip::uint nd = image.Dimensionality();
    if (nd <= 2) return image;
    dip::RangeArray ranges(nd);
    std::size_t rest = plane;
    for (dip::uint d = 2; d < nd; ++d) {
        ranges[d] = dip::Range(static_cast<dip::sint>(rest % image.Size(d)));
        rest /= image.Size(d);
    }
    dip::Image out = image.At(ranges);
    for (dip::uint d = nd; d-- > 2;) out.Squeeze(d);
    return out;
}

std::size_t framePlanes(const Frame& frame) { return std::max<std::size_t>(frame.planeCount(), 1); }

void checkFramePlane(const Frame& frame, std::size_t plane) {
    if (plane >= framePlanes(frame))
        throw badRequest("plane " + std::to_string(plane) + " out of range (" + std::to_string(framePlanes(frame)) +
                         " plane(s))");
}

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
    if (command.display) setDisplayed(command.target);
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
    if (const Frame* shown = windowFrame(target)) {
        std::vector<Region> out = io::frameSectionRegions(*shown);
        out.insert(out.end(), fileRois_.begin(), fileRois_.end());
        return out;
    }
    const Target& t = resolve(target);
    std::vector<Region> out = io::frameSectionRegions(t.frame);
    out.insert(out.end(), t.remoteRegions.begin(), t.remoteRegions.end());
    out.insert(out.end(), t.rois.begin(), t.rois.end());
    return out;
}

TargetStore::RoiOwner TargetStore::roiOwner(const std::string& target) {
    if (const Frame* file = windowFrame(target)) {
        std::string name = target;
        if (name.empty() && windowFrameSource_)
            if (const auto w = windowFrameSource_()) name = w->name;
        return {&fileRois_, file, name};
    }
    Target& t = resolve(target);
    return {&t.rois, &t.frame, t.name};
}

const Region& TargetStore::findRoi(const std::vector<Region>& rois, const std::string& name) {
    const auto it = std::find_if(rois.begin(), rois.end(), [&](const Region& r) { return r.name == name; });
    if (it == rois.end()) throw RemoteError(RemoteError::Code::NotFound, "no ROI named '" + name + "'");
    return *it;
}

std::vector<Region> TargetStore::rois(const std::string& target) {
    return *roiOwner(target).rois;
}

Region TargetStore::setRoi(const std::string& target, Region roi) {
    if (roi.shape != RegionShape::Rectangle)
        throw RemoteError(RemoteError::Code::Unsupported, "only rectangular ROIs are supported");
    for (double v : {roi.xMin, roi.xMax, roi.yMin, roi.yMax})
        if (!std::isfinite(v)) throw RemoteError(RemoteError::Code::BadRequest, "ROI edges must be finite");
    RoiOwner owner = roiOwner(target);
    std::vector<Region>& list = *owner.rois;
    if (roi.name.empty()) roi.name = nextRoiName(list);
    roi = snappedToPixels(std::move(roi));
    roi.source = kRoiSource;
    const auto it = std::find_if(list.begin(), list.end(), [&](const Region& r) { return r.name == roi.name; });
    // The default region colour means "not chosen": keep the ROI's, or use the ROI default.
    if (roi.style.color == RegionStyle{}.color) roi.style.color = it != list.end() ? it->style.color : roiStyle().color;
    if (it != list.end()) *it = roi;
    else list.push_back(roi);
    emitRegions(owner.eventName);
    return roi;
}

void TargetStore::removeRoi(const std::string& target, const std::string& name) {
    RoiOwner owner = roiOwner(target);
    std::vector<Region>& list = *owner.rois;
    if (name.empty()) {
        list.clear();
    } else {
        findRoi(list, name);   // throws if missing
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Region& r) { return r.name == name; }),
                   list.end());
    }
    emitRegions(owner.eventName);
}

std::vector<LayerData> TargetStore::roiData(const std::string& target, const std::string& roi,
                                            std::optional<std::size_t> plane) {
    const RoiOwner owner = roiOwner(target);
    const Region& r = findRoi(*owner.rois, roi);
    if (plane) checkFramePlane(*owner.frame, *plane);
    std::vector<LayerData> out;
    for (const Layer& layer : owner.frame->layers()) {
        if (!layer.visible || !layer.document) continue;
        if (plane && *plane >= std::max<std::size_t>(layer.document->planeCount(), 1)) continue;
        const PixelRect p = layerPixelsInside(layer, r);
        if (p.empty()) continue;
        const dip::Image image = plane ? planeOf(layer.document->image(), *plane) : layer.document->image();
        dip::RangeArray ranges(image.Dimensionality());
        ranges[0] = dip::Range(static_cast<dip::sint>(p.x0), static_cast<dip::sint>(p.x1));
        ranges[1] = dip::Range(static_cast<dip::sint>(p.y0), static_cast<dip::sint>(p.y1));
        // Cut-out pixel (0, 0) is layer pixel (x0, y0).
        Affine2D toFrame = layer.toFrame;
        toFrame.tx += toFrame.a * static_cast<double>(p.x0) + toFrame.b * static_cast<double>(p.y0);
        toFrame.ty += toFrame.c * static_cast<double>(p.x0) + toFrame.d * static_cast<double>(p.y0);
        out.push_back(LayerData{layer.name, image.At(ranges).Copy(), layer.document->metadata(), toFrame,
                                std::nullopt});
    }
    return out;
}

RoiStats TargetStore::roiStats(const std::string& target, const std::string& roi, std::size_t plane) {
    const RoiOwner owner = roiOwner(target);
    const Region& r = findRoi(*owner.rois, roi);
    checkFramePlane(*owner.frame, plane);
    return fv::roiStats(*owner.frame, r, plane);
}

PluginResult TargetStore::callPlugin(const std::string& plugin, const std::string& method,
                                     const std::string& paramsJson) {
    if (!pluginHandler_) throw RemoteError(RemoteError::Code::Unsupported, "this viewer has no plugins");
    return pluginHandler_(plugin, method, paramsJson);
}

ViewState TargetStore::view(const std::string& target) {
    if (windowFrame(target)) {
        const std::optional<WindowFrame> w = windowFrameSource_();
        if (!w->shown || !displayed_.empty()) throw badRequest("file '" + target + "' is not on screen");
        ViewState s;
        if (windowView_.get) s = windowView_.get();
        s.target = w->name;
        s.shown = true;
        s.planes = framePlanes(*w->frame);
        return s;
    }
    const Target& t = resolve(target);
    const bool shown = t.name == displayed_;
    if (shown && windowView_.get) {
        ViewState s = windowView_.get();
        s.target = t.name;
        s.shown = true;
        s.planes = framePlanes(t.frame);
        return s;
    }
    // Not on screen (or headless): the kept view, else the image centre, fitted.
    ViewState s;
    s.target = t.name;
    s.shown = shown;
    s.planes = framePlanes(t.frame);
    const Bounds b = t.frame.bounds();
    if (b.valid) {
        s.centerX = 0.5 * (b.xMin + b.xMax);
        s.centerY = 0.5 * (b.yMin + b.yMax);
    }
    if (const auto& v = t.pendingView) {
        if (v->centerX) s.centerX = *v->centerX;
        if (v->centerY) s.centerY = *v->centerY;
        if (v->zoom) s.zoom = *v->zoom;
        if (v->plane) s.plane = *v->plane;
    }
    return s;
}

void TargetStore::setView(const ViewCommand& command) {
    const auto finite = [](const std::optional<double>& v) { return !v || std::isfinite(*v); };
    if (!finite(command.centerX) || !finite(command.centerY)) throw badRequest("the view centre must be finite");
    if (command.zoom && !(std::isfinite(*command.zoom) && *command.zoom > 0.0))
        throw badRequest("zoom must be a positive number");
    if (command.fit && command.zoom) throw badRequest("give either fit or zoom, not both");

    if (const Frame* file = windowFrame(command.target)) {
        const std::optional<WindowFrame> w = windowFrameSource_();
        if (!w->shown || !displayed_.empty()) throw badRequest("file '" + command.target + "' is not on screen");
        if (command.plane) checkFramePlane(*file, *command.plane);
        if (windowView_.set) windowView_.set(command);
        return;
    }
    Target& t = resolve(command.target);
    if (command.plane) checkFramePlane(t.frame, *command.plane);
    if (t.name == displayed_ && windowView_.set) {
        windowView_.set(command);
        return;
    }
    // Keep it for when the target is shown, merged with an earlier one.
    ViewCommand kept = t.pendingView.value_or(ViewCommand{});
    if (command.fit) kept = ViewCommand{};
    kept.target = t.name;
    kept.fit = kept.fit || command.fit;
    if (command.centerX) kept.centerX = command.centerX;
    if (command.centerY) kept.centerY = command.centerY;
    if (command.zoom) kept.zoom = command.zoom;
    if (command.plane) kept.plane = command.plane;
    t.pendingView = kept;
}

std::vector<LayerData> TargetStore::data(const std::string& target, const std::string& layer,
                                         std::optional<std::size_t> plane) {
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
        if (!plane) {
            out.push_back(LayerData{l.name, doc.image(), doc.metadata(), l.toFrame, l.crop});
            continue;
        }
        if (*plane >= std::max<std::size_t>(doc.planeCount(), 1))
            throw badRequest("plane " + std::to_string(*plane) + " out of range: layer '" + l.name + "' has " +
                             std::to_string(std::max<std::size_t>(doc.planeCount(), 1)) + " plane(s)");
        out.push_back(LayerData{l.name, planeOf(doc.image(), *plane), doc.metadata(), l.toFrame, l.crop});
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
