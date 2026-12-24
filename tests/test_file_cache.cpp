// io::FileCache: open files shared, reopened when changed, bounded.

#include "testing.h"

#include "fv/core/io/FileCache.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using fv::io::FileCache;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-cache-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

/// A little-endian float64 .npy of `rows` x 3, every value `value`.
std::string writeNpy(const std::string& name, int rows, double value) {
    std::string header = "{'descr': '<f8', 'fortran_order': False, 'shape': (" + std::to_string(rows) + ", 3), }";
    const std::size_t unpadded = 10 + header.size() + 1;
    header += std::string((64 - unpadded % 64) % 64, ' ') + "\n";
    std::string file = "\x93NUMPY";
    file += char(1);
    file += char(0);
    file += char(header.size() & 0xff);
    file += char(header.size() >> 8);
    file += header;
    for (int i = 0; i < rows * 3; ++i) {
        char b[8];
        std::memcpy(b, &value, 8);
        file.append(b, 8);
    }
    const fs::path path = tempDir() / name;
    std::ofstream(path, std::ios::binary) << file;
    return path.string();
}

double first(FileCache::Lease& f) { return f->readImage(0)->image().At(0, 0).As<double>(); }

void testReuse() {
    FileCache cache;
    const std::string a = writeNpy("a.npy", 2, 1.0);
    {
        auto f = cache.open(a);
        FV_CHECK(first(f) == 1.0);
        auto again = cache.open(a);   // the same thread may take it twice
        FV_CHECK(again.get() == f.get());
    }
    FV_CHECK(cache.hits() == 1);
    auto f = cache.open(a);
    FV_CHECK(cache.hits() == 2 && cache.openFiles() == 1);
    FV_CHECK(FileCache::estimatedBytes(*f) == 0);   // not gzipped: nothing held
}

void testChangedOnDisk() {
    FileCache cache;
    const std::string a = writeNpy("b.npy", 2, 1.0);
    FileCache::Lease held = cache.open(a);
    writeNpy("b.npy", 4, 7.0);   // another size: seen as changed
    auto f = cache.open(a);
    FV_CHECK(f.get() != held.get());
    FV_CHECK(first(f) == 7.0 && f->hdus()[0].axes[1] == 4);
    // (The old handle stays open for whoever holds it; what it reads now
    // depends on the reader, as the file under it was replaced.)
}

void testLimits() {
    FileCache cache;
    cache.setLimits(2, std::size_t(1) << 30);
    for (int i = 0; i < 5; ++i) cache.open(writeNpy("l" + std::to_string(i) + ".npy", 1, i));
    FV_CHECK(cache.openFiles() == 2);
    const auto before = cache.hits();
    cache.open((tempDir() / "l4.npy").string());   // the newest stayed
    FV_CHECK(cache.hits() == before + 1);
    cache.forget((tempDir() / "l4.npy").string());
    FV_CHECK(cache.openFiles() == 1);
    bool threw = false;
    try {
        cache.open((tempDir() / "missing.npy").string());
    } catch (const std::exception&) {
        threw = true;
    }
    FV_CHECK(threw && cache.openFiles() == 1);
}

void testThreads() {
    // Readers of one file take turns; of different files, run together.
    FileCache cache;
    const std::string a = writeNpy("t1.npy", 50, 3.0), b = writeNpy("t2.npy", 50, 5.0);
    std::atomic<int> inside{0}, maxInside{0}, bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 20; ++i) {
                auto f = cache.open(t % 2 ? b : a);
                if (t % 2 == 0) {
                    const int now = ++inside;
                    int m = maxInside.load();
                    while (now > m && !maxInside.compare_exchange_weak(m, now)) {}
                }
                if (first(f) != (t % 2 ? 5.0 : 3.0)) ++bad;
                if (t % 2 == 0) --inside;
            }
        });
    for (auto& th : threads) th.join();
    FV_CHECK(bad == 0);
    FV_CHECK(maxInside == 1);
    FV_CHECK(cache.openFiles() == 2);
}

} // namespace

int main() {
    fv::test::run("reuse", testReuse);
    fv::test::run("changed on disk", testChangedOnDisk);
    fv::test::run("limits", testLimits);
    fv::test::run("threads", testThreads);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
