#include "fv/core/remote/RemoteTileSource.h"

#include "fv/core/remote/RemoteClient.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <utility>

namespace fv::remote {

namespace {

std::atomic<std::uint64_t> nextSourceId{1};

struct Key {
    std::uint64_t source = 0;
    std::size_t level = 0, tx = 0, ty = 0;
    bool operator<(const Key& o) const {
        return std::tie(source, level, tx, ty) < std::tie(o.source, o.level, o.tx, o.ty);
    }
};

} // namespace

struct TileFetcher::State {
    ConnectionInfo info;
    std::chrono::milliseconds timeout;

    mutable std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;

    struct Source {
        std::string target, layer, downsample;
        std::size_t plane = 0;
    };
    std::map<std::uint64_t, Source> sources;

    struct Job {
        std::uint64_t source = 0;
        TileIndex index;
        std::shared_ptr<const std::function<void()>> onReady;
    };
    std::vector<Job> queue;          ///< most wanted first
    std::set<Key> inflight;

    struct Cached {
        Key key;
        std::shared_ptr<const dip::Image> image;
        std::size_t bytes = 0;
    };
    std::list<Cached> lru;           ///< most recently used first
    std::map<Key, std::list<Cached>::iterator> index;
    std::size_t bytes = 0;
    std::size_t budget = 0;

    std::string lastError;
    std::uint64_t sent = 0;

    // With the lock held.
    void evict() {
        while (bytes > budget && !lru.empty()) {
            bytes -= lru.back().bytes;
            index.erase(lru.back().key);
            lru.pop_back();
        }
    }
    void forget(std::uint64_t source) {
        sources.erase(source);
        std::erase_if(queue, [source](const Job& j) { return j.source == source; });
        for (auto it = lru.begin(); it != lru.end();) {
            if (it->key.source == source) {
                bytes -= it->bytes;
                index.erase(it->key);
                it = lru.erase(it);
            } else {
                ++it;
            }
        }
    }

