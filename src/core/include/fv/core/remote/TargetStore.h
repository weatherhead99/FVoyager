#pragma once
// Named targets created by the remote API, without any GUI: frames built
// from received arrays, per-target display settings and remote regions.
// Used as is by headless servers and tests; the application derives from it
// to mirror changes in the window (docs/DESIGN.md §8, "Targets").

#include "fv/core/Display.h"
#include "fv/core/Frame.h"
#include "fv/core/export.h"
#include "fv/core/ImageMath.h"
#include "fv/core/remote/RemoteApi.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv {
class Downsampler;
class Pyramid;
} // namespace fv

namespace fv::remote {

/// Display settings requested through the API. Unset ones leave whatever
/// the viewer shows (e.g. the colour map the user picked).
struct TargetDisplay {
    std::optional<Levels> levels;           ///< manual levels
    std::optional<AutoLevels> autoLevels;   ///< auto levels asked for; neither: the viewer's own
    std::string levelsRoi;                  ///< with autoLevels: from this ROI only (whole image if gone)
    std::optional<Stretch> stretch;
    std::string colormap;                   ///< ColorMap preset; empty = unset
    std::optional<double> colorContrast;    ///< the colour map's contrast; unset: the viewer's own
    std::optional<double> colorBias;
};

struct Target {
    std::string name;
    Frame frame;
    TargetDisplay display;
    std::vector<Region> remoteRegions;      ///< added through the API
    std::vector<Region> rois;               ///< ROIs (source "roi"), kept across updates
    std::optional<ViewCommand> pendingView; ///< set while not on screen; applied when shown
    FrameSettings settings;                 ///< trims, turns, world settings; kept across updates
    std::string file;                       ///< opened from this file (openFile); empty otherwise
    std::optional<int> fileHdu;             ///< the file's entry shown; unset: several as one frame
    /// Made from several files (a whole exposure): all of them, in order,
    /// also while one entry is shown, so the mosaic can come back; else empty.
    std::vector<std::string> mosaicFiles;
    /// Computed by Image Math: its expression and bindings (label -> target);
    /// empty otherwise (cleared when the target is shown anew).
    std::string expression;
    std::map<std::string, std::string> bindings;
    bool float64 = false;                   ///< the result's type (MathCommand::float64)
    std::vector<std::string> inputs;        ///< the targets it was computed from (Plan::names)
    /// Recomputed when one of `inputs` changes (shown or updated, or itself
    /// recomputed); turned off when one is closed.
    bool recompute = false;
    /// Why the last recompute did not happen (the old result is kept), or
    /// why recomputing stopped; empty otherwise.
    std::string mathNote;
    std::uint64_t revision = 0;             ///< TargetSummary::revision: set by showFrame
};

/// What a target made from a file starts with (docs/DESIGN.md §8, "Files
/// as targets"): where it came from, and the settings, ROIs and regions it
/// had when it was shown as the file.
struct FileTarget {
    std::string file;               ///< the file's path
    std::optional<int> hdu;         ///< the entry shown; unset: several as one frame
    std::vector<std::string> mosaicFiles;   ///< Target::mosaicFiles
    FrameSettings settings;         ///< trims, turns and world (the profile's map included)
    std::vector<Region> rois;       ///< source "roi"
    std::vector<Region> regions;    ///< added regions (Target::remoteRegions)
};

class FV_CORE_EXPORT TargetStore : public RemoteApi {
public:
    /// Called after every change (on the host thread).
    using Listener = std::function<void(const std::string& target, TargetEvent event)>;
    using RegionsListener = std::function<void(const std::string& target)>;

    void setListener(Listener listener) { listener_ = std::move(listener); }
    void setRegionsListener(RegionsListener listener) { regionsListener_ = std::move(listener); }

    const std::vector<Target>& all() const { return targets_; }
    const Target* find(const std::string& name) const;
    Target* find(const std::string& name);
    /// The target shown in the window: the most recently shown one.
    const std::string& displayed() const { return displayed_; }
    void setDisplayed(const std::string& name);
    /// The window shows something else now (e.g. a file); no event.
    void clearDisplayed() { displayed_.clear(); }

