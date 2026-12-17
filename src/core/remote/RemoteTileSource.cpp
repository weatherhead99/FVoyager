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

RemoteLayerPixels::RemoteLayerPixels(std::shared_ptr<TileFetcher> fetcher, std::string server, std::string target,
                                     LayerInfo layer, std::string downsample)
    : fetcher_(std::move(fetcher)), server_(std::move(server)), target_(std::move(target)), layer_(std::move(layer)),
      downsample_(std::move(downsample)) {}

std::string RemoteLayerPixels::displayName() const {
    std::string name = server_ + ":" + target_;
    if (!layer_.name.empty()) name += "/" + layer_.name;
    return name;
}

std::shared_ptr<const TileSource> RemoteLayerPixels::tiles(std::size_t plane) const {
    return std::make_shared<const RemoteTileSource>(fetcher_, target_, layer_, plane, downsample_);
}

Layer RemoteLayerPixels::makeLayer(std::shared_ptr<TileFetcher> fetcher, const std::string& server,
                                   const std::string& target, const LayerInfo& layer) {
    Layer out;
    out.name = layer.name;
    out.toFrame = layer.toFrame;
    out.crop = layer.crop;
    out.remote = std::make_shared<const RemoteLayerPixels>(std::move(fetcher), server, target, layer);
    return out;
}

} // namespace fv::remote
