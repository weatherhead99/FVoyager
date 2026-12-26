// Resolution pyramids: level sizes, mean downsampling across tile edges,
// partial blocks and blank pixels, level-0 views, the tile cache and the
// downsampler registry.

#include "testing.h"

#include "fv/core/Display.h"
#include "fv/core/Pyramid.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

using namespace fv;

namespace {

template <typename T>
struct TestPlane {
    std::shared_ptr<std::vector<T>> pixels;
    PlaneView view;

    TestPlane(std::size_t w, std::size_t h) : pixels(std::make_shared<std::vector<T>>(w * h)) {
        view.data = pixels->data();
        view.type = dip::DataType(T{});
        view.width = w;
        view.height = h;
        view.strideX = 1;
        view.strideY = static_cast<std::ptrdiff_t>(w);
    }
    T& at(std::size_t x, std::size_t y) { return (*pixels)[y * view.width + x]; }
    Pyramid pyramid(std::shared_ptr<const Downsampler> m = meanDownsampler()) const {
        return Pyramid(view, pixels, std::move(m));
    }
};

/// Pixel (x, y) of a level, through its tile.
double pixel(const Pyramid& p, std::size_t level, std::size_t x, std::size_t y) {
    const std::size_t T = Pyramid::kTileSize;
    std::shared_ptr<const PyramidTile> keep;
    const PlaneView v = p.tileView(level, x / T, y / T, keep);
    const auto* data = static_cast<const float*>(v.data);
    return data[(y % T) * static_cast<std::size_t>(v.strideY) + (x % T)];
}

void testLevelSizes() {
    TestPlane<float> a(1000, 600);
    const Pyramid p = a.pyramid();
    FV_CHECK(p.levelCount() == 3);
    FV_CHECK(p.width(1) == 500 && p.height(1) == 300);
    FV_CHECK(p.width(2) == 250 && p.height(2) == 150);
    FV_CHECK(p.tilesX(0) == 4 && p.tilesY(0) == 3);
    FV_CHECK(p.tilesX(1) == 2 && p.tilesY(1) == 2);
    FV_CHECK(p.tilesX(2) == 1 && p.tilesY(2) == 1);

    TestPlane<float> b(256, 256);
    FV_CHECK(b.pyramid().levelCount() == 1);
    TestPlane<float> c(257, 3);   // odd sizes round up
    const Pyramid pc = c.pyramid();
    FV_CHECK(pc.levelCount() == 2 && pc.width(1) == 129 && pc.height(1) == 2);
}

void testMeanAcrossTiles() {
    // Several tiles on levels 0-2; full 4×4 blocks, so level 2 is the mean
    // of each block of 16 source pixels.
    const std::size_t w = 1600, h = 1200;
    TestPlane<std::uint16_t> a(w, h);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) a.at(x, y) = static_cast<std::uint16_t>((x * 7 + y * 13) % 1000);
    const Pyramid p = a.pyramid();
    FV_CHECK(p.levelCount() == 4);
    for (std::size_t level : {1u, 2u}) {
        const std::size_t s = Pyramid::scale(level);
        // Points on both sides of tile edges, and the far corner.
        for (std::size_t x : {std::size_t{0}, std::size_t{255}, std::size_t{256}, p.width(level) - 1}) {
            for (std::size_t y : {std::size_t{0}, std::size_t{255}, std::size_t{256}, p.height(level) - 1}) {
                if (x >= p.width(level) || y >= p.height(level)) continue;
                double sum = 0.0;
                for (std::size_t j = 0; j < s; ++j)
                    for (std::size_t i = 0; i < s; ++i) sum += a.at(x * s + i, y * s + j);
                FV_CHECK_NEAR(pixel(p, level, x, y), sum / static_cast<double>(s * s), 1e-3);
            }
        }
    }
}

