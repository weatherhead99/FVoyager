#include "fv/core/Pyramid.h"

#include "PlaneAccess.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace fv {

Downsampler::~Downsampler() = default;
TileSource::~TileSource() = default;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

class MeanDownsampler final : public Downsampler {
public:
    std::string name() const override { return "mean"; }

    void downsample(const float* in, float* out, std::size_t w, std::size_t h) const override {
        const std::size_t inW = 2 * w;
        for (std::size_t y = 0; y < h; ++y) {
            const float* r0 = in + 2 * y * inW;
            const float* r1 = r0 + inW;
            float* dst = out + y * w;
            for (std::size_t x = 0; x < w; ++x) {
                const float v[4] = {r0[2 * x], r0[2 * x + 1], r1[2 * x], r1[2 * x + 1]};
                double sum = 0.0;
                int n = 0;
                for (float s : v) {
                    if (!std::isnan(s)) {
                        sum += s;
                        ++n;
                    }
                }
                dst[x] = n ? static_cast<float>(sum / n) : kNaN;
            }
        }
    }
};

struct Registry {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<const Downsampler>> methods;

    static Registry& instance() {
        static Registry r;
        return r;
    }

private:
    Registry() {
        // Planned: median, max, decimate, wavelet (docs/DESIGN.md §4).
        auto mean = std::make_shared<MeanDownsampler>();
        methods[mean->name()] = mean;
    }
};

// --- Tile cache shared by all pyramids ---------------------------------------

struct TileKey {
    std::uint64_t pyramid;
    std::size_t level, tx, ty;
    bool operator==(const TileKey&) const = default;
};

struct TileKeyHash {
    std::size_t operator()(const TileKey& k) const {
        std::size_t h = std::hash<std::uint64_t>{}(k.pyramid);
        for (std::size_t v : {k.level, k.tx, k.ty}) h = h * 1000003u ^ std::hash<std::size_t>{}(v);
        return h;
    }
};

class TileCache {
public:
    static TileCache& instance() {
        // Never destroyed: worker threads may still use it while the process exits.
        static TileCache* cache = new TileCache;
        return *cache;
    }

    std::shared_ptr<const PyramidTile> find(const TileKey& key) {
        const std::lock_guard lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) return nullptr;
        lru_.splice(lru_.begin(), lru_, it->second.position);   // most recently used
        return it->second.tile;
    }

    /// Adds a tile (or returns the one another thread added meanwhile).
    std::shared_ptr<const PyramidTile> insert(const TileKey& key, std::shared_ptr<const PyramidTile> tile) {
        const std::lock_guard lock(mutex_);
        if (auto it = map_.find(key); it != map_.end()) return it->second.tile;
        lru_.push_front(key);
        bytes_ += bytesOf(*tile);
        map_.emplace(key, Entry{tile, lru_.begin()});
        evict();
        return tile;
    }

    void removePyramid(std::uint64_t pyramid) {
        const std::lock_guard lock(mutex_);
        for (auto it = lru_.begin(); it != lru_.end();) {
            if (it->pyramid == pyramid) {
                auto entry = map_.find(*it);
                bytes_ -= bytesOf(*entry->second.tile);
                map_.erase(entry);
                it = lru_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void setBudget(std::size_t bytes) {
        const std::lock_guard lock(mutex_);
        budget_ = bytes;
        evict();
    }

    std::size_t budget() {
        const std::lock_guard lock(mutex_);
        return budget_;
    }

private:
    struct Entry {
        std::shared_ptr<const PyramidTile> tile;
        std::list<TileKey>::iterator position;
    };

    static std::size_t bytesOf(const PyramidTile& t) { return t.data.size() * sizeof(float) + sizeof(PyramidTile); }

    void evict() {
        // Keep at least the newest tile, whatever the budget.
        while (bytes_ > budget_ && lru_.size() > 1) {
            auto entry = map_.find(lru_.back());
            bytes_ -= bytesOf(*entry->second.tile);
            map_.erase(entry);
            lru_.pop_back();
        }
    }

    std::mutex mutex_;
    std::list<TileKey> lru_;
    std::unordered_map<TileKey, Entry, TileKeyHash> map_;
    std::size_t bytes_ = 0;
    std::size_t budget_ = std::size_t{512} << 20;
};

std::atomic<std::uint64_t> nextPyramidId{1};

// --- Worker pool computing requested tiles -----------------------------------

class TileWorkers {
public:
    struct Job {
        std::weak_ptr<const Pyramid> pyramid;
        std::uint64_t owner;   // the pyramid's id: its queued jobs are replaced together
        TileIndex index;
        std::shared_ptr<const std::function<void()>> onReady;
    };

    static TileWorkers& instance() {
        // Never destroyed (threads are detached and simply stop with the process).
        static TileWorkers* workers = new TileWorkers;
        return *workers;
    }

    std::size_t count() const { return count_; }

    /// Drops `owner`'s queued jobs and queues `jobs` after the others.
    void replace(std::uint64_t owner, std::vector<Job> jobs) {
        {
            const std::lock_guard lock(mutex_);
            std::erase_if(queue_, [&](const Job& j) { return j.owner == owner; });
            for (Job& j : jobs) queue_.push_back(std::move(j));
        }
        wake_.notify_all();
    }

private:
    TileWorkers() {
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        count_ = std::clamp<std::size_t>(cores > 1 ? cores - 1 : 1, 1, 8);
        for (std::size_t i = 0; i < count_; ++i) std::thread([this] { run(); }).detach();
    }

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return !queue_.empty(); });
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            const auto pyramid = job.pyramid.lock();
            if (!pyramid) continue;   // the image went away
            try {
                if (!pyramid->cachedTile(job.index.level, job.index.tx, job.index.ty)) {
                    pyramid->tile(job.index.level, job.index.tx, job.index.ty);
                }
                if (job.onReady && *job.onReady) (*job.onReady)();
            } catch (...) {
                // A tile that cannot be computed is left missing; the
                // coarser level stays on screen.
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> queue_;
    std::size_t count_ = 1;
};

} // namespace

