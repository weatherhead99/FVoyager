// Images read in parts from disk (docs/DESIGN.md, milestone 7, step 4):
// ImageFile::readRegion for FITS and HDF5, FilePixels' tiles, cut-outs,
// the whole-read limit and the analyses of its frame server.

#include "testing.h"

#include "fv/core/Analysis.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Roi.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/Pyramid.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/FitsMosaic.h"
#include "fv/core/io/Hdf5File.h"

#include <fitsio.h>
#include <hdf5.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

constexpr long kW = 700, kH = 600, kPlanes = 2;

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-parts-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

/// Pixel (x, y) of plane p: distinct everywhere, so reads can be checked.
float value(long x, long y, long p) { return static_cast<float>(x + 1000 * y + 1000000 * p); }

/// An int32 cube kW × kH × kPlanes with BLANK at (5, 7) of plane 0.
std::string writeFits() {
    const std::string path = (tempDir() / "cube.fits").string();
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, ("!" + path).c_str(), &status);
    long axes[3] = {kW, kH, kPlanes};
    fits_create_img(f, LONG_IMG, 3, axes, &status);
    long blank = -999;
    fits_update_key(f, TLONG, "BLANK", &blank, nullptr, &status);
    std::vector<int> px(static_cast<std::size_t>(kW * kH * kPlanes));
    for (long p = 0; p < kPlanes; ++p)
        for (long y = 0; y < kH; ++y)
            for (long x = 0; x < kW; ++x) px[static_cast<std::size_t>((p * kH + y) * kW + x)] = static_cast<int>(value(x, y, p));
    px[static_cast<std::size_t>(7 * kW + 5)] = -999;
    fits_write_img(f, TINT, 1, static_cast<LONGLONG>(px.size()), px.data(), &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

/// The same as a float32 HDF5 dataset /cube (planes slowest), chunked.
std::string writeHdf5() {
    const std::string path = (tempDir() / "cube.h5").string();
    const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    const hsize_t dims[3] = {kPlanes, kH, kW};
    const hid_t space = H5Screate_simple(3, dims, nullptr);
    const hid_t plist = H5Pcreate(H5P_DATASET_CREATE);
    const hsize_t chunk[3] = {1, 64, 64};
    H5Pset_chunk(plist, 3, chunk);
    const hid_t set = H5Dcreate2(file, "cube", H5T_NATIVE_FLOAT, space, H5P_DEFAULT, plist, H5P_DEFAULT);
    std::vector<float> px(static_cast<std::size_t>(kW * kH * kPlanes));
    for (long p = 0; p < kPlanes; ++p)
        for (long y = 0; y < kH; ++y)
            for (long x = 0; x < kW; ++x) px[static_cast<std::size_t>((p * kH + y) * kW + x)] = value(x, y, p);
    px[static_cast<std::size_t>(7 * kW + 5)] = std::nanf("");
    H5Dwrite(set, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, px.data());
    H5Dclose(set);
    H5Pclose(plist);
    H5Sclose(space);
    H5Fclose(file);
    return path;
}

void checkRegions(io::ImageFile& file, int hdu) {
    FV_CHECK(file.canReadRegion(hdu));
    // A rect of plane 1, every pixel.
    std::vector<float> out(30 * 20);
    file.readRegion(hdu, 1, 100, 200, 30, 20, 1, out.data());
    bool same = true;
    for (long y = 0; y < 20; ++y)
        for (long x = 0; x < 30; ++x) same = same && out[static_cast<std::size_t>(y * 30 + x)] == value(100 + x, 200 + y, 1);
    FV_CHECK(same);
    // Every 4th pixel of plane 0: ceil(70/4) x ceil(50/4), the blank as NaN.
    std::vector<float> sampled(18 * 13);
    file.readRegion(hdu, 0, 1, 3, 70, 50, 4, sampled.data());
    FV_CHECK(std::isnan(sampled[1 * 18 + 1]));   // (5, 7)
    FV_CHECK(sampled[2 * 18 + 3] == value(13, 11, 0));
    FV_CHECK(sampled[12 * 18 + 17] == value(69, 51, 0));
    // Outside the image: refused.
    bool threw = false;
    try {
        file.readRegion(hdu, 0, kW - 5, 0, 10, 1, 1, out.data());
    } catch (const std::exception&) {
        threw = true;
    }
    FV_CHECK(threw);
}

void testRegions() {
    io::FitsFile fits = io::FitsFile::open(writeFits());
    checkRegions(fits, 0);
    io::Hdf5File h5 = io::Hdf5File::open(writeHdf5());
    const int set = h5.findHdu("/cube");
    FV_CHECK(set >= 0);
    if (set >= 0) checkRegions(h5, set);
}

/// Waits (up to 10 s) until the tile is ready.
PlaneView await(const TileSource& source, const TileIndex& t, std::shared_ptr<const void>& keep) {
    for (int i = 0; i < 1000; ++i) {
        const PlaneView v = source.readyTile(t, keep);
        if (v.valid()) return v;
        source.request({t}, {});
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return {};
}

void testFilePixels() {
    const std::string path = writeFits();
    // Read in parts above 0 bytes: everything. (A lease is the file for
    // one thread at a time: let it go before tiles are read.)
    io::ReadLimits::set({1e-9, 50.0});
    std::shared_ptr<io::FilePixels> pixels;
    {
        const io::FileCache::Lease file = io::FileCache::shared().open(path);
        FV_CHECK(io::readsInParts(*file, 0));
        pixels = io::FilePixels::open(*file, 0);
    }
    FV_CHECK(pixels->width() == kW && pixels->height() == kH && pixels->planeCount() == kPlanes);
    FV_CHECK(pixels->bytes() == static_cast<std::size_t>(kW * kH * kPlanes * 4));
    FV_CHECK(pixels->metadata().value("BLANK") == "-999");

    // Level 0 from the file; level 1 first sampled, exact once computed.
    const auto source = pixels->tiles(1);
    FV_CHECK(source->levelCount() == 3);   // 700 x 600 -> 350 x 300 -> 175 x 150
    std::shared_ptr<const void> keep;
    PlaneView v = await(*source, {0, 1, 0}, keep);
    FV_CHECK(v.valid() && v.width == 256 && sampleAt(v, 3, 2) == value(259, 2, 1));
    v = await(*source, {2, 0, 0}, keep);
    FV_CHECK(v.valid() && v.width == 175 && v.height == 150);
    // Exact (level ≤ kExactLevels): the mean of the 4×4 block, not a sample.
    for (int i = 0; i < 500; ++i) {
        v = source->readyTile({2, 0, 0}, keep);
        if (sampleAt(v, 10, 10) && *sampleAt(v, 10, 10) != value(40, 40, 1)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    double mean = 0;
    for (long y = 40; y < 44; ++y)
        for (long x = 40; x < 44; ++x) mean += value(x, y, 1) / 16.0;
    FV_CHECK(sampleAt(v, 10, 10) && std::abs(*sampleAt(v, 10, 10) - mean) < 1e-2 * std::abs(mean));

    // A cut-out, and the analyses through the layer.
    const auto cut = pixels->readCutout({4, 9, 6, 8}, 0);
    FV_CHECK(cut->width() == 6 && cut->height() == 3);
    const auto blank = sampleAt(planeView(*cut), 1, 1);   // (5, 7)
    FV_CHECK(!blank || std::isnan(*blank));
    Frame frame;
    Layer layer;
    layer.name = "cube";
    layer.source = SourceRef{path, 0};
    layer.remote = pixels;
    frame.layers().push_back(layer);
    FV_CHECK(io::filePixels(frame.layers()[0]) == pixels);
    Region box;
    box.xMin = 99.5;
    box.xMax = 109.5;
    box.yMin = 199.5;
    box.yMax = 209.5;
    const RoiStats stats = roiStats(frame, box, 1);
    double expected = 0;
    for (long y = 200; y < 210; ++y)
        for (long x = 100; x < 110; ++x) expected += value(x, y, 1) / 100.0;
    FV_CHECK(stats.count == 100 && std::abs(stats.mean - expected) < 1e-6 * expected);
    HistogramSpec spec;
    spec.bins.rule = BinRule::Count;
    spec.bins.count = 10;
    const FrameHistogram h = frameHistogram(frame, 0, std::nullopt, spec);
    FV_CHECK(h.histogram.total == static_cast<std::uint64_t>(kW * kH - 1));   // all but the blank

    // Tiles for the remote API, read now: level 0 in the file's type, a
    // coarser one the mean of its block, over the part shown (a crop).
    const auto method = meanDownsampler();
    const PixelRect all{0, kW - 1, 0, kH - 1};
    const dip::Image t0 = pixels->tile(1, all, 0, 1, 0, *method);
    FV_CHECK(t0.DataType() == dip::DT_SINT32 && t0.Size(0) == 256 && t0.Size(1) == 256);
    FV_CHECK(static_cast<const std::int32_t*>(t0.Origin())[2 * t0.Stride(1) + 3] == value(259, 2, 1));
    const PixelRect shown{10, kW - 1, 20, kH - 1};   // 690 x 580: level 1 is 345 x 290
    const dip::Image t1 = pixels->tile(1, shown, 1, 1, 0, *method);
    FV_CHECK(t1.DataType() == dip::DT_SFLOAT && t1.Size(0) == 345 - 256 && t1.Size(1) == 256);
    // Pixel (3, 4) of tile (1, 0): level-0 shown (2*(256+3), 2*4) = image (528, 28).
    double block = 0;
    for (long y = 28; y < 30; ++y)
        for (long x = 528; x < 530; ++x) block += value(x, y, 1) / 4.0;
    const float got = static_cast<const float*>(t1.Origin())[4 * t1.Stride(1) + 3];
    FV_CHECK(std::abs(got - block) < 1e-5 * block);
    bool outside = false;
    try {
        pixels->tile(1, shown, 1, 2, 0, *method);
    } catch (const std::out_of_range&) {
        outside = true;
    }
    FV_CHECK(outside);

    // Whole reads within the limit, refused above it.
    FV_CHECK(pixels->readWhole()->width() == static_cast<std::size_t>(kW));
    io::ReadLimits::set({1e-9, 1e-9});
    bool refused = false;
    try {
        pixels->readWhole();
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("files.whole_read_limit") != std::string::npos;
    }
    FV_CHECK(refused);
    io::ReadLimits::set({});
    FV_CHECK(!io::readsInParts(*io::FileCache::shared().open(path), 0));   // 20 % of memory: a small file loads whole
}

/// Sources of one plane with different downsampling methods, at the same
/// time: each gets its own coarser levels.
void testDownsamplingMethods() {
    const std::string path = writeFits();
    io::ReadLimits::set({1e-9, 50.0});
    std::shared_ptr<io::FilePixels> pixels;
    {
        const io::FileCache::Lease file = io::FileCache::shared().open(path);
        pixels = io::FilePixels::open(*file, 0);
    }
    const auto brightest = pixels->tiles(1, "max");
    const auto mean = pixels->tiles(1);
    const auto nth = pixels->tiles(1, "decimate");
    FV_CHECK_THROWS(pixels->tiles(1, "nope"), std::invalid_argument);
    const TileIndex top{2, 0, 0};
    std::shared_ptr<const void> keep;
    // A sample comes first, the method's own tile after it.
    const auto settles = [&](const TileSource& source, double expected) {
        source.request({top}, [] {});
        for (int i = 0; i < 1000; ++i) {
            const PlaneView v = source.readyTile(top, keep);
            if (v.valid() && sampleAt(v, 10, 10) && std::abs(*sampleAt(v, 10, 10) - expected) < 0.2) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    FV_CHECK(settles(*brightest, value(43, 43, 1)));
    FV_CHECK(settles(*mean, (static_cast<double>(value(40, 40, 1)) + value(43, 43, 1)) / 2.0));
    FV_CHECK(settles(*nth, value(40, 40, 1)));
    FV_CHECK(settles(*brightest, value(43, 43, 1)));   // still its own

    // The same through the server's way of making them.
    const PixelRect all{0, kW - 1, 0, kH - 1};
    const auto at = [&](const char* method) {
        const dip::Image t = pixels->tile(1, all, 2, 0, 0, *findDownsampler(method));
        return static_cast<const float*>(t.Origin())[10 * t.Stride(1) + 10];
    };
    FV_CHECK(at("max") == value(43, 43, 1));
    FV_CHECK(at("decimate") == value(40, 40, 1));
    io::ReadLimits::set({});
}

/// An HDF5 file of two image datasets, both read in parts, plans as a
/// mosaic like FITS (it did not: the layers were read whole).
void testHdf5Mosaic() {
    const std::string path = (tempDir() / "two.h5").string();
    {
        const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
        const hsize_t dims[2] = {40, 50};
        std::vector<float> px(40 * 50, 1.0f);
        for (const char* name : {"a", "b"}) {
            const hid_t space = H5Screate_simple(2, dims, nullptr);
            const hid_t set = H5Dcreate2(file, name, H5T_NATIVE_FLOAT, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            H5Dwrite(set, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, px.data());
            H5Dclose(set);
            H5Sclose(space);
        }
        H5Fclose(file);
    }
    io::Hdf5File h5 = io::Hdf5File::open(path);
    std::vector<io::ImageFile*> files{&h5};
    FV_CHECK(!io::planFitsMosaic(files));   // progressive plans stay FITS only
    const auto planned = io::planFitsMosaic(files, {}, /*anyFormat=*/true);
    FV_CHECK(planned && planned->layers().size() == 2);
    if (planned && planned->layers().size() == 2) {
        FV_CHECK(planned->layers()[0].width() == 50 && planned->layers()[0].height() == 40);
        std::size_t read = 0;
        io::readPlannedLayers(*planned, files, [&](std::size_t, std::shared_ptr<ImageDocument> d) {
            read += d->width() == 50 && d->height() == 40;
        });
        FV_CHECK(read == 2);
    }
}

} // namespace

int main() {
    test::run("regions of FITS and HDF5 images", testRegions);
    test::run("an image read in parts", testFilePixels);
    test::run("downsampling methods", testDownsamplingMethods);
    test::run("an HDF5 mosaic planned", testHdf5Mosaic);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