    void run();
};

void TileFetcher::State::run() {
    std::optional<RemoteClient> client;   // made on this thread, used only here
    std::unique_lock lock(mutex);
    for (;;) {
        wake.wait(lock, [this] { return stop || !queue.empty(); });
        if (stop) return;

        // A batch: the first job's source and level, in queue order.
        const Job first = queue.front();
        const auto source = sources.find(first.source);
        if (source == sources.end()) {
            std::erase_if(queue, [&first](const Job& j) { return j.source == first.source; });
            continue;
        }
        TilesCommand cmd;
        cmd.target = source->second.target;
        cmd.layer = source->second.layer;
        cmd.plane = source->second.plane;
        cmd.downsample = source->second.downsample;
        cmd.level = first.index.level;
        std::vector<Key> keys;
        for (auto it = queue.begin(); it != queue.end() && keys.size() < TileFetcher::kBatch;) {
            if (it->source != first.source || it->index.level != first.index.level) {
                ++it;
                continue;
            }
            const Key key{it->source, it->index.level, it->index.tx, it->index.ty};
            if (!index.count(key) && inflight.insert(key).second) {
                keys.push_back(key);
                cmd.tiles.emplace_back(key.tx, key.ty);
            }
            it = queue.erase(it);
        }
        if (keys.empty()) continue;

        lock.unlock();
        std::vector<TileData> tiles;
        std::string error;
        try {
            if (!client) client.emplace(info, timeout);
            tiles = client->tiles(cmd);
        } catch (const std::exception& e) {
            error = e.what();
            client.reset();   // a timed-out socket may still get the late reply
        }
        lock.lock();
        ++sent;
        for (const Key& k : keys) inflight.erase(k);
        lastError = error;
        if (!error.empty() || !sources.count(first.source)) continue;
        for (TileData& t : tiles) {
            const Key key{first.source, cmd.level, t.tx, t.ty};
            if (index.count(key)) continue;
            auto image = std::make_shared<const dip::Image>(std::move(t.image));
            const std::size_t size = image->NumberOfPixels() * image->DataType().SizeOf();
            lru.push_front({key, std::move(image), size});
            index[key] = lru.begin();
            bytes += size;
        }
        evict();
        if (first.onReady && *first.onReady) {
            const auto onReady = first.onReady;
            lock.unlock();
            (*onReady)();
            lock.lock();
        }
    }
}

TileFetcher::TileFetcher(ConnectionInfo info, std::size_t cacheBytes, std::chrono::milliseconds timeout)
    : state_(std::make_shared<State>()) {
    state_->info = std::move(info);
    state_->timeout = timeout;
    state_->budget = cacheBytes;
    // Detached: the thread holds the state, so a request in flight can
    // finish after the fetcher is gone without anyone waiting for it.
    std::thread([state = state_] { state->run(); }).detach();
}

TileFetcher::~TileFetcher() {
    {
        const std::lock_guard lock(state_->mutex);
        state_->stop = true;
        state_->queue.clear();
    }
    state_->wake.notify_all();
}

void TileFetcher::setCacheBudget(std::size_t bytes) {
    const std::lock_guard lock(state_->mutex);
    state_->budget = bytes;
    state_->evict();
}

std::size_t TileFetcher::cacheBudget() const {
    const std::lock_guard lock(state_->mutex);
    return state_->budget;
}

std::size_t TileFetcher::cachedBytes() const {
    const std::lock_guard lock(state_->mutex);
    return state_->bytes;
}

std::string TileFetcher::lastError() const {
    const std::lock_guard lock(state_->mutex);
    return state_->lastError;
}

std::uint64_t TileFetcher::requestsSent() const {
    const std::lock_guard lock(state_->mutex);
    return state_->sent;
}

RemoteTileSource::RemoteTileSource(std::shared_ptr<TileFetcher> fetcher, std::string target, LayerInfo layer,
                                   std::size_t plane, std::string downsample)
    : fetcher_(std::move(fetcher)), target_(std::move(target)), layer_(std::move(layer)), plane_(plane),
      downsample_(std::move(downsample)), id_(nextSourceId++) {
    if (!fetcher_) throw std::invalid_argument("RemoteTileSource: no fetcher");
    sizes_ = levelSizes(static_cast<std::size_t>(std::max<long long>(layer_.shown.width(), 0)),
                        static_cast<std::size_t>(std::max<long long>(layer_.shown.height(), 0)));
    const std::lock_guard lock(fetcher_->state_->mutex);
    fetcher_->state_->sources[id_] = {target_, layer_.name, downsample_, plane_};
}

RemoteTileSource::~RemoteTileSource() {
    const std::lock_guard lock(fetcher_->state_->mutex);
    fetcher_->state_->forget(id_);
}

PlaneView RemoteTileSource::readyTile(const TileIndex& t, std::shared_ptr<const void>& keep) const {
    keep.reset();
    if (t.level >= levelCount() || t.tx >= tilesX(t.level) || t.ty >= tilesY(t.level)) return {};
    TileFetcher::State& s = *fetcher_->state_;
    std::shared_ptr<const dip::Image> image;
    {
        const std::lock_guard lock(s.mutex);
        const auto it = s.index.find(Key{id_, t.level, t.tx, t.ty});
        if (it == s.index.end()) return {};
        s.lru.splice(s.lru.begin(), s.lru, it->second);   // most recently used
        image = it->second->image;
    }
    PlaneView v;
    v.data = image->Origin();
    v.type = image->DataType();
    v.width = image->Size(0);
    v.height = image->Dimensionality() >= 2 ? image->Size(1) : 1;
    v.strideX = image->Stride(0);
    v.strideY = image->Dimensionality() >= 2 ? image->Stride(1) : 0;
    if (t.level == 0) v.blank = layer_.blank;   // coarser levels: NaN
    keep = std::move(image);
    return v;
}

void RemoteTileSource::request(std::vector<TileIndex> tiles, std::function<void()> onReady) const {
    TileFetcher::State& s = *fetcher_->state_;
    auto callback = std::make_shared<const std::function<void()>>(std::move(onReady));
    {
        const std::lock_guard lock(s.mutex);
        std::erase_if(s.queue, [this](const TileFetcher::State::Job& j) { return j.source == id_; });
        for (const TileIndex& t : tiles) {
            if (t.level >= levelCount() || t.tx >= tilesX(t.level) || t.ty >= tilesY(t.level)) continue;
            const Key key{id_, t.level, t.tx, t.ty};
            if (s.index.count(key) || s.inflight.count(key)) continue;
            s.queue.push_back({id_, t, callback});
        }
    }
    s.wake.notify_all();
}

RemoteQueries::RemoteQueries(ConnectionInfo info, std::chrono::milliseconds timeout)
    : info_(std::move(info)), timeout_(timeout) {}

RemoteQueries::~RemoteQueries() = default;

template <typename Fn>
auto RemoteQueries::call(Fn fn) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto start = std::chrono::steady_clock::now();
    if (!failure_.empty() && start - failedAt_ < kFailFast)
        throw RemoteError(RemoteError::Code::Internal, failure_);
    failure_.clear();
    // DEALER sockets skip late replies, so one client survives timeouts.
    if (!client_) client_ = std::make_unique<RemoteClient>(info_, timeout_);
    try {
        return fn(*client_);
    } catch (const RemoteError& e) {
        if (e.code() == RemoteError::Code::Internal && std::chrono::steady_clock::now() - start >= timeout_) {
            failure_ = e.what();
            failedAt_ = std::chrono::steady_clock::now();
        }
        throw;
    }
}

