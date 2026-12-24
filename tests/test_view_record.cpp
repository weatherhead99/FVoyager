// Keep View (ViewRecord.h): which parts of the window's record carry over
// to the next frame, and when they do not apply.
#include "testing.h"

#include "fv/core/Frame.h"
#include "fv/core/ViewRecord.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace fv;

namespace {

Bounds bounds(double w, double h) {
    Bounds b;
    b.include(-0.5, -0.5);
    b.include(w - 0.5, h - 0.5);
    return b;
}

KeepFrame frame(double w, double h, std::size_t planes, std::vector<std::string> names) {
    return {bounds(w, h), planes, std::move(names)};
}

bool has(const std::vector<KeepPart>& parts, KeepPart part) {
    return std::find(parts.begin(), parts.end(), part) != parts.end();
}

/// Everything set, as the window records it.
ViewRecord windowRecord() {
    ViewRecord w;
    w.view = ViewRect{10, 20, 30, 40};
    w.plane = 2;
    w.levels = Levels{100, 200};
    w.perLayerLevels = false;
    w.stretch = Stretch::Asinh;
    w.colorMap = ColorMap::preset("viridis");
    w.contrastBias = ContrastBias{2.0, 0.4};
    w.visible = std::map<std::string, bool>{{"A", true}, {"B", false}};
    w.settings.trims = std::vector<Trim>{{TrimMode::ShowOnly, "DATASEC"}};
    w.settings.turns = std::map<std::string, Affine2D>{{"A", orientationStep(Orientation::FlipHorizontal)}};
    WorldSettings world;
    world.useHeader = false;
    w.settings.world = world;
    return w;
}

void testNothingKept() {
    ViewRecord next;
    next.plane = 1;
    const KeepResult r = keepView(next, windowRecord(), frame(8, 6, 4, {"A", "B"}), 0, frame(8, 6, 4, {"A", "B"}));
    FV_CHECK(r.kept.empty() && r.notKept.empty() && !r.replaced);
    FV_CHECK(r.record.plane == 1u && !r.record.view && !r.record.levels && !r.record.settings.trims);
}

void testEverythingApplies() {
    ViewRecord next;
    const KeepResult r =
        keepView(next, windowRecord(), frame(8, 6, 4, {"A", "B"}), kAllKeepParts, frame(8, 6, 3, {"A", "B"}));
    FV_CHECK(r.kept.size() == keepParts().size() && r.notKept.empty() && !r.replaced);
    FV_CHECK(r.record.view == (ViewRect{10, 20, 30, 40}) && r.record.plane == 2u);
    FV_CHECK(r.record.levels == (Levels{100, 200}) && r.record.perLayerLevels == false);
    FV_CHECK(r.record.stretch == Stretch::Asinh && r.record.colorMap == ColorMap::preset("viridis"));
    FV_CHECK(r.record.contrastBias == (ContrastBias{2.0, 0.4}));
    FV_CHECK(r.record.visible && r.record.visible->at("B") == false);
    FV_CHECK(r.record.settings.trims && r.record.settings.trims->front().region == "DATASEC");
    FV_CHECK(r.record.settings.turns && r.record.settings.turns->count("A") == 1);
    FV_CHECK(r.record.settings.world && !r.record.settings.world->useHeader);
}

void testWhereTheyDoNotApply() {
    // Another size, too few planes, no common layer.
    ViewRecord next;
    next.view = ViewRect{0, 1, 0, 1};
    next.settings.turns = std::map<std::string, Affine2D>{{"C", orientationStep(Orientation::RotateLeft)}};
    const KeepResult r =
        keepView(next, windowRecord(), frame(8, 6, 4, {"A", "B"}), kAllKeepParts, frame(9, 6, 2, {"C", "D"}));
    FV_CHECK(has(r.notKept, KeepPart::View) && has(r.notKept, KeepPart::Plane));
    FV_CHECK(has(r.notKept, KeepPart::Layers) && has(r.notKept, KeepPart::Orientation));
    FV_CHECK(has(r.kept, KeepPart::Levels) && has(r.kept, KeepPart::Trims) && has(r.kept, KeepPart::World));
    FV_CHECK(r.record.view == (ViewRect{0, 1, 0, 1}));                     // next's own
    FV_CHECK(r.record.settings.turns && r.record.settings.turns->count("C") == 1);
    FV_CHECK(!r.record.plane);
}

void testLayersByName() {
    // A and B match; C keeps next's turn; A's turn replaces next's, B's absence removes next's.
    ViewRecord next;
    next.settings.turns = std::map<std::string, Affine2D>{{"B", orientationStep(Orientation::RotateLeft)},
                                                          {"C", orientationStep(Orientation::RotateRight)}};
    next.visible = std::map<std::string, bool>{{"A", false}, {"C", false}};
    const unsigned parts = static_cast<unsigned>(KeepPart::Orientation) | static_cast<unsigned>(KeepPart::Layers);
    const KeepResult r = keepView(next, windowRecord(), frame(8, 6, 1, {"A", "B"}), parts, frame(8, 6, 1, {"A", "B", "C"}));
    FV_CHECK(has(r.kept, KeepPart::Orientation) && has(r.kept, KeepPart::Layers) && r.replaced);
    const auto& turns = *r.record.settings.turns;
    FV_CHECK(turns.size() == 2 && turns.at("A") == orientationStep(Orientation::FlipHorizontal));
    FV_CHECK(turns.at("C") == orientationStep(Orientation::RotateRight) && !turns.count("B"));
    const auto& visible = *r.record.visible;
    FV_CHECK(visible.at("A") == true && visible.at("B") == false && visible.at("C") == false);
}

void testSingleLayersMatchAnyName() {
    ViewRecord window;
    window.settings.turns = std::map<std::string, Affine2D>{{"AMP1", orientationStep(Orientation::FlipVertical)}};
    const KeepResult r = keepView(ViewRecord{}, window, frame(8, 6, 1, {"AMP1"}),
                                  static_cast<unsigned>(KeepPart::Orientation), frame(8, 6, 1, {"AMP2"}));
    FV_CHECK(has(r.kept, KeepPart::Orientation));
    FV_CHECK(r.record.settings.turns && r.record.settings.turns->size() == 1 &&
             r.record.settings.turns->at("AMP2") == orientationStep(Orientation::FlipVertical));
}

void testReplacedAndMissing() {
    // A part the window has no value for leaves next's; a differing one is reported as replaced.
    ViewRecord window;
    window.settings.trims = std::vector<Trim>{};
    ViewRecord next;
    next.settings.trims = std::vector<Trim>{{TrimMode::Remove, "BIASSEC"}};
    next.levels = Levels{1, 2};
    const KeepResult r =
        keepView(next, window, frame(8, 6, 1, {"A"}), kAllKeepParts, frame(8, 6, 1, {"A"}));
    FV_CHECK(r.replaced && r.record.settings.trims && r.record.settings.trims->empty());
    FV_CHECK(r.record.levels == (Levels{1, 2}) && !has(r.kept, KeepPart::Levels) && !has(r.notKept, KeepPart::Levels));
    FV_CHECK(std::string(keepPartName(KeepPart::StretchColor)) == "stretch and colour map");
}

void testPartIds() {
    FV_CHECK((keepPartIds(kAllKeepParts) == std::vector<std::string>{"view", "plane", "levels", "stretch_color",
                                                                      "layers", "trims", "orientation", "world"}));
    const unsigned some = static_cast<unsigned>(KeepPart::World) | static_cast<unsigned>(KeepPart::View);
    FV_CHECK((keepPartIds(some) == std::vector<std::string>{"view", "world"}));
    FV_CHECK(keepPartIds(0).empty());
}

} // namespace

int main() {
    fv::test::run("nothing kept", testNothingKept);
    fv::test::run("everything applies", testEverythingApplies);
    fv::test::run("where they do not apply", testWhereTheyDoNotApply);
    fv::test::run("layers by name", testLayersByName);
    fv::test::run("single layers match any name", testSingleLayersMatchAnyName);
    fv::test::run("replaced and missing", testReplacedAndMissing);
    fv::test::run("part ids", testPartIds);
    return fv::test::report();
}
