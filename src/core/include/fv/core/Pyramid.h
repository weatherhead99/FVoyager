#pragma once
// Resolution pyramids of image planes (docs/DESIGN.md §4): level 0 is the
// plane itself, each further level halves the one below in both directions,
// down to a single tile. Levels hold data values, not colours, so changing
// levels, stretch or colour map never rebuilds them.
//
// How a level is made from the one below is a Downsampler: `mean` (the
// default), `median`, `max` or `decimate`, or one added to the registry
// (`wavelet` is planned). §4 lists what each is for.

#include "fv/core/ImagePlane.h"
#include "fv/core/TileSource.h"
#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fv {

/// Makes one pyramid level from the level below it.
class FV_CORE_EXPORT Downsampler {
public:
    virtual ~Downsampler();

    /// Registry name, e.g. "mean".
    virtual std::string name() const = 0;

    /// Pixels of the finer level needed around each output pixel's 2×2
    /// block (a filter's reach; 0 for block methods such as mean).
    virtual std::size_t margin() const { return 0; }

    /// Computes `out` (w × h, row-major) from `in`, the finer level's
    /// (2w + 2m) × (2h + 2m) pixels (row-major, m = margin()) starting at
    /// finer pixel (2 x0 - m, 2 y0 - m) for output pixel (x0, y0). NaN in
    /// `in` is no data: blank, NaN/Inf, or outside the image. NaN in `out`
    /// marks an output pixel with no data.
    virtual void downsample(const float* in, float* out, std::size_t w, std::size_t h) const = 0;

    /// True if an output pixel is just the top-left pixel of its block, so
    /// level n is every 2^n-th pixel of level 0 and can be read directly.
    virtual bool strided() const { return false; }
};

/// The default method: the mean of each 2×2 block's valid pixels.
FV_CORE_EXPORT std::shared_ptr<const Downsampler> meanDownsampler();

/// Looks up a method by name (nullptr if unknown). Built in: "mean",
/// "median" (of each block's valid pixels, the middle two averaged; from
/// level to level, so an approximation of the whole block's median), "max"
/// and "decimate" (every 2^n-th pixel). `registerDownsampler`
/// adds one (e.g. from a plugin), replacing any of the same name.
FV_CORE_EXPORT std::shared_ptr<const Downsampler> findDownsampler(const std::string& name);
FV_CORE_EXPORT void registerDownsampler(std::shared_ptr<const Downsampler> method);
FV_CORE_EXPORT std::vector<std::string> downsamplerNames();

/// One computed tile of a level ≥ 1: float32, row-major, NaN = no data.
struct FV_CORE_NO_EXPORT PyramidTile {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<float> data;

    PlaneView view() const {
        PlaneView v;
        v.data = data.data();
        v.type = dip::DT_SFLOAT;
        v.width = width;
        v.height = height;
        v.strideX = 1;
        v.strideY = static_cast<std::ptrdiff_t>(width);
        return v;
    }
};

/// The pyramid of one plane. Tiles of levels ≥ 1 are computed from the
/// level below (recursively), either when asked for directly (`tile`) or on
/// a shared pool of worker threads (`request`), and kept in a process-wide
/// cache with a memory budget, so evicted tiles are simply recomputed.
/// Thread-safe. `request` needs the pyramid to be owned by a shared_ptr.
class FV_CORE_EXPORT Pyramid : public TileSource, public std::enable_shared_from_this<Pyramid> {
public:
    /// `keep` owns the plane's data and is held for the pyramid's lifetime.
    Pyramid(const PlaneView& base, std::shared_ptr<const void> keep,
            std::shared_ptr<const Downsampler> method = meanDownsampler());
    ~Pyramid() override;
    Pyramid(const Pyramid&) = delete;
    Pyramid& operator=(const Pyramid&) = delete;

    const PlaneView& base() const { return base_; }
    const Downsampler& method() const { return *method_; }

    std::size_t levelCount() const override { return sizes_.size(); }
    std::size_t width(std::size_t level) const override { return sizes_.at(level).first; }
    std::size_t height(std::size_t level) const override { return sizes_.at(level).second; }

    /// Level 0 is always ready; higher levels once computed (and cached).
    PlaneView readyTile(const TileIndex& index, std::shared_ptr<const void>& keep) const override;
    /// Computes the tiles on the worker pool, in the order given.
    void request(std::vector<TileIndex> tiles, std::function<void()> onReady) const override;

    /// A view of tile (tx, ty) of `level`. Level 0 views the base plane
    /// directly (native type, its blank value); higher levels are float32
    /// and `keep` holds the tile's memory while the view is used.
    PlaneView tileView(std::size_t level, std::size_t tx, std::size_t ty,
                       std::shared_ptr<const PyramidTile>& keep) const;

    /// Tile (tx, ty) of a level ≥ 1, computing it if needed (on this thread).
    std::shared_ptr<const PyramidTile> tile(std::size_t level, std::size_t tx, std::size_t ty) const;
    /// Tile (tx, ty) of a level ≥ 1 if it is in the cache, else nullptr.
    std::shared_ptr<const PyramidTile> cachedTile(std::size_t level, std::size_t tx, std::size_t ty) const;

    /// Worker threads computing requested tiles, for all pyramids (default:
    /// one fewer than the processor cores, 1 to 8).
    static std::size_t workerCount();

    /// Memory budget for computed tiles of all pyramids together (bytes).
    static void setCacheBudget(std::size_t bytes);
    static std::size_t cacheBudget();

private:
    /// Fills `out` (w × h) with the given rect of `level` as float, NaN
    /// where there is no data or the rect is outside the level.
    void read(std::size_t level, std::ptrdiff_t x0, std::ptrdiff_t y0, std::size_t w, std::size_t h,
              float* out) const;

    PlaneView base_;
    std::shared_ptr<const void> keep_;
    std::shared_ptr<const Downsampler> method_;
    std::vector<std::pair<std::size_t, std::size_t>> sizes_;
    std::uint64_t id_;
};

} // namespace fv