FrameHistogram RemoteQueries::histogram(const FrameQuery& query, const HistogramSpec& spec) {
    return call([&](RemoteClient& c) { return c.histogram(query, spec); });
}

LineProfile RemoteQueries::profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width,
                                   ProfileReduce reduce) {
    return call([&](RemoteClient& c) { return c.profile(query, x0, y0, x1, y1, width, reduce); });
}

FrameRaster RemoteQueries::raster(const FrameQuery& query, std::size_t maxPixels) {
    return call([&](RemoteClient& c) { return c.raster(query, maxPixels); });
}

SpectralEstimate RemoteQueries::spectral(const FrameQuery& query, const SpectralSpec& spec) {
    return call([&](RemoteClient& c) { return c.spectral(query, spec); });
}

RoiStats RemoteQueries::areaStats(const FrameQuery& query, const Region& roi) {
    return call([&](RemoteClient& c) { return c.areaStats(query, roi); });
}

RemoteFrameServer::RemoteFrameServer(std::shared_ptr<RemoteQueries> queries, std::string target)
    : queries_(std::move(queries)), target_(std::move(target)) {}

FrameHistogram RemoteFrameServer::histogram(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                                            const HistogramSpec& spec) {
    return queries_->histogram(frameQuery(target_, frame, plane, area), spec);
}

LineProfile RemoteFrameServer::profile(const Frame& frame, std::size_t plane, double x0, double y0, double x1,
                                       double y1, double width, ProfileReduce reduce) {
    return queries_->profile(frameQuery(target_, frame, plane), x0, y0, x1, y1, width, reduce);
}

FrameRaster RemoteFrameServer::raster(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
    return queries_->raster(frameQuery(target_, frame, plane, area));
}

std::optional<SpectralEstimate> RemoteFrameServer::spectral(const Frame& frame, std::size_t plane,
                                                            const std::optional<Region>& area,
                                                            const SpectralSpec& spec) {
    return queries_->spectral(frameQuery(target_, frame, plane, area), spec);
}

RoiStats RemoteFrameServer::stats(const Frame& frame, const Region& roi, std::size_t plane) {
    return queries_->areaStats(frameQuery(target_, frame, plane), roi);
}

RemoteLayerPixels::RemoteLayerPixels(std::shared_ptr<TileFetcher> fetcher, std::string server, std::string target,
                                     LayerInfo layer, std::string downsample, std::shared_ptr<FrameServer> frameServer)
    : fetcher_(std::move(fetcher)), server_(std::move(server)), target_(std::move(target)), layer_(std::move(layer)),
      downsample_(std::move(downsample)), frameServer_(std::move(frameServer)) {}

std::string RemoteLayerPixels::displayName() const {
    std::string name = server_ + ":" + target_;
    if (!layer_.name.empty()) name += "/" + layer_.name;
    return name;
}

std::shared_ptr<const TileSource> RemoteLayerPixels::tiles(std::size_t plane) const {
    return std::make_shared<const RemoteTileSource>(fetcher_, target_, layer_, plane, downsample_);
}

Layer RemoteLayerPixels::makeLayer(std::shared_ptr<TileFetcher> fetcher, const std::string& server,
                                   const std::string& target, const LayerInfo& layer,
                                   std::shared_ptr<FrameServer> frameServer) {
    Layer out;
    out.name = layer.name;
    out.label = layer.label;
    out.toFrame = layer.toFrame;
    out.crop = layer.crop;
    out.remote = std::make_shared<const RemoteLayerPixels>(std::move(fetcher), server, target, layer, std::string{},
                                                           std::move(frameServer));
    return out;
}

} // namespace fv::remote
