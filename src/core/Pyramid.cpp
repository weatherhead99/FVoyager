#include "fv/core/Pyramid.h"

#include "PlaneAccess.h"
#include "TileCache.h"

#include <algorithm>
#include <array>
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

/// A method that makes each output pixel from the valid pixels of its 2×2
/// block: `Reduce` gets them (1 to 4, may be reordered) and their number.
template <typename Reduce>
void reduceBlocks(const float* in, float* out, std::size_t w, std::size_t h, Reduce reduce) {
    const std::size_t inW = 2 * w;
    for (std::size_t y = 0; y < h; ++y) {
        const float* r0 = in + 2 * y * inW;
        const float* r1 = r0 + inW;
        float* dst = out + y * w;
        for (std::size_t x = 0; x < w; ++x) {
            std::array<float, 4> v{};
            std::size_t n = 0;
            for (float s : {r0[2 * x], r0[2 * x + 1], r1[2 * x], r1[2 * x + 1]})
                if (!std::isnan(s)) v[n++] = s;
            dst[x] = n ? reduce(v, n) : kNaN;
        }
    }
}

class MedianDownsampler final : public Downsampler {
public:
    std::string name() const override { return "median"; }

    void downsample(const float* in, float* out, std::size_t w, std::size_t h) const override {
        reduceBlocks(in, out, w, h, [](std::array<float, 4>& v, std::size_t n) {
            std::sort(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
            return n % 2 ? v[n / 2] : static_cast<float>((static_cast<double>(v[n / 2 - 1]) + v[n / 2]) / 2.0);
        });
    }
};

class MaxDownsampler final : public Downsampler {
public:
    std::string name() const override { return "max"; }

    void downsample(const float* in, float* out, std::size_t w, std::size_t h) const override {
        reduceBlocks(in, out, w, h, [](const std::array<float, 4>& v, std::size_t n) {
            return *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
        });
    }
};

/// The top-left pixel of each block, blank if it is: exactly what a strided
/// read of level 0 gives.
class DecimateDownsampler final : public Downsampler {
public:
    std::string name() const override { return "decimate"; }
    bool strided() const override { return true; }

    void downsample(const float* in, float* out, std::size_t w, std::size_t h) const override {
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) out[y * w + x] = in[2 * y * 2 * w + 2 * x];
    }
};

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
        // Planned: wavelet (docs/DESIGN.md §4).
        add(std::make_shared<MeanDownsampler>());
        add(std::make_shared<MedianDownsampler>());
        add(std::make_shared<MaxDownsampler>());
        add(std::make_shared<DecimateDownsampler>());
    }
    void add(std::shared_ptr<const Downsampler> method) { methods[method->name()] = std::move(method); }
};

} // namespace

namespace detail {
std::uint64_t nextTileSourceId() {
    static std::atomic<std::uint64_t> next{1};
    return next++;
}
} // namespace detail

using detail::TileCache;
using detail::TileKey;
using detail::TileWorkers;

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
    : base_(base), keep_(std::move(keep)), method_(std::move(method)), id_(detail::nextTileSourceId()) {
    if (!method_) throw std::invalid_argument("Pyramid: no downsampling method");
    sizes_ = levelSizes(base_.width, base_.height);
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
        jobs.push_back({id_,
                        [self, t] {
                            const auto pyramid = self.lock();
                            if (!pyramid) return false;
                            if (!pyramid->cachedTile(t.level, t.tx, t.ty)) pyramid->tile(t.level, t.tx, t.ty);
                            return true;
                        },
                        callback});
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
    t->data.resize(t->width * t->height);
    if (method_->strided()) {   // straight from the image: no finer level needed
        const std::size_t step = scale(level);
        std::fill(t->data.begin(), t->data.end(), kNaN);
        detail::visitPlane(base_, [&](const auto* data) {
            float* d = t->data.data();
            for (std::size_t y = 0; y < t->height; ++y) {
                const auto* row = data + static_cast<std::ptrdiff_t>((y0 + y) * step) * base_.strideY;
                for (std::size_t x = 0; x < t->width; ++x, ++d) {
                    const auto v = row[static_cast<std::ptrdiff_t>((x0 + x) * step) * base_.strideX];
                    if (detail::isValidSample(v, base_.blank)) *d = static_cast<float>(v);
                }
            }
        });
        return cache.insert(key, std::move(t));
    }
    const auto m = static_cast<std::ptrdiff_t>(method_->margin());
    const std::size_t inW = 2 * t->width + 2 * static_cast<std::size_t>(m);
    const std::size_t inH = 2 * t->height + 2 * static_cast<std::size_t>(m);
    std::vector<float> in(inW * inH);
    read(level - 1, 2 * static_cast<std::ptrdiff_t>(x0) - m, 2 * static_cast<std::ptrdiff_t>(y0) - m, inW, inH,
         in.data());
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
