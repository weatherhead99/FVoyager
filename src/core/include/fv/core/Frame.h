#pragma once
// A frame is one canvas: layers of images placed in a common coordinate
// system (docs/DESIGN.md §3). Simple mode is a frame with one layer.

#include "fv/core/Geometry.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/World.h"
#include "fv/core/export.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

/// Where a layer's data comes from. Files: path + 0-based HDU. Later also
/// remote channels and graph nodes.
struct FV_CORE_EXPORT SourceRef {
    std::string path;
    int hdu = -1;

    /// e.g. "file.fits[3]"
    std::string displayName() const;
    friend bool operator==(const SourceRef&, const SourceRef&) = default;
};

class TileSource;
class FrameServer;

/// Pixels that live elsewhere (a layer pulled from a server, docs/DESIGN.md
/// §8): sizes, header and tiles, but no ImageDocument to read them from.
class FV_CORE_EXPORT RemotePixels {
public:
    virtual ~RemotePixels();
    virtual std::size_t width() const = 0;
    virtual std::size_t height() const = 0;
    virtual std::size_t planeCount() const = 0;
    virtual const Metadata& metadata() const = 0;
    /// e.g. "cluster:fp/ccd07"
    virtual std::string displayName() const = 0;
    /// The pixels the tiles cover (the shown pixels where they live); tile
    /// (0, 0) of level 0 starts at its corner.
    virtual PixelRect tiledPixels() const = 0;
    /// A new tile source for a plane, over tiledPixels() (each caller gets
    /// its own, so their requests do not replace each other's).
    virtual std::shared_ptr<const TileSource> tiles(std::size_t plane) const = 0;
    /// Computes analyses of frames of these pixels where they live
    /// (fv/core/FrameServer.h); null if nothing does.
    virtual std::shared_ptr<FrameServer> server() const { return nullptr; }
};

/// Pixels still being read (docs/DESIGN.md, milestone 7, step 3): a layer
/// placed from its header before its pixels arrive. Its tiles never come;
/// the layer is drawn empty until a document replaces it
/// (TargetStore::fillPending).
class FV_CORE_EXPORT PendingPixels final : public RemotePixels {
public:
    PendingPixels(std::size_t width, std::size_t height, std::size_t planes, Metadata metadata,
                  std::string displayName);
    std::size_t width() const override { return width_; }
    std::size_t height() const override { return height_; }
    std::size_t planeCount() const override { return planes_; }
    const Metadata& metadata() const override { return metadata_; }
    std::string displayName() const override { return displayName_; }
    PixelRect tiledPixels() const override;
    std::shared_ptr<const TileSource> tiles(std::size_t plane) const override;

private:
    std::size_t width_, height_, planes_;
    Metadata metadata_;
    std::string displayName_;
};

struct FV_CORE_EXPORT Layer {
    std::string name;   ///< e.g. EXTNAME "Segment05"
    SourceRef source;
    std::shared_ptr<ImageDocument> document;

    Affine2D toFrame;                 ///< layer data coords -> frame coords
    std::optional<PixelRect> crop;    ///< pixels shown (e.g. DATASEC); all if unset
    bool visible = true;
    /// Instead of a document: pixels pulled from a server (last, so
    /// aggregate initialisation of the fields above stays as it was).
    std::shared_ptr<const RemotePixels> remote;
    /// The order its pixels were read in, if known (from an instrument
    /// profile, or whatever made the layer).
    std::optional<ScanOrder> scan = std::nullopt;
    /// Its prescans and image area, for a CCD output a profile describes.
    std::optional<CcdSections> ccd = std::nullopt;
    /// A short label drawn in the layer's outline instead of its name (an
    /// instrument profile's `[labels]`, or a client's); empty: the name.
    std::string label = {};
    /// Header section keywords (upper case) known to be wrong in this file,
    /// from an instrument profile's `[sections]`: not used as regions, for
    /// trimming or by tools that look for the overscan or data section.
    std::vector<std::string> ignoredSections = {};

