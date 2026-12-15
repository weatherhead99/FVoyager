#pragma once
// Named targets created by the remote API, without any GUI: frames built
// from received arrays, per-target display settings and remote regions.
// Used as is by headless servers and tests; the application derives from it
// to mirror changes in the window (docs/DESIGN.md §8, "Targets").

#include "fv/core/Display.h"
#include "fv/core/Frame.h"
#include "fv/core/export.h"
#include "fv/core/remote/RemoteApi.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fv::remote {

/// Display settings requested through the API. Unset ones leave whatever
/// the viewer shows (e.g. the colour map the user picked).
struct TargetDisplay {
    std::optional<Levels> levels;           ///< manual levels; auto if unset
    AutoLevelMode autoMode = AutoLevelMode::Percentile;
    std::optional<Stretch> stretch;
    std::string colormap;                   ///< ColorMap preset; empty = unset
};

struct Target {
    std::string name;
    Frame frame;
    TargetDisplay display;
    std::vector<Region> remoteRegions;      ///< added through the API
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

    /// Places the layers of a show command: explicit transforms if any
    /// layer has one (or layout "explicit"), else "grid", "detsec" or
    /// automatic (identity for one layer, DETSEC if the metadata allows,
    /// else grid). Throws RemoteError for invalid input.
    static Frame buildFrame(const ShowCommand& command);

    /// True if `a` and `b` have the same layer names, sizes and placement,
    /// so a viewer can keep its view when one replaces the other.
    static bool sameGeometry(const Frame& a, const Frame& b);

    // RemoteApi
    void show(ShowCommand command) override;
    std::vector<TargetSummary> targets() override;
    std::vector<Region> regions(const std::string& target) override;
    std::vector<LayerData> data(const std::string& target, const std::string& layer) override;
    void setDisplay(const DisplayCommand& command) override;
    void addRegions(RegionsCommand command) override;
    void closeTarget(const std::string& target) override;

protected:
    /// The target a request names: `name`, or the displayed one if empty.
    /// Throws RemoteError(NotFound).
    Target& resolve(const std::string& name);
    void notifyEvent(const std::string& target, TargetEvent event);
    void emitRegions(const std::string& target);

private:
    std::vector<Target> targets_;
    std::string displayed_;
    Listener listener_;
    RegionsListener regionsListener_;
};

} // namespace fv::remote
