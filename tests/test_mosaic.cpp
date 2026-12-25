// Frames, layers, layouts (DETSEC, grid) and FITS mosaics.

#include "testing.h"

#include "fv/core/Display.h"
#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Layout.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/FitsMosaic.h"

#include <fitsio.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-mosaic-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

Metadata header(std::initializer_list<std::pair<const char*, const char*>> cards) {
    Metadata m;
    for (const auto& [k, v] : cards) m.append({k, v, ""});
    return m;
}

void testAffine() {
    const Affine2D t{-1.0, 0.0, 0.0, 2.0, 10.0, 5.0};
    const auto [x, y] = t.apply(3.0, 4.0);
    FV_CHECK(x == 7.0 && y == 13.0);
    const auto [bx, by] = t.inverse().apply(x, y);
    FV_CHECK_NEAR(bx, 3.0, 1e-12);
    FV_CHECK_NEAR(by, 4.0, 1e-12);
    FV_CHECK(t.axisAligned() && t.invertible());
    FV_CHECK(!(Affine2D{0, 0, 0, 0, 1, 1}.invertible()));

    const Bounds edges = pixelEdges(PixelRect{0, 9, 0, 4});
    FV_CHECK(edges.xMin == -0.5 && edges.xMax == 9.5 && edges.yMax == 4.5);
    const Bounds mapped = mapBounds(t, edges);   // x flipped: 10.5 .. 0.5
    FV_CHECK(mapped.xMin == 0.5 && mapped.xMax == 10.5);
    FV_CHECK(mapped.yMin == 4.0 && mapped.yMax == 14.0);

    Region r = Region::pixelRect("R", 0, 9, 0, 4);
    r = transformed(r, t);
    FV_CHECK(r.xMin == 0.5 && r.xMax == 10.5 && r.yMin == 4.0 && r.yMax == 14.0 && r.name == "R");
}

void testDetsecLayout() {
    // LSST-like amplifiers: 550 x 2080 with prescan/overscan around DATASEC.
    const Metadata a = header({{"DATASEC", "[11:522,1:2002]"}, {"DETSEC", "[1:512,1:2002]"}});
    const Metadata b = header({{"DATASEC", "[11:522,1:2002]"}, {"DETSEC", "[1024:513,4004:2003]"}});
    const auto placed = DetsecLayout{}.place({{&a, 550, 2080}, {&b, 550, 2080}});
    FV_CHECK(placed && placed->size() == 2);
    if (!placed) return;

    const Placement& pa = (*placed)[0];
    FV_CHECK(pa.crop == (PixelRect{10, 521, 0, 2001}));
    FV_CHECK(pa.toFrame.apply(10, 0) == std::make_pair(0.0, 0.0));        // FITS (11,1) -> detector (1,1)
    FV_CHECK(pa.toFrame.apply(521, 2001) == std::make_pair(511.0, 2001.0));

    const Placement& pb = (*placed)[1];   // both axes reversed
    FV_CHECK(pb.toFrame.apply(10, 0) == std::make_pair(1023.0, 4003.0));
    FV_CHECK(pb.toFrame.apply(521, 2001) == std::make_pair(512.0, 2002.0));
    const Bounds bb = mapBounds(pb.toFrame, pixelEdges(*pb.crop));
    FV_CHECK(bb.xMin == 511.5 && bb.xMax == 1023.5 && bb.yMin == 2001.5 && bb.yMax == 4003.5);

    // Binned 2x2: 100 x 50 data pixels over 200 x 100 detector pixels.
    const Metadata binned = header({{"DATASEC", "[1:100,1:50]"}, {"DETSEC", "[1:200,1:100]"}});
    const auto pbin = DetsecLayout{}.place({{&binned, 100, 50}});
    FV_CHECK(pbin);
    if (pbin) {
        const Bounds e = mapBounds((*pbin)[0].toFrame, pixelEdges(*(*pbin)[0].crop));
        FV_CHECK(e.xMin == -0.5 && e.xMax == 199.5 && e.yMin == -0.5 && e.yMax == 99.5);
    }

    // No DATASEC: the whole image is the data section.
    const Metadata whole = header({{"DETSEC", "[101:200,1:50]"}});
    const auto pw = DetsecLayout{}.place({{&whole, 100, 50}});
    FV_CHECK(pw && (*pw)[0].toFrame.apply(0, 0) == std::make_pair(100.0, 0.0));

    // One input without DETSEC: the layout does not apply; autoLayout uses the grid.
    const Metadata none = header({{"DATASEC", "[1:10,1:10]"}});
    FV_CHECK(!DetsecLayout{}.place({{&a, 550, 2080}, {&none, 10, 10}}));

    // Keywords a profile says are wrong count as missing.
    FV_CHECK(!DetsecLayout{{"DETSEC"}}.place({{&a, 550, 2080}}));
    const auto noData = DetsecLayout{{"DATASEC"}}.place({{&a, 550, 2080}});
    FV_CHECK(noData && noData->front().crop == (PixelRect{0, 549, 0, 2079}));
    FV_CHECK(autoLayout({{&a, 550, 2080}, {&none, 10, 10}}).name == "grid");
    FV_CHECK(autoLayout({{&a, 550, 2080}, {&b, 550, 2080}}).name == "DETSEC");
}