    /// ROIs of a target; throws RemoteError(NotFound).
    std::vector<Region> rois(const std::string& target);

    /// The window's canvas, for view()/setView() of what is on screen
    /// (validated commands; `target` already resolved). Without it (headless),
    /// views are only kept as Target::pendingView.
    struct WindowView {
        std::function<ViewState()> get;
        std::function<void(const ViewCommand&)> set;
    };
    void setWindowView(WindowView view) { windowView_ = std::move(view); }

    /// The window's views (docs/DESIGN.md §5): answers views(); without it
    /// (headless) views() is Unsupported.
    using ViewsHandler = std::function<ViewsState(const ViewsCommand&)>;
    void setViewsHandler(ViewsHandler handler) { viewsHandler_ = std::move(handler); }
    ViewsState views(const ViewsCommand& command) override {
        if (!viewsHandler_) return RemoteApi::views(command);
        return viewsHandler_(command);
    }

    /// The window's own record of settings (docs/DESIGN.md §8, "Target
    /// settings and Keep View"), for the window's file (`target` "") and the
    /// displayed target (its name): `get` gives the state as the window
    /// resolves it, `set` applies the parts given (already validated, and
    /// for a target already stored in Target::settings). Without them the
    /// displayed target is described from its stored settings and the
    /// window file's settings are Unsupported.
    struct WindowSettings {
        std::function<FrameSettingsState(const std::string& target)> get;
        std::function<void(const std::string& target, const FrameSettings&)> set;
    };
    void setWindowSettings(WindowSettings settings) { windowSettings_ = std::move(settings); }

    /// The window's View ▸ Keep View and its checked parts (keepPartId
    /// names), reported in every view() so a script can see that the
    /// window's settings will win. Off with no parts until set (headless).
    void setKeepView(bool on, std::vector<std::string> parts) {
        keepView_ = on;
        keepParts_ = std::move(parts);
    }

    /// What `settings` give for `frame`: its layers turned and trimmed (on a
    /// copy), the world coordinates resolved and the trim notes; `target`
    /// and `shown` are left unset. `regions` gives the regions to trim by
    /// for the turned frame, since header sections turn with their layers.
    static FrameSettingsState describeSettings(const Frame& frame, const FrameSettings& settings,
                                               const std::function<std::vector<Region>(const Frame&)>& regions);
    /// `frame` turned and trimmed by `settings` (a copy; the pixels are
    /// shared), and what could not be trimmed. `regions` as above.
    static Frame frameWithSettings(const Frame& frame, const FrameSettings& settings,
                                   const std::function<std::vector<Region>(const Frame&)>& regions,
                                   std::vector<std::string>* trimNotes = nullptr);
    /// `target`'s frame as a view shows it: turned and trimmed.
    static Frame frameAsShown(const Target& target);
    /// Checks the parts `settings` has; throws RemoteError(BadRequest).
    static void validateSettings(const FrameSettings& settings);

    /// Handles callPlugin (the application's plugins); unset: Unsupported.
    using PluginHandler = std::function<PluginResult(const std::string& plugin, const std::string& method,
                                                     const std::string& paramsJson)>;
    void setPluginHandler(PluginHandler handler) { pluginHandler_ = std::move(handler); }

    /// Places the layers of a show command: explicit transforms if any
    /// layer has one (or layout "explicit"), else "grid", "detsec" or
    /// automatic (identity for one layer, DETSEC if the metadata allows,
    /// else grid). Throws RemoteError for invalid input.
    static Frame buildFrame(const ShowCommand& command);

    /// True if `a` and `b` have the same layer names, sizes and placement,
    /// so a viewer can keep its view when one replaces the other.
    static bool sameGeometry(const Frame& a, const Frame& b);

