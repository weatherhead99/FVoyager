#pragma once
// Where the canvas gets an image's tiles from (docs/DESIGN.md §4): the
// local resolution pyramid now, fvoyager-server over the network later.
// Tiles that are not ready are asked for and arrive later, so drawing never
// waits for them.

#include "fv/core/ImagePlane.h"
#include "fv/core/export.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace fv {

/// One tile: level 0 is full resolution, each level halves the one below.
struct FV_CORE_NO_EXPORT TileIndex {
    std::size_t level = 0;
    std::size_t tx = 0;
    std::size_t ty = 0;
    bool operator==(const TileIndex&) const = default;
};

class FV_CORE_EXPORT TileSource {
public:
    static constexpr std::size_t kTileSize = 256;

    virtual ~TileSource();

    /// Number of levels, at least 1; the last fits in one tile.
    virtual std::size_t levelCount() const = 0;
    virtual std::size_t width(std::size_t level) const = 0;
    virtual std::size_t height(std::size_t level) const = 0;
    std::size_t tilesX(std::size_t level) const { return (width(level) + kTileSize - 1) / kTileSize; }
    std::size_t tilesY(std::size_t level) const { return (height(level) + kTileSize - 1) / kTileSize; }

    /// Level pixels per side covered by one pixel of `level` (2^level).
    static std::size_t scale(std::size_t level) { return std::size_t{1} << level; }

    /// (width, height) of each level of a pyramid over a w × h image: each
    /// halves the one below, rounding up, until one tile holds it. Every
    /// source uses these sizes, so local and remote tiles line up.
    static std::vector<std::pair<std::size_t, std::size_t>> levelSizes(std::size_t w, std::size_t h) {
        std::vector<std::pair<std::size_t, std::size_t>> sizes{{w, h}};
        while (std::max(w, h) > kTileSize) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            sizes.emplace_back(w, h);
        }
        return sizes;
    }

    /// The tile if it can be had without waiting, else an invalid view.
    /// `keep` holds its memory while the view is used.
    virtual PlaneView readyTile(const TileIndex& index, std::shared_ptr<const void>& keep) const = 0;

    /// Asks for tiles that were not ready, most wanted first. Replaces this
    /// source's previous request: tiles asked for then and not started yet
    /// are dropped (an empty list only cancels). `onReady` is called, on any
    /// thread, each time one of them becomes ready.
    virtual void request(std::vector<TileIndex> tiles, std::function<void()> onReady) const = 0;
};

} // namespace fv