void testGridLayout() {
    const Metadata m;
    std::vector<LayoutInput> inputs(5, LayoutInput{&m, 100, 50});
    const auto placed = GridLayout{}.place(inputs);
    FV_CHECK(placed && placed->size() == 5);
    if (!placed) return;
    // 3 columns x 2 rows, gap 8; first input at the top left.
    FV_CHECK((*placed)[0].toFrame == Affine2D::translation(0, 58));
    FV_CHECK((*placed)[2].toFrame == Affine2D::translation(216, 58));
    FV_CHECK((*placed)[4].toFrame == Affine2D::translation(108, 0));
    FV_CHECK(!(*placed)[0].crop);
}

std::shared_ptr<ImageDocument> ramp(std::size_t w, std::size_t h, std::uint16_t base) {
    dip::Image img({w, h}, 1, dip::DT_UINT16);
    auto* p = static_cast<std::uint16_t*>(img.Origin());
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) p[y * w + x] = static_cast<std::uint16_t>(base + x);
    return std::make_shared<ImageDocument>(img);
}

void testOrientLayer() {
    // A 20 x 10 layer placed at frame x = 100 (pixel centres on integers).
    Layer layer;
    layer.document = ramp(20, 10, 0);
    layer.toFrame = Affine2D::translation(100.0, 50.0);
    const Affine2D start = layer.toFrame;
    const Bounds b0 = layer.frameBounds();

    // Composition: p * q applies q first.
    const Affine2D shift = Affine2D::translation(1.0, 2.0);
    FV_CHECK((shift * orientationStep(Orientation::FlipHorizontal)).apply(3.0, 4.0) == std::make_pair(-2.0, 6.0));

    // Flips keep the box and mirror the pixels within it.
    orientLayer(layer, orientationStep(Orientation::FlipHorizontal));
    Bounds b = layer.frameBounds();
    FV_CHECK(b.xMin == b0.xMin && b.xMax == b0.xMax && b.yMin == b0.yMin && b.yMax == b0.yMax);
    FV_CHECK(layer.toFrame.apply(0.0, 0.0) == std::make_pair(119.0, 50.0));   // pixel 0 at the right end
    orientLayer(layer, orientationStep(Orientation::FlipHorizontal));
    FV_CHECK(layer.toFrame == start);

    // A quarter turn left: 10 wide, 20 high, lower-left corner kept, and
    // pixel (0, 0) (bottom left) goes to the bottom right.
    orientLayer(layer, orientationStep(Orientation::RotateLeft));
    b = layer.frameBounds();
    FV_CHECK(b.xMin == b0.xMin && b.yMin == b0.yMin && b.xMax == b0.xMin + 10.0 && b.yMax == b0.yMin + 20.0);
    FV_CHECK(layer.toFrame.apply(0.0, 0.0) == std::make_pair(109.0, 50.0));
    FV_CHECK(layer.toFrame.apply(19.0, 0.0) == std::make_pair(109.0, 69.0));   // x now runs up
    // ... and back.
    orientLayer(layer, orientationStep(Orientation::RotateRight));
    FV_CHECK(layer.toFrame == start);

    // Four turns, or two flips and a half turn, are the identity.
    for (int i = 0; i < 4; ++i) orientLayer(layer, orientationStep(Orientation::RotateRight));
    FV_CHECK(layer.toFrame == start);
    orientLayer(layer, orientationStep(Orientation::FlipHorizontal));
    orientLayer(layer, orientationStep(Orientation::FlipVertical));
    orientLayer(layer, orientationStep(Orientation::RotateLeft));
    orientLayer(layer, orientationStep(Orientation::RotateLeft));
    FV_CHECK(layer.toFrame == start);

    // The whole image is the anchor, not the crop.
    layer.crop = PixelRect{5, 19, 0, 9};
    orientLayer(layer, orientationStep(Orientation::FlipHorizontal));
    FV_CHECK(layer.toFrame.apply(0.0, 0.0) == std::make_pair(119.0, 50.0));
}