    /// Pixels read for layers placed before them (fv::PendingPixels, a
    /// mosaic loading in the background): each goes into every target
    /// holding that pending layer, through showFrame(). False if none holds
    /// any of them any more (closed or replaced: stop reading).
    using PendingRead = std::vector<std::pair<std::shared_ptr<const RemotePixels>, std::shared_ptr<ImageDocument>>>;
    bool fillPending(const PendingRead& read);

    /// Creates or updates a target from a frame built elsewhere (e.g. layers
    /// pulled from a server); show() builds its frame and calls this.
    /// `resetView` is for subclasses that drive a window. Throws
    /// RemoteError(BadRequest) for an empty name.
    virtual void showFrame(const std::string& name, Frame frame, bool display = true, bool resetView = false,
                           bool resetLevels = false);

    /// `base`, or the first free of "base (2)", "base (3)", …; a target
    /// made from the same file and entry counts as free (it is replaced).
    std::string freeName(const std::string& base, const std::string& file = {},
                         std::optional<int> hdu = std::nullopt) const;
    /// Creates target `name` from a file's frame (or replaces the one of
    /// that name), with the settings, ROIs and regions in `from`; then
    /// shows it if `display`. Throws RemoteError(BadRequest) for an empty
    /// name.
    virtual void addFileFrame(const std::string& name, Frame frame, FileTarget from, bool display = true);
    /// Gives target `from` the name `to`: TargetEvent::Removed for the old
    /// name, then Added (and Displayed, if it is shown) for the new one.
    /// Throws RemoteError: NotFound, or BadRequest for an empty name or one
    /// another target has.
    virtual void renameTarget(const std::string& from, const std::string& to);

    // RemoteApi
    void show(ShowCommand command) override;
    std::vector<TargetSummary> targets() override;
    std::vector<Region> regions(const std::string& target) override;
    std::vector<LayerData> data(const std::string& target, const std::string& layer,
                                std::optional<std::size_t> plane = std::nullopt) override;
    void setDisplay(const DisplayCommand& command) override;
    void addRegions(RegionsCommand command) override;
    void closeTarget(const std::string& target) override;
    ViewState view(const std::string& target) override;
    void setView(const ViewCommand& command) override;
    FrameSettingsState frameSettings(const std::string& target) override;
    /// Stores the parts given and sends TargetEvent::Settings.
    void setFrameSettings(const FrameSettingsCommand& command) override;
    /// Creates or moves an ROI. An existing ROI keeps its colour, line style,
    /// width and fill where `roi` has the defaults (green, Default, 0, none).
    Region setRoi(const std::string& target, Region roi) override;
    /// Replaces the style of the ROI `name` (through setRoi, so overrides
    /// see it as an update); throws NotFound.
    Region setRoiStyle(const std::string& target, const std::string& name, const RegionStyle& style);
    void removeRoi(const std::string& target, const std::string& name) override;
    /// What copyRoiToAll did (or would do): the images that got the ROI,
    /// by target name ("" for an unnamed window file), and those of them
    /// whose own ROI of that name was elsewhere and was replaced.
    struct RoiCopy {
        std::vector<std::string> copied;
        std::vector<std::string> replaced;
    };
    /// Copies the ROI `name` of `from` (a target, or "" for what is shown)
    /// to every other target and to the window's file, at the same frame
    /// coordinates and with the same style, replacing ROIs of that name;
    /// with dryRun, only reports. Throws NotFound.
    RoiCopy copyRoiToAll(const std::string& from, const std::string& name, bool dryRun = false);
    std::vector<LayerData> roiData(const std::string& target, const std::string& roi,
                                   std::optional<std::size_t> plane = std::nullopt) override;
    RoiStats roiStats(const std::string& target, const std::string& roi, std::size_t plane) override;
    PluginResult callPlugin(const std::string& plugin, const std::string& method,
                            const std::string& paramsJson) override;
    std::vector<LayerInfo> geometry(const std::string& target) override;
    /// Computed on the calling thread from pyramids kept per layer, plane
    /// and method while the layer's data is in a target or the window's
    /// frame; their tiles share the tile cache (Pyramid::setCacheBudget).
    std::vector<TileData> tiles(const TilesCommand& command) override;
    /// Analyses run on the calling thread over a copy of the frame with the
    /// query's layer states applied. Layer indices count the layers with
    /// pixels, as geometry() lists them.
    FrameHistogram histogram(const FrameQuery& query, const HistogramSpec& spec) override;
    LineProfile profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width,
                        ProfileReduce reduce) override;
    FrameRaster raster(const FrameQuery& query, std::size_t maxPixels = 0) override;
    SpectralEstimate spectral(const FrameQuery& query, const SpectralSpec& spec) override;
    RoiStats areaStats(const FrameQuery& query, const Region& roi) override;