void testPartialBlocksAndBlanks() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    TestPlane<float> a(300, 5);   // 2 levels; odd height: the last row of level 1 has one source row
    for (std::size_t y = 0; y < 5; ++y)
        for (std::size_t x = 0; x < 300; ++x) a.at(x, y) = static_cast<float>(10 * y + x % 4);
    a.at(0, 0) = nan;                 // one of four invalid: mean of the other three
    a.at(2, 0) = a.at(3, 0) = a.at(2, 1) = a.at(3, 1) = nan;   // all four invalid
    const Pyramid p = a.pyramid();
    FV_CHECK(p.height(1) == 3);
    FV_CHECK_NEAR(pixel(p, 1, 0, 0), (1.0 + 10.0 + 11.0) / 3.0, 1e-5);
    FV_CHECK(std::isnan(pixel(p, 1, 1, 0)));
    FV_CHECK_NEAR(pixel(p, 1, 2, 2), (40.0 + 41.0) / 2.0, 1e-5);   // row 4 only

    // An integer blank value counts as no data.
    TestPlane<std::int16_t> b(400, 2);
    b.view.blank = -1;
    for (std::size_t x = 0; x < 400; ++x) b.at(x, 0) = b.at(x, 1) = 8;
    b.at(0, 0) = b.at(1, 0) = b.at(0, 1) = -1;
    const Pyramid pb = b.pyramid();
    FV_CHECK_NEAR(pixel(pb, 1, 0, 0), 8.0, 1e-6);
    FV_CHECK_NEAR(pixel(pb, 1, 1, 0), 8.0, 1e-6);
}

void testLevelZeroViews() {
    TestPlane<double> a(600, 300);
    for (std::size_t y = 0; y < 300; ++y)
        for (std::size_t x = 0; x < 600; ++x) a.at(x, y) = static_cast<double>(x + 1000 * y);
    a.view.blank = 5.0;
    const Pyramid p = a.pyramid();
    std::shared_ptr<const PyramidTile> keep;
    const PlaneView v = p.tileView(0, 2, 1, keep);
    FV_CHECK(!keep);
    FV_CHECK(v.width == 600 - 512 && v.height == 300 - 256);
    FV_CHECK(v.type == dip::DT_DFLOAT && v.blank && *v.blank == 5.0);
    const auto* data = static_cast<const double*>(v.data);
    FV_CHECK(data[0] == 512.0 + 1000.0 * 256.0);
    FV_CHECK(data[3 * v.strideY + 7] == 519.0 + 1000.0 * 259.0);
    FV_CHECK_THROWS(p.tileView(0, 3, 0, keep), std::out_of_range);
}

void testCacheEviction() {
    const std::size_t budget = Pyramid::cacheBudget();
    TestPlane<float> a(2048, 2048);
    for (std::size_t y = 0; y < 2048; ++y)
        for (std::size_t x = 0; x < 2048; ++x) a.at(x, y) = static_cast<float>(x % 17 + y % 5);
    const Pyramid p = a.pyramid();
    const double before = pixel(p, 3, 100, 200);
    Pyramid::setCacheBudget(1);   // keeps only the newest tile
    FV_CHECK(Pyramid::cacheBudget() == 1);
    FV_CHECK_NEAR(pixel(p, 3, 100, 200), before, 1e-6);   // recomputed from scratch
    FV_CHECK_NEAR(pixel(p, 1, 1000, 3), pixel(p, 1, 1000, 3), 0.0);
    Pyramid::setCacheBudget(budget);
}

void testCroppedBase() {
    // A pyramid of a crop never sees the cut-off pixels (e.g. overscan).
    TestPlane<float> a(600, 40);
    for (std::size_t y = 0; y < 40; ++y)
        for (std::size_t x = 0; x < 600; ++x) a.at(x, y) = x >= 517 ? 1000.0f : 1.0f;
    const PlaneView part = cropView(a.view, 3, 2, 514, 30);   // columns 3..516, rows 2..31
    FV_CHECK(part.width == 514 && part.height == 30);
    FV_CHECK(static_cast<const float*>(part.data) == &a.at(3, 2));
    const Pyramid p(part, a.pixels);
    FV_CHECK(p.levelCount() == 3 && p.width(1) == 257);
    FV_CHECK_NEAR(pixel(p, 1, 256, 14), 1.0, 0.0);   // the edge pixel: no overscan in it
    FV_CHECK(!cropView(a.view, 600, 0, 10, 10).valid());
    FV_CHECK(cropView(a.view, 590, 35, 100, 100).width == 10);
}

