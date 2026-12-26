#pragma once
// Images read in parts from disk (docs/DESIGN.md, milestone 7, step 4): an
// image larger than a share of the machine's memory becomes a layer whose
// pixels stay in its file. The canvas reads the tiles it shows (cfitsio
// subsets, HDF5 hyperslabs; ImageFile::readRegion); zoomed out, a strided
// sample comes first and exact averages of the finer levels follow.
// Histograms, profiles, cut-outs and ROI statistics read the part they
// need; reading the whole image is refused above a limit.

#include "fv/core/Frame.h"
#include "fv/core/FrameServer.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/core/Pyramid.h"
#include "fv/core/TileSource.h"
#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace fv::io {

/// The machine's physical memory in bytes (0 if unknown).
FV_CORE_EXPORT std::size_t physicalMemory();

/// When an image is read in parts, and how much may be read whole: as
/// shares of physicalMemory() (the settings files.read_in_parts and
/// files.whole_read_limit, in percent). Defaults 20 % and 50 %.
struct FV_CORE_EXPORT ReadLimits {
    double partsPercent = 20.0;   ///< read in parts above this (0: never)
    double wholePercent = 50.0;   ///< refuse whole reads above this
    std::size_t partsAbove() const;   ///< in bytes
    std::size_t wholeLimit() const;   ///< in bytes
    static void set(const ReadLimits& limits);
    static ReadLimits current();
};

/// Bytes an image entry takes in memory in its own type (all planes).
FV_CORE_EXPORT std::size_t imageBytes(const ImageFileEntry& entry);
/// "1.6 GB": bytes for messages.
FV_CORE_EXPORT std::string formatBytes(std::size_t bytes);

/// Whether entry `hdu` of `file` is to be read in parts: larger than
/// ReadLimits::partsAbove() and readable in parts (canReadRegion).
FV_CORE_EXPORT bool readsInParts(const ImageFile& file, int hdu);

/// One image entry of a file, read in parts: a Layer::remote.
class FV_CORE_EXPORT FilePixels final : public RemotePixels, public std::enable_shared_from_this<FilePixels> {
public:
    /// Reads the entry's header and size. Throws what the file throws.
    static std::shared_ptr<FilePixels> open(ImageFile& file, int hdu);

    std::size_t width() const override { return width_; }
    std::size_t height() const override { return height_; }
    std::size_t planeCount() const override { return planes_; }
    const Metadata& metadata() const override { return metadata_; }
    std::string displayName() const override;
    PixelRect tiledPixels() const override;
    using RemotePixels::tiles;
    /// Throws std::invalid_argument for an unknown method.
    std::shared_ptr<const TileSource> tiles(std::size_t plane, const std::string& downsample) const override;
    std::shared_ptr<FrameServer> server() const override;

    const std::string& path() const { return path_; }
    int hdu() const { return hdu_; }
    /// Its pixels in memory, in their own type, all planes.
    std::size_t bytes() const { return bytes_; }
    /// dip's type of the pixels when read whole.
    dip::DataType dataType() const { return type_; }

    /// Pixels `rect` (clipped to the image) of `plane`, as a float32 image
    /// with NaN for no data. Throws std::runtime_error when larger than
    /// ReadLimits::wholeLimit().
    std::shared_ptr<ImageDocument> readCutout(const PixelRect& rect, std::size_t plane) const;
    /// The whole image in its own type, as ImageFile::readImage gives it.
    /// Throws std::runtime_error when larger than ReadLimits::wholeLimit().
    std::shared_ptr<ImageDocument> readWhole() const;

    /// Tile (tx, ty) of `level` of the pyramid over `shown` (its pixels in
    /// this image, e.g. a layer's shownPixels()) of `plane`, made by
    /// `method`, as the remote API's tiles: level 0 in dataType(), coarser
    /// levels float32 with NaN for no data. Up to kExactLevels each is made
    /// from the file at full resolution, coarser ones from every 2^level-th
    /// pixel (as all are for a strided() method). Read now, on the calling thread; throws std::out_of_range for
    /// a level or tile outside the pyramid.
    dip::Image tile(std::size_t plane, const PixelRect& shown, std::size_t level, std::size_t tx, std::size_t ty,
                    const Downsampler& method) const;

    /// Highest level whose tiles are made exactly (each from the level
    /// below, down to the file): a tile of level 4 reads 4096² pixels.
    /// Coarser levels stay strided samples (an exact one would read most
    /// of the file).
    static constexpr std::size_t kExactLevels = 4;

    struct Plane;   // the tiles of one plane, shared by its sources

private:
    FilePixels() = default;
    std::string path_;
    int hdu_ = -1;
    std::size_t width_ = 0, height_ = 0, planes_ = 1, bytes_ = 0;
    dip::DataType type_;
    Metadata metadata_;
    std::string extName_;
    mutable std::mutex mutex_;
    mutable std::map<std::size_t, std::weak_ptr<Plane>> planesShared_;
    mutable std::shared_ptr<FrameServer> server_;
};

/// The layer's FilePixels, if it is read in parts.
FV_CORE_EXPORT std::shared_ptr<const FilePixels> filePixels(const Layer& layer);

/// The error a whole read above the limit gives: what, how big, the limit,
/// and what to do instead.
FV_CORE_EXPORT std::string tooLargeMessage(const std::string& what, std::size_t bytes);

} // namespace fv::io