    /// Directories whose files listFiles/openFile serve (fvoyager-server
    /// --root); none (the default): they are Unsupported. Throws
    /// std::runtime_error for a root that is not a directory.
    void setFileRoots(const std::vector<std::filesystem::path>& roots);
    const std::vector<std::filesystem::path>& fileRoots() const { return roots_; }
    /// Most entries listFiles returns.
    static constexpr std::size_t kMaxFileEntries = 5000;
    FileListing listFiles(const std::string& path) override;
    // The same for the headless server and the viewer, which differ only in
    // resolveFile() and loadFile(). They read on the calling thread (the
    // server's: other requests wait).
    TargetSummary openFile(const OpenFileCommand& command) override;
    HduListing listHdus(const std::string& path) override;
    Metadata readHeader(const HeaderCommand& command) override;
    /// The entry a command names in `file`: by number (checked) or by name;
    /// nullopt if neither. Throws RemoteError(BadRequest).
    static std::optional<int> entryOf(const io::ImageFile& file, const std::optional<int>& hdu,
                                      const std::string& name);
    /// What opening `file` shows, wherever it is opened: the entry named
    /// (as entryOf); else, if `together` and it has several images, all of
    /// them as one frame (nullopt); else its default image; else its first
    /// table (a catalogue: a target with an empty frame). Throws
    /// RemoteError(BadRequest) if there is nothing to show, or for an entry
    /// without an image in a file that has images.
    static std::optional<int> entryToOpen(const io::ImageFile& file, const std::optional<int>& hdu,
                                          const std::string& name, bool together);
    /// Inputs resolve as pullFrame does (targets, or the window's file by
    /// its name for clients); the result copies the reference target's
    /// settings and ROIs. Computes on the calling thread.
    MathOutcome math(const MathCommand& command) override;
    /// How math() finds its inputs, for checking an expression elsewhere
    /// (the viewer's panel) exactly as it will run. Valid while the store is.
    math::Resolver mathResolver();

    /// Runs work off the host thread: `job` on a worker, then what it
    /// returns on the host thread. Only the latest job of a key matters: one
    /// waiting is replaced by a newer one of the same key (whose result is
    /// then never applied). Unset (headless): jobs run at once, on the
    /// calling thread.
    using Job = std::function<std::function<void()>()>;
    using TaskRunner = std::function<void(const std::string& key, Job job)>;
    void setTaskRunner(TaskRunner runner) { taskRunner_ = std::move(runner); }

    /// math() with the computing done through the task runner, so a window
    /// stays responsive. Checks at once (throws RemoteError as math() does);
    /// then `done` gets the outcome, or an error message, on the host
    /// thread. Not called if another run to the same name replaced this
    /// one before it started.
    using MathDone = std::function<void(const MathOutcome* outcome, const std::string& error)>;
    void startMath(const MathCommand& command, MathDone done);
    /// Turns recomputing a result on or off. Throws RemoteError: NotFound,
    /// or BadRequest if it is not a result or would recompute in a loop.
    void setRecompute(const std::string& target, bool on);
    /// Recomputes a result now (through the task runner), as a change of
    /// one of its inputs would. Throws RemoteError(NotFound, BadRequest).
    void recomputeNow(const std::string& target);

protected:
    /// The regular file a client's path names, as an absolute path; throws
    /// RemoteError. Here: one inside the file roots.
    virtual std::string resolveFile(const std::string& path) const;
    /// Loads a file for openFile() as a displayed target and returns the
    /// target's name. The command's path comes from resolveFile(), any
    /// [entry] suffix taken off. Here: without instrument profiles.
    virtual std::string loadFile(const OpenFileCommand& command);
    /// A result was recomputed, or its mathNote or recompute changed, on
    /// the host thread (after showFrame for a new result).
    virtual void mathChanged(const std::string& /*target*/) {}
    /// The target a request names: `name`, or the displayed one if empty.
    /// Throws RemoteError(NotFound).
    Target& resolve(const std::string& name);
    void notifyEvent(const std::string& target, TargetEvent event);
    void emitRegions(const std::string& target);
    /// Regions of a target's frame as turned by its settings.
    static std::vector<Region> targetRegions(const Target& target, const Frame& turned);