void testFrameHitTest() {
    // Two 20 x 10 layers; DATASEC [3:18,1:10]; side by side via DETSEC.
    Frame frame;
    for (int i = 0; i < 2; ++i) {
        Layer layer;
        layer.name = "L" + std::to_string(i);
        layer.document = ramp(20, 10, static_cast<std::uint16_t>(1000 * i));
        layer.toFrame = Affine2D::translation(16.0 * i - 2.0, 0.0);   // data pixel 2 -> frame 16 i
        layer.crop = PixelRect{2, 17, 0, 9};
        frame.layers().push_back(layer);
    }
    const Bounds b = frame.bounds();
    FV_CHECK(b.xMin == -0.5 && b.xMax == 31.5 && b.yMin == -0.5 && b.yMax == 9.5);

    auto hit = frame.hitTest(0.0, 0.0);
    FV_CHECK(hit && hit->layer == 0 && hit->pixelX == 2 && hit->pixelY == 0);
    // Frame x = 17 lies in layer 0's (cropped) overscan; it belongs to layer 1.
    hit = frame.hitTest(17.0, 3.0);
    FV_CHECK(hit && hit->layer == 1 && hit->pixelX == 3 && hit->pixelY == 3);
    FV_CHECK(!frame.hitTest(40.0, 3.0));
    FV_CHECK(!frame.hitTest(5.0, 10.0));

    frame.layers()[1].visible = false;
    FV_CHECK(!frame.hitTest(17.0, 3.0));
    FV_CHECK(frame.bounds().xMax == 15.5);
    FV_CHECK(frame.planeCount() == 1);
}

void testMultiPlaneStats() {
    const auto a = ramp(10, 1, 0);      // 0..9
    const auto b = ramp(10, 1, 100);    // 100..109
    const std::vector<PlaneView> views{planeView(*a), planeView(*b)};
    const PlaneStats s = planeStats(views);
    FV_CHECK(s.min == 0 && s.max == 109 && s.validCount == 20);
    const Levels mm = autoLevels(views, AutoLevelMode::MinMax);
    FV_CHECK(mm.low == 0 && mm.high == 109);
    const Histogram h = computeHistogram(views, 0, 110, 11);
    FV_CHECK(h.counts[0] == 10 && h.counts[10] == 10 && h.counts[5] == 0);

    StretchedHistogram sum;
    sum.add(computeStretchedHistogram(views[0], {0, 9}, Stretch::Linear, 4));
    sum.add(computeStretchedHistogram(views[1], {100, 109}, Stretch::Linear, 4));
    FV_CHECK(sum.total == 20 && sum.below == 0 && sum.counts.size() == 4);
}

