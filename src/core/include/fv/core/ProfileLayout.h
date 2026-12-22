#pragma once
// Placement and world coordinates from an instrument profile (docs/DESIGN.md
// §3, "Instrument profiles"): each source is named a detector and an output
// from its headers, and placed where the profile's detector table and the
// detector's type put it in the focal plane.

#include "fv/core/Layout.h"
#include "fv/core/World.h"
#include "fv/core/export.h"

#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fv {

class Profile;

/// The `layout` part of a profile, as an ILayoutProvider.
///
/// - `detector` and `output` name each source's detector and output: a
///   template such as "{DTU_POS}" (keywords looked up in the source's own
///   header, then the primary), or `{ keyword = "EXTNAME" | value =
///   "<template>", pattern = '<regex>' }`, whose first capture (else the
///   whole value) is used. `key` instead gives both at once, from a
///   pattern's first and second captures.
/// - `[layout.detectors]` places each detector: `{ type, x_mm, y_mm,
///   turns }`, (x_mm, y_mm) being the lower-left corner of its footprint
///   once turned (quarter turns, anticlockwise).
/// - `[detector_types.<name>]`: `size = [w, h]`, `pitch_um`, and
///   `outputs.<name> = { corner, columns, rows, serial_prescan,
///   parallel_prescan }`. Each output's HDU is taken to be in readout
///   order: its first pixel after the prescans is the one at `corner` of
///   the columns and rows it covers. A type without outputs is one HDU
///   covering the whole detector.
/// - `pitch_um` (default: the types' pitch when they agree) is one frame
///   pixel; positions are rounded to whole frame pixels.
/// - `exclude`: EXTNAME globs of sources that are no part of the focal
///   plane (e.g. a raw readout); they are put to the right of it.
class FV_CORE_EXPORT ProfileLayout : public ILayoutProvider {
public:
    /// Throws std::runtime_error ("<id>: layout: what") if the layout or a
    /// detector type it uses is malformed.
    explicit ProfileLayout(const Profile& profile);
    /// Whether the profile places detectors at all (`[layout.detectors]`).
    static bool hasLayout(const Profile& profile);

    std::string name() const override { return name_; }
    /// Nullopt if some source (not excluded) cannot be named a detector
    /// and output the profile knows, or does not hold the output's pixels.
    std::optional<std::vector<Placement>> place(const std::vector<LayoutInput>& inputs) const override;

    /// One frame pixel, in µm.
    double pitchUm() const { return pitchUm_; }

    struct Slot {
        std::string detector;
        std::string output;   ///< empty when the type has no outputs
    };
    /// Which detector and output a source is; nullopt if unknown.
    std::optional<Slot> slot(const LayoutInput& input) const;
    bool excluded(const LayoutInput& input) const;

private:
    struct Key {
        QString value;                ///< template
        QRegularExpression pattern;   ///< anchored; invalid when not given
    };
    struct Output {
        long long c0 = 0, c1 = -1, r0 = 0, r1 = -1;
        bool right = false, top = false;
        long long serialPrescan = 0, parallelPrescan = 0;
    };
    struct Type {
        long long width = 0, height = 0;
        double pitchUm = 0.0;
        std::map<std::string, Output> outputs;
    };
    struct Detector {
        std::string type;
        double xMm = 0.0, yMm = 0.0;
        int turns = 0;
    };

    std::optional<QStringList> captures(const Key& key, const LayoutInput& input) const;
    std::optional<Placement> placeOne(const LayoutInput& input, const Slot& slot) const;

    std::string name_;
    double pitchUm_ = 0.0;
    std::optional<Key> both_, detectorKey_, outputKey_;
    std::map<std::string, Type> types_;
    std::map<std::string, Detector> detectors_;
    std::vector<QRegularExpression> exclude_;
};

/// The `world` part of a profile.
struct ProfileWorld {
    /// Focal-plane coordinates from the layout (unit `world.unit`, "mm" by
    /// default; axis names `world.names`, "x" and "y"); none without one.
    std::optional<LinearWorld> map;
    bool useHeader = true;   ///< `world.use_header`
};
/// Throws as ProfileLayout does, or on a malformed `world`.
FV_CORE_EXPORT ProfileWorld profileWorld(const Profile& profile);

} // namespace fv
