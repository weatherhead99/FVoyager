#pragma once
// What the remote API can do, independent of transport and GUI: the server
// (RemoteServer) decodes requests into these commands and calls a RemoteApi
// implementation on the host thread. TargetStore is the headless
// implementation; the application extends it to drive the window.

#include "fv/core/Display.h"
#include "fv/core/FrameServer.h"
#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/Roi.h"
#include "fv/core/Trim.h"
#include "fv/core/World.h"
#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <diplib.h>

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fv::remote {

/// Thrown by RemoteApi implementations; sent to the client as an Error.
class FV_CORE_EXPORT RemoteError : public std::runtime_error {
public:
    enum class Code { Internal, Unauthorized, BadRequest, NotFound, Unsupported };
    RemoteError(Code code, const std::string& message) : std::runtime_error(message), code_(code) {}
    Code code() const { return code_; }

private:
    Code code_;
};

/// One layer's pixels and placement, sent or returned.
struct FV_CORE_EXPORT LayerData {
    std::string name;
    dip::Image image;
    Metadata metadata;
    std::optional<Affine2D> toFrame;   ///< explicit placement (returned: always set)
    std::optional<PixelRect> crop;
    std::string label = {};   ///< drawn in the layer's outline; "" = the name
    /// Layer::ignoredSections, for plugins that show a layer's result with
    /// its header; not part of the wire protocol.
    std::vector<std::string> ignoredSections = {};
    /// Layer::scan and Layer::ccd, likewise.
    std::optional<ScanOrder> scan = std::nullopt;
    std::optional<CcdSections> ccd = std::nullopt;
};

/// Create or update a named target (docs/DESIGN.md §8, "Targets").
struct FV_CORE_EXPORT ShowCommand {
    std::string target;
    std::vector<LayerData> layers;
    std::string layout;          ///< "", "auto", "grid", "detsec", "explicit"
    bool resetView = false;
    bool resetLevels = false;
    /// Show it in the window (clients' show() always does). False: create
    /// or update it quietly (e.g. a plugin's result); the window still
    /// follows if it is already showing this target.
    bool display = true;
};

struct TargetSummary {
    std::string name;
    std::vector<std::string> layers;
    std::string layout;
    bool displayed = false;
    std::string source;          ///< "remote", "file", "file:<path>" (opened from a file), "math:<expression>"
    std::optional<int> hdu;      ///< "file:<path>": the entry shown; unset: several as one frame
    WorldSource worldSource = WorldSource::None;   ///< where its world coordinates come from
    /// Changes whenever its pixels or geometry do (each show() or update),
    /// unique within the server's lifetime; 0: not known (an older server,
    /// or a viewer's file). A mirror that missed events compares it.
    std::uint64_t revision = 0;
};

// Every member has an initializer, so commands can name only the fields
// they set ({.autoLevels = "zscale"}) without -Wmissing-field-initializers.
struct DisplayCommand {
    std::string target = {};             ///< empty = the displayed target
    std::optional<double> low = std::nullopt;
    std::optional<double> high = std::nullopt;
    std::string autoLevels = {};         ///< "" or an autoLevelModeName(): "percentile", "minmax", "zscale", "sigma"
    std::string stretch = {};            ///< "" or a stretchName()
    std::string colormap = {};           ///< "" or a colour map's name (namedColorMap)
    /// Parameters of autoLevels' method (only with it); unset: AutoLevels' defaults.
    std::optional<double> lowPercent = std::nullopt;
    std::optional<double> highPercent = std::nullopt;
    std::optional<double> contrast = std::nullopt;
    std::optional<double> sigma = std::nullopt;
    std::string levelsRoi = {};   ///< with autoLevels: the name of an ROI of the target to take them from
    /// The colour map's contrast (> 0) and bias (docs/DESIGN.md §5); unset: keep.
    std::optional<double> colorContrast = std::nullopt;
    std::optional<double> colorBias = std::nullopt;
};

struct RegionsCommand {
    std::string target;          ///< empty = the displayed target
    std::vector<Region> regions;
    bool replace = false;        ///< drop earlier remote regions first
};

/// Change the window's view (centre and zoom in frame coordinates: pixel
/// centres at integers, 0-based, y up) and/or the cube plane shown.
struct ViewCommand {
    std::string target;              ///< empty = what the window shows
    std::optional<double> centerX;   ///< unset: keep (or the image centre after fit)
    std::optional<double> centerY;
    std::optional<double> zoom;      ///< screen pixels per image pixel; unset: keep
    bool fit = false;                ///< zoom to fit first (then centre/zoom apply)
    std::optional<std::size_t> plane;
};

/// The window's view of a target.
struct ViewState {
    std::string target;              ///< its name
    bool shown = false;              ///< on screen; else a view kept for later (if any)
    static constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    double centerX = kNaN;
    double centerY = kNaN;
    double zoom = kNaN;              ///< NaN: fit (not shown yet / headless)
    double xMin = kNaN;              ///< visible rectangle (pixel edges); NaN if not shown
    double xMax = kNaN;
    double yMin = kNaN;
    double yMax = kNaN;
    std::size_t plane = 0;
    std::size_t planes = 1;          ///< plane count of the frame
    /// The window's View ▸ Keep View (docs/DESIGN.md §8, "Target settings
    /// and Keep View"): when on, moving to another target carries the
    /// window's `keepParts` over, replacing the target's own settings.
    /// Off with no parts on a headless server.
    bool keepView = false;
    std::vector<std::string> keepParts;   ///< checked parts: "view", "plane", "levels", "stretch_color",
                                          ///< "layers", "trims", "orientation", "world"
};

/// How a target is shown beyond its pixels and view (docs/DESIGN.md §8,
/// "Target settings and Keep View"). An unset part was never set: a viewer
/// leaves its own value when it shows the target.
struct FrameSettings {
    std::optional<std::vector<Trim>> trims;   ///< applied in order (fv::applyTrims)
    /// Linear part (fv::isOrientation) per fv::turnKey; identity turns are
    /// left out. Keys need not name a current layer: they apply to layers
    /// of that name in later updates.
    std::optional<std::map<std::string, Affine2D>> turns;
    std::optional<WorldSettings> world;       ///< `profile` is never set by clients
    friend bool operator==(const FrameSettings&, const FrameSettings&) = default;
};

/// Replaces the parts of a target's settings that `settings` has.
struct FrameSettingsCommand {
    std::string target;              ///< empty = what the window shows
    FrameSettings settings;
};

/// A target's settings and what they give.
struct FrameSettingsState {
    std::string target;
    bool shown = false;              ///< on screen
    FrameSettings settings;          ///< as stored
    /// The world coordinates the settings give for the target's layers
    /// (turns and trims applied).
    WorldSource worldSource = WorldSource::None;
    std::string worldDescription;
    std::vector<std::string> worldNotes;
    std::vector<WorldAxisInfo> worldAxes;
    std::vector<std::string> trimNotes;   ///< steps that could not be applied
};

/// Reply of a plugin method: JSON text plus named arrays (LayerData::name).
struct PluginResult {
    std::string json = "{}";
    std::vector<LayerData> arrays;
};

/// A layer's geometry without its pixels (get_geometry): what a viewer
/// pulling from a server needs before asking for tiles.
struct FV_CORE_EXPORT LayerInfo {
    std::string name;
    std::string label;   ///< drawn in the layer's outline; "" = the name
    std::size_t width = 0;
    std::size_t height = 0;
    std::size_t planes = 1;
    dip::DataType type;                ///< of the displayed values (level-0 tiles)
    Metadata metadata;
    Affine2D toFrame;
    std::optional<PixelRect> crop;
    PixelRect shown;                   ///< pixels drawn; the pyramid covers these
    std::optional<double> blank;       ///< no-data value of level-0 tiles
};

/// Tiles of one layer's resolution pyramid (fv/core/TileSource.h), built
/// over its shown pixels.
struct TilesCommand {
    static constexpr std::size_t kMaxTiles = 64;
    std::string target;                ///< empty = what the window shows
    std::string layer;                 ///< empty = the only layer
    std::size_t plane = 0;
    std::size_t level = 0;
    std::vector<std::pair<std::size_t, std::size_t>> tiles;   ///< (tx, ty)
    std::string downsample;            ///< empty = "mean"
};

/// A directory entry on a server's disk (list_files).
struct FileEntry {
    std::string name;            ///< in the directory; the full path for a root
    bool directory = false;
    std::uint64_t size = 0;
    std::int64_t modified = 0;   ///< seconds since the epoch
};

struct FileListing {
    std::string path;            ///< resolved; empty for the roots
    std::string parent;          ///< empty when `path` is a root (or the roots)
    std::vector<FileEntry> entries;
    std::vector<std::string> roots;
    bool truncated = false;
};

/// Open a file on the server's disk as a target (open_file).
struct OpenFileCommand {
    std::string path;
    std::string target;          ///< empty = the file's name
    std::optional<int> hdu;      ///< unset: all image HDUs as one frame if several, else the default
    std::string hduName;         ///< or the entry by name (extName: EXTNAME, an HDF5 path)
};

/// Which entry's header readHeader gives.
struct HeaderCommand {
    std::string path;
    std::optional<int> hdu;      ///< unset (and no name): entry 0
    std::string hduName;         ///< or by name
};

/// Image Math (docs/DESIGN.md §7, fv/core/ImageMath.h) into a target.
struct MathCommand {
    std::string expression;
    std::string target;                          ///< empty = "math (<first input's target>)"
    std::map<std::string, std::string> bindings; ///< label -> target name
    bool float64 = false;
    bool checkOnly = false;                      ///< nothing computed or stored
    bool recompute = false;                      ///< recompute the result when an input changes
};

struct MathOutcome {
    std::optional<TargetSummary> target;   ///< the result (unset when only checked)
    std::vector<std::string> inputs;       ///< per input: the target it was bound to
    std::string reference;                 ///< whose layers, placement and settings the result has
    std::vector<std::string> notes;
    std::string summary;                   ///< e.g. "2 layers, 2048 × 4096, float32"
};

/// A file's entries on the server's disk (list_hdus).
struct HduListing {
    std::string path;                        ///< resolved
    std::vector<io::ImageFileEntry> hdus;
    std::vector<int> mosaic;                 ///< what openFile without an hdu places as one frame (< 2: none)
};

/// The colour map names `colormap` takes on a host (list_color_maps); each
/// also with "_r", reversed.
struct ColorMapNames {
    std::vector<std::string> presets;   ///< built in
    std::vector<std::string> own;       ///< the host's colour map folder's, sorted
};

/// A viewer's state of a target's layers, sent with each analysis so the
/// server's answer matches what the viewer shows.
struct LayerState {
    std::string name;                ///< checked against the server's layer at this index
    bool visible = true;
    std::optional<PixelRect> crop;   ///< unset: the whole image
};

/// What an analysis covers (docs/DESIGN.md §8, Headless server).
struct FrameQuery {
    std::string target;              ///< empty = what the window shows
    std::size_t plane = 0;
    std::vector<LayerState> layers;  ///< empty = as stored; else one per layer, in frame order
    std::optional<Region> area;      ///< frame coordinates; unset = everything
};

/// The query for `frame` as the viewer has it: its layers' names,
/// visibility and crops.
FV_CORE_EXPORT FrameQuery frameQuery(std::string target, const Frame& frame, std::size_t plane,
                                     std::optional<Region> area = std::nullopt);

/// Largest raster (GetRaster) a server sends: 64 MB of doubles.
inline constexpr std::size_t kMaxRasterPixels = std::size_t{1} << 23;

/// One tile: 2-D, level 0 in the layer's type, higher levels float32 with
/// NaN for no data. Edge tiles are smaller than the tile size.
struct FV_CORE_NO_EXPORT TileData {
    std::size_t tx = 0;
    std::size_t ty = 0;
    dip::Image image;
};

/// Settings: a target's FrameSettings changed (from a client or the GUI).
enum class TargetEvent { Updated, Added, Removed, Displayed, Settings };

/// Calls arrive on the host thread, one at a time. Throw RemoteError for
/// failures the client should see.
/// What the views of a viewer's window keep in step (Window ▸ Lock).
struct ViewLocks {
    std::string pan;   ///< "" (off), "pixels" or "world"
    bool crosshair = false;
    bool levels = false;
    bool colors = false;   ///< colour map, stretch, contrast/bias
    bool plane = false;
    /// Views showing the same target share its levels, stretch, colour map
    /// and contrast/bias (whatever `levels` and `colors` say for the rest).
    bool sameTarget = true;
};

/// A request about the views of the viewer's window (docs/DESIGN.md §5).
struct ViewsCommand {
    enum class Action { List, New, Close, Show, Current, Arrange, Detach, Rename, Lock, Blink };
    Action action = Action::List;
    std::string view;          ///< empty: the current view
    std::string target;
    std::string arrangement;   ///< "single", "tiled", "tabs"; empty: unchanged
    std::string tiling;        ///< "grid", "row", "column"; empty: unchanged
    bool on = false;
    std::string name;
    ViewLocks locks;
    double interval = 0;       ///< blink: seconds; 0: unchanged
};

struct ViewInfo {
    std::string name;
    std::string target;   ///< empty: nothing
    bool current = false;
    bool detached = false;
};

struct ViewsState {
    std::vector<ViewInfo> views;
    std::string arrangement;
    std::string tiling;
    ViewLocks locks;
    bool blinking = false;
    double blinkInterval = 0;
};

class FV_CORE_EXPORT RemoteApi {
public:
    virtual ~RemoteApi();

    virtual void show(ShowCommand command) = 0;
    virtual std::vector<TargetSummary> targets() = 0;
    virtual std::vector<Region> regions(const std::string& target) = 0;
    /// All layers, or the one named `layer`; every plane, or only `plane`
    /// (then 2-D; BadRequest if a layer has no such plane).
    virtual std::vector<LayerData> data(const std::string& target, const std::string& layer,
                                        std::optional<std::size_t> plane = std::nullopt) = 0;
    virtual void setDisplay(const DisplayCommand& command) = 0;
    virtual void addRegions(RegionsCommand command) = 0;
    virtual void closeTarget(const std::string& target) = 0;
    /// The view of the target (see ViewState).
    virtual ViewState view(const std::string& target) = 0;
    /// Applies to the window if the target is on screen; otherwise kept and
    /// applied when the target is next shown. Throws BadRequest for invalid
    /// values (non-finite centre, zoom <= 0, plane out of range).
    virtual void setView(const ViewCommand& command) = 0;

    // Trims, turns and world settings (FrameSettings). The defaults throw
    // Unsupported.
    /// The target's settings and the world coordinates they give.
    virtual FrameSettingsState frameSettings(const std::string& target);
    /// Replaces the parts the command has; applies to the window if the
    /// target is on screen, otherwise kept for when it is shown. Throws
    /// BadRequest for invalid parts (an empty region name, a turn that is
    /// not flips and quarter turns, an invalid manual map, a profile map,
    /// an alternate other than ' ' or 'A'..'Z').
    virtual void setFrameSettings(const FrameSettingsCommand& command);

    // ROIs (fv/core/Roi.h): rectangles the user or a client draws, edited
    // from either side. `target` as above (empty: what the window shows).
    /// Creates the ROI or replaces the one with its name; an empty name gets
    /// the next free "roiN". Edges are snapped to whole pixels. Returns the
    /// stored ROI.
    virtual Region setRoi(const std::string& target, Region roi) = 0;
    /// Removes the ROI named `name`, or all ROIs if `name` is empty.
    virtual void removeRoi(const std::string& target, const std::string& name) = 0;
    /// The ROI's pixels: one cut-out per layer it covers (all planes, or
    /// only `plane`), placed in frame coordinates by LayerData::toFrame.
    virtual std::vector<LayerData> roiData(const std::string& target, const std::string& roi,
                                           std::optional<std::size_t> plane = std::nullopt) = 0;
    virtual RoiStats roiStats(const std::string& target, const std::string& roi, std::size_t plane) = 0;

    /// Calls a method a viewer plugin registered (docs/DESIGN.md §7);
    /// `plugin` "" with method "list" lists them. Parameters and the result
    /// are JSON objects. Unsupported if the viewer has no plugins.
    virtual PluginResult callPlugin(const std::string& plugin, const std::string& method,
                                    const std::string& paramsJson) = 0;

    // Pulling (docs/DESIGN.md §8, Headless server). The defaults throw
    // Unsupported.
    /// Every layer's geometry, in frame order.
    virtual std::vector<LayerInfo> geometry(const std::string& target);
    /// The tiles asked for, in that order. BadRequest for more than
    /// TilesCommand::kMaxTiles, an unknown method, or tiles outside the level.
    virtual std::vector<TileData> tiles(const TilesCommand& command);

    // Analyses of a target as a viewer shows it (fv/core/FrameServer.h).
    // NotFound for an unknown target, BadRequest for a plane it lacks or
    // layer states that do not match its layers. The defaults throw
    // Unsupported.
    virtual FrameHistogram histogram(const FrameQuery& query, const HistogramSpec& spec);
    virtual LineProfile profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width,
                                ProfileReduce reduce);
    /// BadRequest if it would hold more than `maxPixels` (capped at
    /// kMaxRasterPixels; 0 = that).
    virtual FrameRaster raster(const FrameQuery& query, std::size_t maxPixels = 0);
    /// frameSpectral. BadRequest for a bad spec, or a result (one segment's
    /// size) over kMaxRasterPixels.
    virtual SpectralEstimate spectral(const FrameQuery& query, const SpectralSpec& spec);
    /// roiStats for a rectangle that need not be stored.
    virtual RoiStats areaStats(const FrameQuery& query, const Region& roi);

    // Files on the server's disk, inside its roots (fvoyager-server
    // --root). The defaults throw Unsupported.
    /// A directory's entries, or the roots for "". NotFound for a missing
    /// path, BadRequest for one outside the roots or not a directory.
    virtual FileListing listFiles(const std::string& path);
    /// Reads the file into a target (source "file:<path>"); again: reloads.
    virtual TargetSummary openFile(const OpenFileCommand& command);
    /// The file's entries (HDUs, datasets, variables), as the HDU list shows them.
    virtual HduListing listHdus(const std::string& path);
    /// An entry's header or attributes, as the Header panel shows them.
    virtual Metadata readHeader(const HeaderCommand& command);
    /// The views of the window (a viewer only); Unsupported elsewhere.
    virtual ViewsState views(const ViewsCommand& command);

    /// Computes an expression over targets into a new one, shown
    /// (BadRequest for an expression that does not parse or resolve, or a
    /// result named after one of its inputs). The default throws Unsupported.
    virtual MathOutcome math(const MathCommand& command);
};

} // namespace fv::remote