/// File like a small CCD: four 20 x 10 amplifiers, DATASEC [3:18,1:10],
/// placed in a 2 x 2 detector of 32 x 20 with mirrored readouts.
fs::path writeMosaicFile(bool withDetsec) {
    const fs::path path = tempDir() / (withDetsec ? "ccd.fits" : "nodetsec.fits");
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, ("!" + path.string()).c_str(), &status);
    fits_create_img(f, BYTE_IMG, 0, nullptr, &status);   // empty primary
    const char* detsec[] = {"[1:16,1:10]", "[32:17,1:10]", "[1:16,20:11]", "[32:17,20:11]"};
    for (int amp = 0; amp < 4; ++amp) {
        long axes[2] = {20, 10};
        fits_create_img(f, USHORT_IMG, 2, axes, &status);
        std::vector<unsigned short> px(200);
        for (int y = 0; y < 10; ++y)
            for (int x = 0; x < 20; ++x) px[static_cast<std::size_t>(y * 20 + x)] = static_cast<unsigned short>(1000 * amp + x);
        fits_write_img(f, TUSHORT, 1, 200, px.data(), &status);
        std::string name = "Amp" + std::to_string(amp);
        fits_update_key(f, TSTRING, "EXTNAME", name.data(), nullptr, &status);
        char datasec[] = "[3:18,1:10]";
        fits_update_key(f, TSTRING, "DATASEC", datasec, nullptr, &status);
        if (withDetsec) {
            std::string d = detsec[amp];
            fits_update_key(f, TSTRING, "DETSEC", d.data(), nullptr, &status);
        }
    }
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

void testFitsMosaic() {
    io::FitsFile file = io::FitsFile::open(writeMosaicFile(true).string());
    FV_CHECK((io::mosaicHdus(file) == std::vector<int>{1, 2, 3, 4}));
    const Frame frame = io::loadFitsMosaic(file);
    FV_CHECK(frame.layoutName() == "DETSEC");
    FV_CHECK(frame.layers().size() == 4);
    FV_CHECK(frame.layers()[2].name == "Amp2" && frame.layers()[2].source.hdu == 3);
    const Bounds b = frame.bounds();
    FV_CHECK(b.xMin == -0.5 && b.xMax == 31.5 && b.yMin == -0.5 && b.yMax == 19.5);

    // Frame (31, 0) is detector pixel (32, 1): amp 1, mirrored in x, so its
    // first data column (FITS 3, value 1000 + 2).
    auto hit = frame.hitTest(31.0, 0.0);
    FV_CHECK(hit && hit->layer == 1 && hit->pixelX == 2 && hit->pixelY == 0);
    if (hit) {
        const PlaneView view = planeView(*frame.layers()[hit->layer].document);
        FV_CHECK(sampleAt(view, 2, 0) == 1002.0);
    }
    // Frame (0, 19) is the top-left: amp 2, mirrored in y -> its row 0.
    hit = frame.hitTest(0.0, 19.0);
    FV_CHECK(hit && hit->layer == 2 && hit->pixelX == 2 && hit->pixelY == 0);

    // DATASEC of every amplifier lands exactly on its DETSEC.
    const auto regions = io::frameSectionRegions(frame);
    std::size_t datasecs = 0;
    for (const Region& r : regions) {
        if (r.name != "DATASEC") continue;
        ++datasecs;
        FV_CHECK(r.width() == 16.0 && r.height() == 10.0);
        FV_CHECK(r.xMin == -0.5 || r.xMin == 15.5);
        FV_CHECK(r.yMin == -0.5 || r.yMin == 9.5);
    }
    FV_CHECK(datasecs == 4);
    FV_CHECK(regions.front().description.rfind("Amp0", 0) == 0);

    // Sections a layer's profile ignores are not regions; the others stay.
    Frame ignoring = frame;
    ignoring.layers()[0].ignoredSections = {"DATASEC", "DETSEC"};
    const auto kept = io::frameSectionRegions(ignoring);
    const auto count = [](const std::vector<Region>& all, const std::string& name, int layer) {
        return std::count_if(all.begin(), all.end(), [&](const Region& r) { return r.name == name && r.layer == layer; });
    };
    FV_CHECK(count(regions, "DATASEC", 0) == 1 && count(regions, "DETSEC", 0) == 1);
    FV_CHECK(count(kept, "DATASEC", 0) == 0 && count(kept, "DETSEC", 0) == 0);
    FV_CHECK(count(kept, "DATASEC", 1) == 1 && count(kept, "DETSEC", 1) == 1);

    // Layer outlines: round each layer's pixels shown (its DATASEC here),
    // labelled by the label given or the layer's name, hidden at first.
    Frame labelled = frame;
    labelled.layers()[0].label = "A";
    labelled.layers()[2].label = "C";
    auto outlines = io::layerOutlineRegions(labelled);
    FV_CHECK(outlines.size() == 4);
    for (const Region& r : outlines) {
        FV_CHECK(r.name == kLayerOutlinesName && r.source == kLayerOutlinesSource && !r.visible && r.centreLabel);
        FV_CHECK(r.width() == 16.0 && r.height() == 10.0);
    }
    FV_CHECK(outlines[0].shownLabel() == "A" && outlines[1].shownLabel() == "Amp1" && outlines[3].shownLabel() == "Amp3");
    FV_CHECK(outlines[0].layer == 0 && outlines[3].layer == 3);
    Frame hidden = frame;
    hidden.layers()[1].visible = false;
    outlines = io::layerOutlineRegions(hidden);
    FV_CHECK(outlines.size() == 3 && outlines[1].layer == 2);
    // One layer: nothing to tell apart.
    Frame single;
    single.layers().push_back(frame.layers()[0]);
    FV_CHECK(io::layerOutlineRegions(single).empty());

    // Without DETSEC the same file falls back to a grid of whole images.
    io::FitsFile plain = io::FitsFile::open(writeMosaicFile(false).string());
    const Frame grid = io::loadFitsMosaic(plain);
    FV_CHECK(grid.layoutName() == "grid");
    FV_CHECK(!grid.layers()[0].crop);
}

