#pragma once
// What the remote API can do, independent of transport and GUI: the server
// (RemoteServer) decodes requests into these commands and calls a RemoteApi
// implementation on the host thread. TargetStore is the headless
// implementation; the application extends it to drive the window.

#include "fv/core/Display.h"
#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/Roi.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <optional>
#include <stdexcept>
#include <string>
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
};

/// Create or update a named target (docs/DESIGN.md §8, "Targets").
struct FV_CORE_EXPORT ShowCommand {
    std::string target;
    std::vector<LayerData> layers;
    std::string layout;          ///< "", "auto", "grid", "detsec", "explicit"
    bool resetView = false;
    bool resetLevels = false;
};

struct TargetSummary {
    std::string name;
    std::vector<std::string> layers;
    std::string layout;
    bool displayed = false;
    std::string source;          ///< "remote", "file"
};

struct DisplayCommand {
    std::string target;          ///< empty = the displayed target
    std::optional<double> low;
    std::optional<double> high;
    std::string autoLevels;      ///< "", "percentile", "minmax"
    std::string stretch;         ///< "" or a stretchName()
    std::string colormap;        ///< "" or a ColorMap preset name
};

struct RegionsCommand {
    std::string target;          ///< empty = the displayed target
    std::vector<Region> regions;
    bool replace = false;        ///< drop earlier remote regions first
};

enum class TargetEvent { Updated, Added, Removed, Displayed };

/// Calls arrive on the host thread, one at a time. Throw RemoteError for
/// failures the client should see.
class FV_CORE_EXPORT RemoteApi {
public:
    virtual ~RemoteApi();

    virtual void show(ShowCommand command) = 0;
    virtual std::vector<TargetSummary> targets() = 0;
    virtual std::vector<Region> regions(const std::string& target) = 0;
    /// All layers, or the one named `layer`.
    virtual std::vector<LayerData> data(const std::string& target, const std::string& layer) = 0;
    virtual void setDisplay(const DisplayCommand& command) = 0;
    virtual void addRegions(RegionsCommand command) = 0;
    virtual void closeTarget(const std::string& target) = 0;

    // ROIs (fv/core/Roi.h): rectangles the user or a client draws, edited
    // from either side. `target` as above (empty: what the window shows).
    /// Creates the ROI or replaces the one with its name; an empty name gets
    /// the next free "roiN". Edges are snapped to whole pixels. Returns the
    /// stored ROI.
    virtual Region setRoi(const std::string& target, Region roi) = 0;
    /// Removes the ROI named `name`, or all ROIs if `name` is empty.
    virtual void removeRoi(const std::string& target, const std::string& name) = 0;
    /// The ROI's pixels: one cut-out per layer it covers (all planes), placed
    /// in frame coordinates by LayerData::toFrame.
    virtual std::vector<LayerData> roiData(const std::string& target, const std::string& roi) = 0;
    virtual RoiStats roiStats(const std::string& target, const std::string& roi, std::size_t plane) = 0;
};

} // namespace fv::remote
