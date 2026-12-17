// Trimming by regions: show only a region, cut one off an edge; per layer
// in mosaics.

#include "testing.h"

#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Trim.h"
#include "fv/core/io/FitsMosaic.h"
#include "fv/core/io/FitsSections.h"

#include <memory>

using namespace fv;

namespace {

std::shared_ptr<ImageDocument> amp(const std::string& datasec, const std::string& biassec) {
    dip::Image img({20, 10}, 1, dip::DT_SFLOAT);
    img.Fill(1.0);
    Metadata m;
    m.append({"DATASEC", datasec, ""});
    m.append({"BIASSEC", biassec, ""});
    return std::make_shared<ImageDocument>(img, m);
}

// Data columns 3..16 (FITS 4:17), prescan 0..2, overscan 17..19.
constexpr PixelRect kData{3, 16, 0, 9};

void testTrimOff() {
    const PixelRect all{0, 19, 0, 9};
    // A strip at the right or left edge.
    FV_CHECK((trimOff(all, {17, 19, 0, 9}) == PixelRect{0, 16, 0, 9}));
    FV_CHECK((trimOff(all, {0, 2, 0, 9}) == PixelRect{3, 19, 0, 9}));
    // Rows at the top; a strip that is not full height still cuts columns.
    FV_CHECK((trimOff(all, {0, 19, 8, 9}) == PixelRect{0, 19, 0, 7}));
    FV_CHECK((trimOff(all, {17, 19, 0, 7}) == PixelRect{0, 16, 0, 9}));
    // Outside: unchanged; inside: impossible; everything: impossible.
    FV_CHECK(trimOff({3, 16, 0, 9}, {17, 19, 0, 9}) == (PixelRect{3, 16, 0, 9}));
    FV_CHECK(!trimOff(all, {5, 6, 3, 4}));
    FV_CHECK(!trimOff(all, {0, 30, 0, 30}));
}

void testSingle() {
    const Frame f = Frame::single(amp("[4:17,1:10]", "[18:20,1:10]"));
    const auto regions = io::headerSectionRegions(f.layers()[0].document->metadata());
    FV_CHECK(layerRegionPixels(f, 0, regions, "DATASEC") == kData);
    // Show only DATASEC.
    TrimResult r = applyTrims(f, {std::nullopt}, regions, {{TrimMode::ShowOnly, "DATASEC"}});
    FV_CHECK(r.crops.size() == 1 && r.crops[0] == kData && r.notes.empty());
    // Trim off the overscan: the prescan stays.
    r = applyTrims(f, {std::nullopt}, regions, {{TrimMode::Remove, "BIASSEC"}});
    FV_CHECK((r.crops[0] == PixelRect{0, 16, 0, 9}));
    // An ROI in the middle cannot be trimmed off.
    std::vector<Region> withRoi = regions;
    withRoi.push_back(Region::pixelRect("roi1", 8, 9, 2, 3));
    r = applyTrims(f, {std::nullopt}, withRoi, {{TrimMode::Remove, "BIASSEC"}, {TrimMode::Remove, "roi1"}});
    FV_CHECK((r.crops[0] == PixelRect{0, 16, 0, 9}) && r.notes.size() == 1);
    // A missing region: no change.
    r = applyTrims(f, {std::nullopt}, regions, {{TrimMode::ShowOnly, "TRIMSEC"}});
    FV_CHECK(!r.crops[0]);
}

void testMosaic() {
    // Two amplifiers side by side; the second is mirrored (overscan on the
    // left in its own pixels) and placed so that its DATASEC is at frame x 14..27.
    Frame f;
    Layer a{"A", {}, amp("[4:17,1:10]", "[18:20,1:10]"), Affine2D::translation(-3, 0), std::nullopt, true, nullptr};
    Layer b{"B", {}, amp("[4:17,1:10]", "[1:3,1:10]"), {-1, 0, 0, 1, 30, 0}, std::nullopt, true, nullptr};
    f.layers() = {a, b};
    const auto regions = io::frameSectionRegions(f);
    FV_CHECK(regions.size() == 4 && regions[0].layer == 0 && regions[3].layer == 1);
    // Each layer by its own sections (B's DATASEC in frame coordinates covers part of A's image too).
    FV_CHECK(layerRegionPixels(f, 0, regions, "DATASEC") == kData);
    FV_CHECK(layerRegionPixels(f, 1, regions, "DATASEC") == kData);
    FV_CHECK((layerRegionPixels(f, 1, regions, "BIASSEC") == PixelRect{0, 2, 0, 9}));
    TrimResult r = applyTrims(f, {std::nullopt, std::nullopt}, regions, {{TrimMode::Remove, "BIASSEC"}});
    FV_CHECK((r.crops[0] == PixelRect{0, 16, 0, 9}) && (r.crops[1] == PixelRect{3, 19, 0, 9}));
    // An ROI over A only, where B's hidden overscan lies underneath.
    std::vector<Region> withRoi = regions;
    withRoi.push_back(Region::pixelRect("roi1", 9, 13, 0, 9));   // frame x 9..13: A's columns 12..16; B's 17..21
    const std::vector<std::optional<PixelRect>> base{kData, kData};
    FV_CHECK((layerRegionPixels(f, 0, withRoi, "roi1", base[0]) == PixelRect{12, 16, 0, 9}));
    FV_CHECK(layerRegionPixels(f, 1, withRoi, "roi1", base[1]).empty());
    r = applyTrims(f, base, withRoi, {{TrimMode::ShowOnly, "roi1"}});
    FV_CHECK((r.crops[0] == PixelRect{12, 16, 0, 9}) && r.crops[1] == kData);
}

} // namespace

int main() {
    fv::test::run("trimOff", testTrimOff);
    fv::test::run("single image", testSingle);
    fv::test::run("mosaic", testMosaic);
    return fv::test::report();
}