std::shared_ptr<const Downsampler> meanDownsampler() {
    return findDownsampler("mean");
}

std::shared_ptr<const Downsampler> findDownsampler(const std::string& name) {
    Registry& r = Registry::instance();
    const std::lock_guard lock(r.mutex);
    auto it = r.methods.find(name);
    return it == r.methods.end() ? nullptr : it->second;
}

void registerDownsampler(std::shared_ptr<const Downsampler> method) {
    if (!method) throw std::invalid_argument("registerDownsampler: no method");
    Registry& r = Registry::instance();
    const std::lock_guard lock(r.mutex);
    r.methods[method->name()] = std::move(method);
}

std::vector<std::string> downsamplerNames() {
    Registry& r = Registry::instance();
    const std::lock_guard lock(r.mutex);
    std::vector<std::string> names;
    for (const auto& [name, method] : r.methods) names.push_back(name);
    return names;
}

// --- Pyramid --------------------------------------------------------------------

Pyramid::Pyramid(const PlaneView& base, std::shared_ptr<const void> keep,
                 std::shared_ptr<const Downsampler> method)
    : base_(base), keep_(std::move(keep)), method_(std::move(method)), id_(nextPyramidId++) {
    if (!method_) throw std::invalid_argument("Pyramid: no downsampling method");
    std::size_t w = base_.width;
    std::size_t h = base_.height;
    sizes_.emplace_back(w, h);
    while (std::max(w, h) > kTileSize) {
        w = (w + 1) / 2;
        h = (h + 1) / 2;
        sizes_.emplace_back(w, h);
    }
}

Pyramid::~Pyramid() {
    TileCache::instance().removePyramid(id_);
}

void Pyramid::setCacheBudget(std::size_t bytes) {
    TileCache::instance().setBudget(bytes);
}

std::size_t Pyramid::cacheBudget() {
    return TileCache::instance().budget();
}

std::size_t Pyramid::workerCount() {
    return TileWorkers::instance().count();
}

std::shared_ptr<const PyramidTile> Pyramid::cachedTile(std::size_t level, std::size_t tx, std::size_t ty) const {
    if (level == 0 || level >= levelCount()) return nullptr;
    return TileCache::instance().find(TileKey{id_, level, tx, ty});
}

PlaneView Pyramid::readyTile(const TileIndex& index, std::shared_ptr<const void>& keep) const {
    keep.reset();
    if (index.level >= levelCount() || index.tx >= tilesX(index.level) || index.ty >= tilesY(index.level))
        return {};
    if (index.level == 0) return cropView(base_, index.tx * kTileSize, index.ty * kTileSize, kTileSize, kTileSize);
    auto t = cachedTile(index.level, index.tx, index.ty);
    if (!t) return {};
    const PlaneView view = t->view();
    keep = std::move(t);
    return view;
}

void Pyramid::request(std::vector<TileIndex> tiles, std::function<void()> onReady) const {
    const std::weak_ptr<const Pyramid> self = weak_from_this();
    if (self.expired()) throw std::logic_error("Pyramid::request: the pyramid must be owned by a shared_ptr");
    auto callback = std::make_shared<const std::function<void()>>(std::move(onReady));
    std::vector<TileWorkers::Job> jobs;
    jobs.reserve(tiles.size());
    for (const TileIndex& t : tiles) {
        if (t.level == 0 || t.level >= levelCount() || t.tx >= tilesX(t.level) || t.ty >= tilesY(t.level)) continue;
        jobs.push_back({self, id_, t, callback});
    }
    TileWorkers::instance().replace(id_, std::move(jobs));
}

