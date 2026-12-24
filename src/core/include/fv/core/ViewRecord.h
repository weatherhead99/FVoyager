#pragma once
// How something was shown in the window, kept per file entry and per target,
// and Keep View: carrying parts of what the window shows over to the next
// one (docs/DESIGN.md §8, "Target settings and Keep View"). No GUI
// dependency, so the rules are tested in the core.

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/core/export.h"
#include "fv/core/remote/RemoteApi.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fv {

/// The visible rectangle in frame coordinates (pixel edges).
struct ViewRect {
    double xMin = 0.0, xMax = 0.0, yMin = 0.0, yMax = 0.0;
    friend bool operator==(const ViewRect&, const ViewRect&) = default;
};

/// One record. An unset part was never recorded: the window keeps what it
/// has (or does what it does without records, e.g. fit a new image).
struct ViewRecord {
    std::optional<ViewRect> view;
    std::optional<std::size_t> plane;
    std::optional<Levels> levels;             ///< shared levels (unused with per-layer levels)
    std::optional<bool> perLayerLevels;
    std::optional<Stretch> stretch;
    std::optional<ColorMap> colorMap;
    std::optional<ContrastBias> contrastBias;   ///< the colour map's contrast and bias
    std::optional<std::map<std::string, bool>> visible;   ///< by layer name
    remote::FrameSettings settings;           ///< trims, turns, world settings
    friend bool operator==(const ViewRecord&, const ViewRecord&) = default;
};

/// What Keep View can carry over; a set of them is a bit mask.
enum class KeepPart : unsigned {
    View = 1u << 0,
    Plane = 1u << 1,
    Levels = 1u << 2,         ///< levels and per-layer levels
    StretchColor = 1u << 3,   ///< stretch, colour map and its contrast/bias
    Layers = 1u << 4,         ///< which layers are shown
    Trims = 1u << 5,
    Orientation = 1u << 6,
    World = 1u << 7,
};
inline constexpr unsigned kAllKeepParts = 0xFFu;
/// Every part, in menu order.
FV_CORE_EXPORT const std::vector<KeepPart>& keepParts();
/// "view", "plane", "levels", ... (status bar, QSettings).
FV_CORE_EXPORT const char* keepPartName(KeepPart part);
/// "view", "plane", "levels", "stretch_color", "layers", "trims",
/// "orientation", "world": the names the remote API uses.
FV_CORE_EXPORT const char* keepPartId(KeepPart part);
/// keepPartId of each part in `parts`, in menu order.
FV_CORE_EXPORT std::vector<std::string> keepPartIds(unsigned parts);
inline bool keeps(unsigned parts, KeepPart part) { return (parts & static_cast<unsigned>(part)) != 0; }

/// What a frame is like, for deciding what can carry over.
struct KeepFrame {
    Bounds bounds;
    std::size_t planes = 1;
    std::vector<std::string> layerNames;   ///< fv::turnKey of each layer
};

struct KeepResult {
    ViewRecord record;                     ///< what to show the next frame with
    std::vector<KeepPart> kept;            ///< parts carried over from the window
    std::vector<KeepPart> notKept;         ///< checked, but they do not apply (e.g. another size)
    bool replaced = false;                 ///< a kept part replaced one the next record had
};

/// `next`'s record with the parts in `parts` taken from `window` (what the
/// window showed, a frame like `windowFrame`), where they apply to
/// `nextFrame`:
/// - View: only if both frames have the same bounds.
/// - Plane: only if the next frame has that many planes.
/// - Levels, StretchColor, Trims, World: always.
/// - Layers, Orientation: layer by layer, for the layers both frames have
///   (by name; two single-layer frames match whatever their names); other
///   layers keep `next`'s. Not kept if no layer matches.
/// Parts `window` has no value for are left as `next` has them.
FV_CORE_EXPORT KeepResult keepView(const ViewRecord& next, const ViewRecord& window, const KeepFrame& windowFrame,
                                   unsigned parts, const KeepFrame& nextFrame);

} // namespace fv