// A mosaic placed from its headers first, its pixels read afterwards (as
// the window shows a large one while it loads).
void testPlannedMosaic() {
    io::FitsFile file = io::FitsFile::open(writeMosaicFile(true).string());
    const Frame whole = io::loadFitsMosaic(file);
    std::vector<io::ImageFile*> files{&file};
    const std::optional<Frame> planned = io::planFitsMosaic(files);
    FV_CHECK(planned.has_value());
    if (!planned) return;
    FV_CHECK(planned->layoutName() == whole.layoutName());
    FV_CHECK(planned->layers().size() == whole.layers().size());
    for (std::size_t i = 0; i < planned->layers().size() && i < whole.layers().size(); ++i) {
        const Layer& p = planned->layers()[i];
        const Layer& w = whole.layers()[i];
        FV_CHECK(p.pending() && !w.pending() && p.hasPixels());
        FV_CHECK(p.name == w.name && p.source == w.source);
        FV_CHECK(p.width() == w.width() && p.height() == w.height());
        FV_CHECK(p.toFrame == w.toFrame && p.crop == w.crop);
        FV_CHECK(p.metadata().value("DETSEC") == w.metadata().value("DETSEC"));
    }
    const Bounds a = planned->bounds(), b = whole.bounds();
    FV_CHECK(a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax);
    // Nothing to sample yet; the sections' outlines are there already.
    FV_CHECK(!planned->hitTest(31.0, 0.0) || planned->layers()[planned->hitTest(31.0, 0.0)->layer].pending());
    FV_CHECK(io::frameSectionRegions(*planned).size() == io::frameSectionRegions(whole).size());

    // Each layer read, once, the size planned.
    std::vector<int> seen(planned->layers().size(), 0);
    std::mutex mutex;
    io::readPlannedLayers(*planned, files, [&](std::size_t i, std::shared_ptr<ImageDocument> doc) {
        const std::lock_guard<std::mutex> lock(mutex);
        FV_CHECK(i < seen.size() && doc);
        if (i >= seen.size() || !doc) return;
        ++seen[i];
        FV_CHECK(doc->width() == planned->layers()[i].width() && doc->height() == planned->layers()[i].height());
        FV_CHECK(sampleAt(planeView(*doc), 2, 0) == 1000.0 * static_cast<double>(i) + 2.0);
    });
    for (int n : seen) FV_CHECK(n == 1);

    // Given up before it starts: nothing read.
    std::size_t read = 0;
    io::readPlannedLayers(*planned, files, [&](std::size_t, std::shared_ptr<ImageDocument>) { ++read; },
                          [] { return true; });
    FV_CHECK(read == 0);
}

} // namespace

int main() {
    test::run("affine maps and bounds", testAffine);
    test::run("DETSEC layout", testDetsecLayout);
    test::run("grid layout", testGridLayout);
    test::run("layer orientation", testOrientLayer);
    test::run("frame hit test", testFrameHitTest);
    test::run("multi-plane statistics", testMultiPlaneStats);
    test::run("FITS mosaic", testFitsMosaic);
    test::run("FITS mosaic planned, then read", testPlannedMosaic);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
