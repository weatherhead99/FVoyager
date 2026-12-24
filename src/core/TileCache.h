#pragma once
// The tile cache and worker threads shared by every TileSource computed in
// this process: in-memory pyramids (Pyramid.cpp) and images read in parts
// from disk (io/FilePixels.cpp). Internal to fvcore.

#include "fv/core/Pyramid.h"
#include "fv/core/TileSource.h"
#include "fv/core/export.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fv::detail {

// --- Tile cache shared by all pyramids ---------------------------------------

struct FV_CORE_NO_EXPORT TileKey {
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


// --- Worker pool computing requested tiles -----------------------------------

class TileWorkers {
public:
    struct Job {
        std::uint64_t owner;   // a source's id: its queued jobs are replaced together
        /// Makes the tile (if still wanted); false if its source is gone.
        std::function<bool()> work;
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
            try {
                if (!job.work()) continue;   // the image went away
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

/// Ids for TileKey::pyramid, unique in the process.
std::uint64_t nextTileSourceId();

} // namespace fv::detail
