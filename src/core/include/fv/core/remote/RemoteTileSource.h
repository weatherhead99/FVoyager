#pragma once
// Tiles pulled from a server (docs/DESIGN.md §8, Headless server): a
// TileSource whose tiles come over the remote API, so the canvas draws a
// layer that lives on another host as it draws a local pyramid.

#include "fv/core/Frame.h"
#include "fv/core/TileSource.h"
#include "fv/core/export.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace fv::remote {

/// Fetches tiles from one server on a background thread with its own
/// connection, for every RemoteTileSource of that server, and keeps them in
/// an LRU cache. Requests go out in batches of one layer and level, most
/// wanted first.
class FV_CORE_EXPORT TileFetcher {
public:
    static constexpr std::size_t kBatch = 16;   ///< tiles per request (4 MB of float tiles)

    explicit TileFetcher(ConnectionInfo info, std::size_t cacheBytes = std::size_t{256} << 20,
                         std::chrono::milliseconds timeout = std::chrono::seconds(60));
    /// Stops fetching; a request in flight finishes in the background.
    ~TileFetcher();
    TileFetcher(const TileFetcher&) = delete;
    TileFetcher& operator=(const TileFetcher&) = delete;

    void setCacheBudget(std::size_t bytes);
    std::size_t cacheBudget() const;
    std::size_t cachedBytes() const;
    /// The last failed request's error ("" if none since the last success).
    std::string lastError() const;
    /// Requests sent so far.
    std::uint64_t requestsSent() const;

private:
    friend class RemoteTileSource;
    struct State;
    std::shared_ptr<State> state_;
};

/// One layer and plane of a target on a server. Built from that layer's
/// geometry (RemoteClient::geometry); a changed target needs new sources.
class FV_CORE_EXPORT RemoteTileSource : public TileSource {
public:
    RemoteTileSource(std::shared_ptr<TileFetcher> fetcher, std::string target, LayerInfo layer,
                     std::size_t plane = 0, std::string downsample = {});
    /// Cancels its queued requests and drops its cached tiles.
    ~RemoteTileSource() override;

    const LayerInfo& layer() const { return layer_; }
    const std::string& target() const { return target_; }
    std::size_t plane() const { return plane_; }

    std::size_t levelCount() const override { return sizes_.size(); }
    std::size_t width(std::size_t level) const override { return sizes_.at(level).first; }
    std::size_t height(std::size_t level) const override { return sizes_.at(level).second; }
    PlaneView readyTile(const TileIndex& index, std::shared_ptr<const void>& keep) const override;
    void request(std::vector<TileIndex> tiles, std::function<void()> onReady) const override;

private:
    std::shared_ptr<TileFetcher> fetcher_;
    std::string target_;
    LayerInfo layer_;
    std::size_t plane_ = 0;
    std::string downsample_;
    std::uint64_t id_ = 0;
    std::vector<std::pair<std::size_t, std::size_t>> sizes_;
};

/// A server's layer as a Layer::remote: its geometry, and a fresh
/// RemoteTileSource for each caller and plane.
class FV_CORE_EXPORT RemoteLayerPixels : public RemotePixels {
public:
    /// `server` names the server in displayName(), e.g. "cluster".
    RemoteLayerPixels(std::shared_ptr<TileFetcher> fetcher, std::string server, std::string target, LayerInfo layer,
                      std::string downsample = {});

    std::size_t width() const override { return layer_.width; }
    std::size_t height() const override { return layer_.height; }
    std::size_t planeCount() const override { return layer_.planes; }
    const Metadata& metadata() const override { return layer_.metadata; }
    std::string displayName() const override;
    PixelRect tiledPixels() const override { return layer_.shown; }
    std::shared_ptr<const TileSource> tiles(std::size_t plane) const override;

    const LayerInfo& layer() const { return layer_; }

    /// A layer for a frame: name, placement, crop and these pixels.
    static Layer makeLayer(std::shared_ptr<TileFetcher> fetcher, const std::string& server, const std::string& target,
                           const LayerInfo& layer);

private:
    std::shared_ptr<TileFetcher> fetcher_;
    std::string server_, target_;
    LayerInfo layer_;
    std::string downsample_;
};

} // namespace fv::remote