    std::size_t width() const { return document ? document->width() : remote ? remote->width() : 0; }
    std::size_t height() const { return document ? document->height() : remote ? remote->height() : 0; }
    std::size_t planeCount() const {
        return document ? document->planeCount() : remote ? remote->planeCount() : 0;
    }
    /// Has pixels to show: a document or remote pixels.
    bool hasPixels() const { return document || remote; }
    /// Placed, but its pixels are still being read (PendingPixels).
    bool pending() const { return !document && dynamic_cast<const PendingPixels*>(remote.get()) != nullptr; }
    /// The header: the document's or the remote layer's.
    const Metadata& metadata() const;
    /// Whether `keyword` is one of `ignoredSections`.
    bool ignoresSection(std::string_view keyword) const;
    /// The pixels drawn: crop clipped to the image, or the whole image.
    PixelRect shownPixels() const;
    /// Frame-coordinate bounding box of the shown pixels.
    Bounds frameBounds() const;
};

/// A change of a layer's orientation on the canvas, in frame coordinates
/// (y up): mirror left–right or top–bottom, or a quarter turn
/// anticlockwise (left) or clockwise (right).
enum class Orientation { FlipHorizontal, FlipVertical, RotateLeft, RotateRight };

/// The linear map of one step (no translation).
FV_CORE_EXPORT Affine2D orientationStep(Orientation step);

/// Applies `linear` (flips and quarter turns, no translation) to the
/// layer's placement in frame coordinates, keeping the lower-left corner of
/// the layer's whole image (not only its crop) where it was. Pixel centres
/// on whole frame coordinates stay on them, so a step followed by its
/// inverse gives back exactly the placement it started from.
FV_CORE_EXPORT void orientLayer(Layer& layer, const Affine2D& linear);

/// True if `linear` is a combination of orientation steps: entries -1, 0
/// or 1, axis-aligned, determinant ±1, no translation.
FV_CORE_EXPORT bool isOrientation(const Affine2D& linear);

/// Pixel coordinates of a layer's image -> its scan order: x' counts pixels
/// along the fast axis and y' lines along the slow one, both from the first
/// pixel read (0, 0). A layer without a ScanOrder counts from its own pixel
/// (0, 0) along x, as if stored in the order it was read.
FV_CORE_EXPORT Affine2D scanMap(const Layer& layer);

/// Frame coordinates -> frame coordinates: the point read at the same place
/// in `to`'s scan order as the given one in `from`'s. Mirrored where the
/// readout is, so that prescans fall on prescans.
FV_CORE_EXPORT Affine2D sameScanPlace(const Layer& from, const Layer& to);

/// The name turns are kept under for layer `index` of a frame: its name,
/// or "#<index>" if it has none.
FV_CORE_EXPORT std::string turnKey(const Layer& layer, std::size_t index);

class FV_CORE_EXPORT Frame {
public:
    Frame() = default;
    /// Simple mode: one layer, identity placement.
    static Frame single(std::shared_ptr<ImageDocument> document);

    std::vector<Layer>& layers() { return layers_; }
    const std::vector<Layer>& layers() const { return layers_; }
    bool empty() const { return layers_.empty(); }

    /// Name of the layout that placed the layers, e.g. "DETSEC", "grid".
    const std::string& layoutName() const { return layoutName_; }
    void setLayoutName(std::string name) { layoutName_ = std::move(name); }

    /// Bounding box of all visible layers in frame coordinates.
    Bounds bounds() const;

    struct Hit {
        std::size_t layer = 0;
        double x = 0.0;   ///< layer data coordinates
        double y = 0.0;
        long long pixelX = 0;   ///< nearest pixel in the layer
        long long pixelY = 0;
    };
    /// Topmost (last) visible layer whose shown pixels contain the frame
    /// point, with the point in that layer's coordinates.
    std::optional<Hit> hitTest(double frameX, double frameY) const;

    /// Planes common to all layers (minimum plane count); 0 if empty.
    std::size_t planeCount() const;

private:
    std::vector<Layer> layers_;
    std::string layoutName_;
};

/// The frame's layers as resolveWorld (World.h) reads them: name, header,
/// placement and shown pixels. The headers are the layers'; the result
/// must not outlive the frame.
FV_CORE_EXPORT std::vector<WorldLayer> worldLayers(const Frame& frame);

} // namespace fv