void testDecimatedViews() {
    TestPlane<std::int32_t> a(1001, 600);
    for (std::size_t y = 0; y < 600; ++y)
        for (std::size_t x = 0; x < 1001; ++x) a.at(x, y) = static_cast<std::int32_t>(x + 10000 * y);
    const PlaneView d = decimatedView(a.view, 4);
    FV_CHECK(d.width == 251 && d.height == 150);   // rounds up: column 1000 is in
    FV_CHECK(sampleAt(d, 250, 149) == 1000.0 + 10000.0 * 596.0);
    FV_CHECK(decimatedView(a.view, 1).strideX == 1);

    std::size_t factor = 0;
    auto views = sampledViews({a.view, a.view}, 2 * 1001 * 600, &factor);
    FV_CHECK(factor == 1 && views[0].width == 1001);   // fits: read whole
    views = sampledViews({a.view, a.view}, 100'000, &factor);
    FV_CHECK(factor == 4);   // 2 × 251 × 150 = 75300 ≤ 100000 < 2 × 501 × 300
    FV_CHECK(views.size() == 2 && views[1].width == 251 && views[1].height == 150);
}

void testSampledHistogramKeepsDistribution() {
    // Gaussian noise: a decimated sample keeps its spread (a mean level would
    // halve it per level), so percentiles from the sample match the full data.
    const std::size_t n = 2048;
    TestPlane<float> a(n, n);
    std::uint64_t state = 12345;
    auto uniform = [&] {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (static_cast<double>(state >> 11) + 0.5) / 9007199254740992.0;
    };
    for (std::size_t i = 0; i < n * n; ++i)
        (*a.pixels)[i] = static_cast<float>(std::sqrt(-2.0 * std::log(uniform())) * std::cos(6.283185307 * uniform()));
    std::size_t factor = 0;
    const auto sample = sampledViews({a.view}, 300'000, &factor);
    FV_CHECK(factor == 4);
    const Histogram full = computeHistogram(a.view, -4.0, 4.0, 64);
    const Histogram part = computeHistogram(sample, -4.0, 4.0, 64);
    double fullTotal = 0, partTotal = 0;
    for (std::size_t i = 0; i < 64; ++i) {
        fullTotal += static_cast<double>(full.counts[i]);
        partTotal += static_cast<double>(part.counts[i]);
    }
    for (std::size_t i = 24; i < 40; ++i)   // the bulk: within ±1 sigma
        FV_CHECK_NEAR(static_cast<double>(part.counts[i]) / partTotal, static_cast<double>(full.counts[i]) / fullTotal,
                      0.003);
    const PlaneStats s = planeStats(sample);
    FV_CHECK(s.max > 3.5 && s.min < -3.5);   // the tails are still there
}

void testBackgroundRequests() {
    TestPlane<float> a(2048, 2048);
    for (std::size_t y = 0; y < 2048; ++y)
        for (std::size_t x = 0; x < 2048; ++x) a.at(x, y) = static_cast<float>((x * 3 + y) % 101);
    auto p = std::make_shared<const Pyramid>(a.view, a.pixels);
    FV_CHECK(Pyramid::workerCount() >= 1);

    std::shared_ptr<const void> keep;
    FV_CHECK(p->readyTile({0, 7, 7}, keep).valid());     // level 0: always ready
    FV_CHECK(!p->readyTile({2, 1, 0}, keep).valid());    // not computed yet
    FV_CHECK(!p->readyTile({2, 9, 0}, keep).valid());    // no such tile

    std::mutex m;
    std::condition_variable cv;
    int arrived = 0;
    p->request({{2, 1, 0}, {3, 0, 0}, {0, 0, 0}, {9, 0, 0}}, [&] {   // level 0 and bad ones are skipped
        const std::lock_guard lock(m);
        ++arrived;
        cv.notify_all();
    });
    {
        std::unique_lock lock(m);
        cv.wait_for(lock, std::chrono::seconds(20), [&] { return arrived >= 2; });
        FV_CHECK(arrived == 2);
    }
    const PlaneView v = p->readyTile({2, 1, 0}, keep);
    FV_CHECK(v.valid() && v.width == 256 && keep != nullptr);
    double sum = 0.0;   // pixel (3, 5) of tile (1, 0) on level 2: the mean of a 4 × 4 block
    for (std::size_t j = 0; j < 4; ++j)
        for (std::size_t i = 0; i < 4; ++i) sum += a.at((256 + 3) * 4 + i, 5 * 4 + j);
    FV_CHECK_NEAR(static_cast<const float*>(v.data)[5 * v.strideY + 3], sum / 16.0, 1e-3);
    FV_CHECK(p->cachedTile(3, 0, 0) != nullptr);

    // A pyramid that goes away with work queued: the jobs are skipped.
    auto q = std::make_shared<const Pyramid>(a.view, a.pixels);
    auto late = std::make_shared<std::atomic<int>>(0);   // a job already started may outlast this function
    q->request({{1, 0, 0}, {1, 1, 0}, {1, 2, 0}, {1, 3, 0}, {2, 0, 0}, {3, 0, 0}}, [late] { ++*late; });
    q.reset();
    // An empty request cancels what is queued (whatever already started still finishes).
    auto r = std::make_shared<const Pyramid>(a.view, a.pixels);
    r->request({{1, 0, 0}, {1, 1, 0}, {1, 2, 0}, {1, 3, 0}}, [] {});
    r->request({}, {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    FV_CHECK(late->load() <= 6);

    // request needs shared ownership.
    const Pyramid onStack(a.view, a.pixels);
    FV_CHECK_THROWS(onStack.request({{1, 0, 0}}, [] {}), std::logic_error);
}

/// Many threads asking for overlapping tiles at once, reading them
/// synchronously, and dropping pyramids with work queued, under a cache small
/// enough to evict while they run. Mostly for ThreadSanitizer: the checks
/// here are only that values stay right.
void testConcurrentRequests() {
    TestPlane<float> a(2048, 2048);
    for (std::size_t y = 0; y < 2048; ++y)
        for (std::size_t x = 0; x < 2048; ++x) a.at(x, y) = static_cast<float>((x + 2 * y) % 64);
    const std::size_t oldBudget = Pyramid::cacheBudget();
    Pyramid::setCacheBudget(std::size_t{8} * 256 * 256 * sizeof(float));   // eight tiles
    auto shared = std::make_shared<const Pyramid>(a.view, a.pixels);

    auto callbacks = std::make_shared<std::atomic<int>>(0);   // outlives late callbacks
    std::atomic<bool> wrong{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t) {
        threads.emplace_back([&, t] {
            for (int round = 0; round < 40; ++round) {
                std::vector<TileIndex> want;
                for (std::size_t level = 1; level <= 3; ++level)
                    for (std::size_t ty = 0; ty < shared->tilesY(level); ++ty)
                        for (std::size_t tx = 0; tx < shared->tilesX(level); ++tx)
                            if ((tx + ty + level + static_cast<std::size_t>(round + t)) % 3 == 0)
                                want.push_back({level, tx, ty});
                shared->request(want, [callbacks] { ++*callbacks; });

                // Synchronous reads of the same tiles, racing the workers.
                const std::size_t level = 1 + static_cast<std::size_t>(round % 3);
                const auto tile = shared->tile(level, static_cast<std::size_t>(t) % shared->tilesX(level), 0);
                const std::size_t block = std::size_t{1} << level;
                double sum = 0.0;
                for (std::size_t j = 0; j < block; ++j)
                    for (std::size_t i = 0; i < block; ++i)
                        sum += a.at((static_cast<std::size_t>(t) % shared->tilesX(level)) * 256 * block + i, j);
                if (std::abs(tile->data[0] - sum / static_cast<double>(block * block)) > 1e-3) wrong = true;

                std::shared_ptr<const void> keep;
                const PlaneView v = shared->readyTile({level, 0, 0}, keep);
                if (v.valid() && keep == nullptr) wrong = true;

                // A short-lived pyramid with queued work.
                auto brief = std::make_shared<const Pyramid>(a.view, a.pixels);
                brief->request({{1, 0, 0}, {1, 1, 0}, {2, 0, 0}}, [callbacks] { ++*callbacks; });
                if (round % 2 == 0) brief->request({}, {});
            }
        });
    }
    for (auto& th : threads) th.join();
    shared->request({}, {});
    std::this_thread::sleep_for(std::chrono::milliseconds(200));   // let started jobs finish
    FV_CHECK(!wrong.load());
    FV_CHECK(callbacks->load() > 0);
    Pyramid::setCacheBudget(oldBudget);
}

/// Takes the top-left pixel of each block: decimation, as a test method.
class FirstPixel final : public Downsampler {
public:
    std::string name() const override { return "test-first"; }
    void downsample(const float* in, float* out, std::size_t w, std::size_t h) const override {
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) out[y * w + x] = in[2 * y * 2 * w + 2 * x];
    }
};

void testRegistry() {
    FV_CHECK(findDownsampler("mean") != nullptr);
    FV_CHECK(meanDownsampler()->name() == "mean");
    FV_CHECK(findDownsampler("nope") == nullptr);
    registerDownsampler(std::make_shared<FirstPixel>());
    const auto method = findDownsampler("test-first");
    FV_CHECK(method != nullptr);
    bool listed = false;
    for (const std::string& n : downsamplerNames()) listed |= n == "test-first";
    FV_CHECK(listed);

    TestPlane<float> a(512, 512);
    for (std::size_t y = 0; y < 512; ++y)
        for (std::size_t x = 0; x < 512; ++x) a.at(x, y) = static_cast<float>(x + 1000 * y);
    const Pyramid p = a.pyramid(method);
    FV_CHECK(p.method().name() == "test-first");
    FV_CHECK_NEAR(pixel(p, 1, 3, 5), 6.0 + 1000.0 * 10.0, 0.0);
}

void testMethods() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const char* name : {"mean", "median", "max", "decimate"}) {
        const auto m = findDownsampler(name);
        FV_CHECK(m && m->name() == name && m->margin() == 0);
    }
    // One block each: an outlier, one blank pixel (the top-left), two
    // valid pixels, none.
    const std::vector<float> in = {1, 2,   nan, 5, 7,   nan, nan, nan,
                                   3, 900, 6,   1, nan, -9,  nan, nan};
    const auto check = [&](const char* name, std::vector<float> expected) {
        std::vector<float> out(4);
        findDownsampler(name)->downsample(in.data(), out.data(), 4, 1);
        for (std::size_t i = 0; i < 4; ++i)
            FV_CHECK(std::isnan(expected[i]) ? std::isnan(out[i]) : out[i] == expected[i]);
    };
    check("mean", {226.5f, 4, -1, nan});
    check("median", {2.5f, 5, -1, nan});
    check("max", {900, 6, 7, nan});
    check("decimate", {1, nan, 7, nan});

    // Over levels and tile edges, odd sizes and an integer blank value.
    const std::size_t w = 1101, h = 1035;
    TestPlane<std::int16_t> a(w, h);
    a.view.blank = -1;
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x)
            a.at(x, y) = (x + y) % 11 == 0 ? std::int16_t{-1} : static_cast<std::int16_t>((x * 7 + y * 13) % 1000);
    const Pyramid brightest = a.pyramid(findDownsampler("max"));
    const Pyramid nth = a.pyramid(findDownsampler("decimate"));
    FV_CHECK(brightest.levelCount() == 4);
    for (std::size_t level = 1; level < 4; ++level) {
        const std::size_t s = Pyramid::scale(level);
        for (std::size_t x : {std::size_t{0}, std::size_t{255}, std::size_t{256}, nth.width(level) - 1})
            for (std::size_t y : {std::size_t{0}, std::size_t{255}, std::size_t{256}, nth.height(level) - 1}) {
                if (x >= nth.width(level) || y >= nth.height(level)) continue;
                int best = -1;
                for (std::size_t j = y * s; j < std::min(h, (y + 1) * s); ++j)
                    for (std::size_t i = x * s; i < std::min(w, (x + 1) * s); ++i) best = std::max<int>(best, a.at(i, j));
                const double gotMax = pixel(brightest, level, x, y);
                FV_CHECK(best < 0 ? std::isnan(gotMax) : gotMax == best);
                const int first = a.at(x * s, y * s);
                const double gotFirst = pixel(nth, level, x, y);
                FV_CHECK(first < 0 ? std::isnan(gotFirst) : gotFirst == first);
            }
    }
}

} // namespace

int main() {
    fv::test::run("level sizes", testLevelSizes);
    fv::test::run("mean across tiles", testMeanAcrossTiles);
    fv::test::run("partial blocks and blanks", testPartialBlocksAndBlanks);
    fv::test::run("level 0 views", testLevelZeroViews);
    fv::test::run("cache eviction", testCacheEviction);
    fv::test::run("cropped base", testCroppedBase);
    fv::test::run("decimated views", testDecimatedViews);
    fv::test::run("background requests", testBackgroundRequests);
    fv::test::run("concurrent requests", testConcurrentRequests);
    fv::test::run("sampled histogram keeps the distribution", testSampledHistogramKeepsDistribution);
    fv::test::run("registry", testRegistry);
    fv::test::run("median, max and decimate", testMethods);
    return fv::test::report();
}
