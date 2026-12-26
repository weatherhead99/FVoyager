#pragma once
// C++ client of the remote API: the counterpart of python/fvoyager, used by
// tests and tools (e.g. sending a file to an already running viewer).
// Not thread-safe: use one client per thread.

#include "fv/core/export.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::remote {

struct HelloInfo {
    unsigned protocolVersion = 0;
    std::string server;
    std::string viewerName;
};

struct RemoteEvent {
    enum class Kind { Target, Regions } kind = Kind::Target;
    std::string target;
    TargetEvent targetEvent = TargetEvent::Updated;   ///< Kind::Target only
};

class FV_CORE_EXPORT RemoteClient {
public:
    /// Connects (lazily, as ZeroMQ does) to the viewer described by `info`.
    explicit RemoteClient(const ConnectionInfo& info,
                          std::chrono::milliseconds timeout = std::chrono::milliseconds(10000));
    ~RemoteClient();
    RemoteClient(RemoteClient&&) noexcept;
    RemoteClient& operator=(RemoteClient&&) noexcept;

    /// The viewer named `name`, or the most recently started one; nullopt
    /// if none is running.
    static std::optional<ConnectionInfo> findViewer(const std::filesystem::path& runtimeDir = {},
                                                    const std::string& name = {});

    const ConnectionInfo& connection() const;

    /// A TCP port on 127.0.0.1 that was free a moment ago (for forwarding
    /// a server's ports through an SSH tunnel); 0 if none could be had.
    static int freeLocalPort();

    // Requests; failures throw RemoteError (timeouts: Code::Internal).
    HelloInfo hello();
    void show(const ShowCommand& command);
    /// Fire-and-forget over the data socket (latest wins per target).
    void stream(const ShowCommand& command);
    std::vector<TargetSummary> targets();
    std::vector<Region> regions(const std::string& target = {});
    std::vector<LayerData> data(const std::string& target = {}, const std::string& layer = {},
                                std::optional<std::size_t> plane = std::nullopt);
    void setDisplay(const DisplayCommand& command);
    void addRegions(const RegionsCommand& command);
    void closeTarget(const std::string& target);
    Region setRoi(const std::string& target, const Region& roi);
    void removeRoi(const std::string& target, const std::string& name);
    std::vector<LayerData> roiData(const std::string& target, const std::string& roi,
                                   std::optional<std::size_t> plane = std::nullopt);
    ViewState view(const std::string& target = {});
    PluginResult callPlugin(const std::string& plugin, const std::string& method, const std::string& paramsJson = "{}");
    /// Returns the view after the change.
    ViewState setView(const ViewCommand& command);
    FrameSettingsState frameSettings(const std::string& target = {});
    /// Replaces the parts given; returns the settings after the change.
    FrameSettingsState setFrameSettings(const FrameSettingsCommand& command);
    RoiStats roiStats(const std::string& target, const std::string& roi, std::size_t plane = 0);

    // Pulling from a server (docs/DESIGN.md §8, Headless server).
    std::vector<LayerInfo> geometry(const std::string& target = {});
    /// The tiles in the reply's order (the order asked for).
    std::vector<TileData> tiles(const TilesCommand& command);
    // Analyses computed by the server (RemoteApi::histogram etc.).
    FrameHistogram histogram(const FrameQuery& query, const HistogramSpec& spec);
    LineProfile profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width = 1.0,
                        ProfileReduce reduce = ProfileReduce::Mean);
    FrameRaster raster(const FrameQuery& query, std::size_t maxPixels = 0);
    SpectralEstimate spectral(const FrameQuery& query, const SpectralSpec& spec);
    RoiStats areaStats(const FrameQuery& query, const Region& roi);
    // Files on the server's disk (fvoyager-server --root).
    FileListing listFiles(const std::string& path = {});
    TargetSummary openFile(const OpenFileCommand& command);
    /// Has the viewer open files in its window (absolute paths, with an
    /// optional [entry]). Returns once it has taken them, before they load.
    void openInWindow(const std::vector<std::string>& files);
    HduListing listHdus(const std::string& path);
    Metadata readHeader(const HeaderCommand& command);
    MathOutcome math(const MathCommand& command);
    /// The colour map names `colormap` takes there (list_color_maps).
    ColorMapNames colorMaps();

    /// Starts receiving events (call before the changes of interest; a
    /// fresh subscription needs a moment to connect).
    void subscribe();
    std::optional<RemoteEvent> nextEvent(std::chrono::milliseconds timeout);

    /// Sends one raw frame on the command socket and returns the raw reply
    /// frame (for protocol tests).
    std::string rawRequest(const std::string& frame);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::remote