    /// Where a request's ROIs live: a target's, or the window file's.
    struct RoiOwner {
        std::vector<Region>* rois = nullptr;
        const Frame* frame = nullptr;
        std::string eventName;   ///< target name for regions events ("" or the file's name)
    };
    RoiOwner roiOwner(const std::string& target);
    static const Region& findRoi(const std::vector<Region>& rois, const std::string& name);

private:
    ViewState viewOf(const std::string& target);   // view() without the Keep View fields
    bool replaceStyle_ = false;   // inside setRoiStyle
    std::vector<Target> targets_;
    std::uint64_t lastRevision_ = 0;   // the latest Target::revision given
    std::string displayed_;
    Listener listener_;
    RegionsListener regionsListener_;
    WindowView windowView_;
    ViewsHandler viewsHandler_;
    WindowSettings windowSettings_;
    bool keepView_ = false;
    std::vector<std::string> keepParts_;
    PluginHandler pluginHandler_;
    std::vector<std::filesystem::path> roots_;   ///< canonical
    TaskRunner taskRunner_;
    bool installing_ = false;   // inside installResult's showFrame

    /// What a math command will do, checked; throws RemoteError.
    struct MathStart {
        math::Request request;
        math::Plan plan;
        std::string name;   ///< the result's
        /// The inputs' frames as they are now, for computing on a worker.
        std::map<std::string, std::optional<math::Operand>> operands;
    };
    MathStart prepareMath(const MathCommand& command);
    /// Stores a computed result: a new one (`fresh`: the reference's
    /// settings and ROIs, shown) or a recomputed one (keeping its own).
    void installResult(const std::string& name, Frame frame, const MathCommand& command, const math::Plan& plan,
                       bool fresh);
    /// Recomputes the results that use `name` and have recompute on.
    void inputChanged(const std::string& name);
    void recompute(const std::string& name);
    /// True if `inputs` reach the result `name` through results that recompute.
    bool reaches(const std::vector<std::string>& inputs, const std::string& name) const;
    void runJob(const std::string& key, Job job);

    /// `path` resolved (links followed); NotFound if missing, BadRequest
    /// if outside the roots.
    std::filesystem::path resolveInRoots(const std::string& path) const;

    /// resolve(), with the pixels of layers still pending read now (a
    /// request that needs them does not wait for the background load).
    Target& resolvePixels(const std::string& name);
    /// The frame a pull request names (a target or the window's frame).
    const Frame& pullFrame(const std::string& target);
    /// pullFrame's layers with pixels, with the query's layer states, and
    /// its plane checked.
    Frame queryFrame(const FrameQuery& query);
    std::shared_ptr<const Pyramid> pyramidFor(const Layer& layer, std::size_t plane,
                                              std::shared_ptr<const Downsampler> method);
    /// Drops pyramids of documents no target or window frame holds any more.
    void prunePyramids();
    struct KeptPyramid {
        std::weak_ptr<const ImageDocument> document;
        std::uint64_t version = 0;
        std::size_t plane = 0;
        PixelRect shown;
        std::string method;
        std::shared_ptr<const Pyramid> pyramid;
    };
    std::vector<KeptPyramid> pyramids_;
};

} // namespace fv::remote