PlaneView Pyramid::tileView(std::size_t level, std::size_t tx, std::size_t ty,
                            std::shared_ptr<const PyramidTile>& keep) const {
    if (level >= levelCount() || tx >= tilesX(level) || ty >= tilesY(level))
        throw std::out_of_range("Pyramid::tileView: no such tile");
    if (level == 0) {
        keep.reset();
        return cropView(base_, tx * kTileSize, ty * kTileSize, kTileSize, kTileSize);
    }
    keep = tile(level, tx, ty);
    return keep->view();
}

std::shared_ptr<const PyramidTile> Pyramid::tile(std::size_t level, std::size_t tx, std::size_t ty) const {
    if (level == 0 || level >= levelCount() || tx >= tilesX(level) || ty >= tilesY(level))
        throw std::out_of_range("Pyramid::tile: no such computed tile");
    const TileKey key{id_, level, tx, ty};
    TileCache& cache = TileCache::instance();
    if (auto found = cache.find(key)) return found;

    // Computed without holding the cache lock: reading the finer level may
    // compute (and cache) its tiles in turn.
    auto t = std::make_shared<PyramidTile>();
    const std::size_t x0 = tx * kTileSize;
    const std::size_t y0 = ty * kTileSize;
    t->width = std::min(kTileSize, width(level) - x0);
    t->height = std::min(kTileSize, height(level) - y0);
    const auto m = static_cast<std::ptrdiff_t>(method_->margin());
    const std::size_t inW = 2 * t->width + 2 * static_cast<std::size_t>(m);
    const std::size_t inH = 2 * t->height + 2 * static_cast<std::size_t>(m);
    std::vector<float> in(inW * inH);
    read(level - 1, 2 * static_cast<std::ptrdiff_t>(x0) - m, 2 * static_cast<std::ptrdiff_t>(y0) - m, inW, inH,
         in.data());
    t->data.resize(t->width * t->height);
    method_->downsample(in.data(), t->data.data(), t->width, t->height);
    return cache.insert(key, std::move(t));
}

void Pyramid::read(std::size_t level, std::ptrdiff_t x0, std::ptrdiff_t y0, std::size_t w, std::size_t h,
                   float* out) const {
    std::fill(out, out + w * h, kNaN);
    // The part of the rect inside the level.
    const auto lw = static_cast<std::ptrdiff_t>(width(level));
    const auto lh = static_cast<std::ptrdiff_t>(height(level));
    const std::ptrdiff_t ax = std::max<std::ptrdiff_t>(x0, 0);
    const std::ptrdiff_t ay = std::max<std::ptrdiff_t>(y0, 0);
    const std::ptrdiff_t bx = std::min<std::ptrdiff_t>(x0 + static_cast<std::ptrdiff_t>(w), lw);
    const std::ptrdiff_t by = std::min<std::ptrdiff_t>(y0 + static_cast<std::ptrdiff_t>(h), lh);
    if (bx <= ax || by <= ay) return;

    auto dst = [&](std::ptrdiff_t x, std::ptrdiff_t y) {
        return out + static_cast<std::size_t>(y - y0) * w + static_cast<std::size_t>(x - x0);
    };

    if (level == 0) {
        detail::visitPlane(base_, [&](const auto* data) {
            for (std::ptrdiff_t y = ay; y < by; ++y) {
                const auto* row = data + y * base_.strideY;
                float* d = dst(ax, y);
                for (std::ptrdiff_t x = ax; x < bx; ++x, ++d) {
                    const auto v = row[x * base_.strideX];
                    if (detail::isValidSample(v, base_.blank)) *d = static_cast<float>(v);
                }
            }
        });
        return;
    }

    const auto T = static_cast<std::ptrdiff_t>(kTileSize);
    for (std::ptrdiff_t ty = ay / T; ty <= (by - 1) / T; ++ty) {
        for (std::ptrdiff_t tx = ax / T; tx <= (bx - 1) / T; ++tx) {
            const auto t = tile(level, static_cast<std::size_t>(tx), static_cast<std::size_t>(ty));
            const std::ptrdiff_t cx0 = std::max(ax, tx * T);
            const std::ptrdiff_t cx1 = std::min(bx, tx * T + static_cast<std::ptrdiff_t>(t->width));
            const std::ptrdiff_t cy0 = std::max(ay, ty * T);
            const std::ptrdiff_t cy1 = std::min(by, ty * T + static_cast<std::ptrdiff_t>(t->height));
            for (std::ptrdiff_t y = cy0; y < cy1; ++y) {
                const float* src = t->data.data() + static_cast<std::size_t>(y - ty * T) * t->width +
                                   static_cast<std::size_t>(cx0 - tx * T);
                std::copy(src, src + (cx1 - cx0), dst(cx0, y));
            }
        }
    }
}

} // namespace fv
