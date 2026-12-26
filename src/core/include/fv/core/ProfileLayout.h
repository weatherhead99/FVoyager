#pragma once
// Placement and world coordinates from an instrument profile (docs/DESIGN.md
// §3, "Instrument profiles"): each source is named a detector and an output
// from its headers, and placed where the profile's detector table and the
// detector's type put it in the focal plane.

#include "fv/core/Layout.h"
#include "fv/core/Trim.h"
#include "fv/core/ViewRecord.h"
#include "fv/core/World.h"
#include "fv/core/export.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fv {

class Profile;

/// Text made from header keywords, as profiles write it: literal text and
/// placeholders, `{KEYWORD}` for a keyword's value, or `{KEYWORD:GLOB}`
/// for the part of it that the glob's `*`s match (`?` matches one
/// character; case is ignored), e.g. "CCD{DTU_POS} {EXTNAME:AMP*}".
class FV_CORE_EXPORT HeaderTemplate {
public:
    /// Throws std::invalid_argument (what is wrong, e.g. "has unbalanced
    /// braces") if the text is empty, malformed or has no placeholder.
    explicit HeaderTemplate(const QString& text);

    struct Expanded {
        QString text;        ///< literal text and the parts, in order, trimmed
        QStringList parts;   ///< what each placeholder (or each `*`) gave
    };
    /// Fills the placeholders from the source's own header, then the
    /// primary's (either may be null); nullopt if a keyword is in neither,
    /// or its value does not match the glob.
    std::optional<Expanded> expand(const Metadata* header, const Metadata* primary) const;
    /// How many parts expand() gives.
    int parts() const { return parts_; }

private:
    struct Segment {
        QString text;                 ///< literal text, or the keyword of a placeholder
        bool placeholder = false;
        QRegularExpression glob;      ///< `{KEYWORD:GLOB}`: anchored, one capture per `*`
        int parts = 0;                ///< parts this placeholder gives (1, or its `*`s)
    };
    std::vector<Segment> segments_;
    int parts_ = 0;
};

/// The `layout` part of a profile, as an ILayoutProvider.
///
/// - `detector` and `output` name each source's detector and output with a
///   template: text and placeholders, `{KEYWORD}` for a header keyword's
///   value (the source's own header, then the primary), or
///   `{KEYWORD:GLOB}` for the part of it that the glob's `*` matches
///   (`?` matches one character; case is ignored), e.g. "{EXTNAME:AMP*}".
///   `key` instead gives both at once from a template with two parts (two
///   placeholders, or `*`s), e.g. "{EXTNAME:CCD*_AMP*}".
/// - `[layout.detectors]` places each detector: `{ type, x_mm, y_mm,
///   turns }`, (x_mm, y_mm) being the lower-left corner of its footprint
///   once turned (quarter turns, anticlockwise).
/// - `[detector_types.<name>]`: `size = [w, h]`, `pitch_um`, and
///   `outputs.<name> = { corner, columns, rows, serial_prescan,
///   parallel_prescan, columns_reversed, rows_reversed, fast_axis }`. An output's
///   HDU is in readout order unless reversed: its first pixel after the
///   prescans is the one at `corner` of the columns and rows it covers.
///   A type without outputs is one HDU covering the whole detector.
/// - `fast_axis` (in a detector type for its outputs, or per output): "x"
///   (the default) or "y", the axis of the HDU along which successive
///   pixels were read. The serial prescan is along it, the parallel
///   prescan along the other.
/// - `columns_reversed` / `rows_reversed` (in `[layout]` for every output,
///   or per output): whether the HDU stores that axis against readout
///   order (prescan last): true or false, or a boolean header keyword,
///   `"TAPLR"` or `{ keyword = "TOP_UP", is = false, default = … }`, the
///   axis being reversed when the keyword has the value `is` (default
///   true). A keyword missing from the headers, with no default, keeps
///   the profile from applying.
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

    /// Trimmed (the default): each output shows its image area, where it
    /// is on the focal plane. Not trimmed: each output is shown whole,
    /// prescans and overscans too, turned as on the focal plane, with the
    /// outputs of a detector and the detectors themselves moved apart so
    /// none overlaps (no longer to scale: no focal-plane coordinates).
    void setTrimmed(bool trimmed) { trimmed_ = trimmed; }
    bool trimmed() const { return trimmed_; }

    struct Slot {
        std::string detector;
        std::string output;   ///< empty when the type has no outputs
    };
    /// Which detector and output a source is; nullopt if unknown.
    std::optional<Slot> slot(const LayoutInput& input) const;
    bool excluded(const LayoutInput& input) const;
    /// Where a mosaic would put one source, for the scan order and CCD
    /// sections of a source shown on its own; nullopt if the profile does
    /// not know it.
    std::optional<Placement> placement(const LayoutInput& input) const;

private:
    /// A yes/no that may come from a header keyword.
    struct Flag {
        bool fixed = false;              ///< the value when there is no keyword
        QString keyword;                 ///< the source's header, then the primary
        bool is = true;                  ///< true when the keyword has this value
        std::optional<bool> fallback;    ///< when the keyword is missing
    };
    struct Output {
        long long c0 = 0, c1 = -1, r0 = 0, r1 = -1;
        bool right = false, top = false;
        long long serialPrescan = 0, parallelPrescan = 0;
        bool fastAlongY = false;
        /// Pixels before the image area along the HDU's x and y.
        long long prescanX() const { return fastAlongY ? parallelPrescan : serialPrescan; }
        long long prescanY() const { return fastAlongY ? serialPrescan : parallelPrescan; }
        std::optional<Flag> columnsReversed, rowsReversed;   ///< unset: the layout's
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

    /// Not trimmed: where an output and its detector move to.
    struct Spread {
        double dx = 0.0, dy = 0.0;              ///< the output, in its detector's pixels
        long long width = 0, height = 0;        ///< the detector, grown to hold its outputs whole
        double planeX = 0.0, planeY = 0.0;      ///< the detector, in frame pixels
    };

    Output outputFor(const Slot& slot) const;
    /// A detector's origin in frame pixels, for a pitch `scale` times the reference.
    double originPx(double mm, double scale) const;
    std::vector<Spread> spreads(const std::vector<LayoutInput>& inputs, const std::vector<std::optional<Slot>>& where) const;
    std::optional<Placement> placeOne(const LayoutInput& input, const Slot& slot, const Spread* spread) const;

    std::string name_;
    double pitchUm_ = 0.0;
    std::optional<HeaderTemplate> both_, detectorKey_, outputKey_;
    std::map<std::string, Type> types_;
    std::map<std::string, Detector> detectors_;
    std::vector<QRegularExpression> exclude_;
    Flag columnsReversed_, rowsReversed_;
    bool trimmed_ = true;
};

/// The `world` part of a profile.
struct ProfileWorld {
    /// Focal-plane coordinates from the layout (unit `world.unit`, "mm" by
    /// default; axis names `world.names`, "x" and "y"); none without one.
    /// Or, when `world.scale` is given, the map it and `world.offset` set:
    /// world = scale * frame pixel + offset, per axis, in any `unit`.
    std::optional<LinearWorld> map;
    bool useHeader = true;   ///< `world.use_header`
    bool fixed = false;      ///< the map came from `scale` and `offset`, not the layout
};
/// Throws as ProfileLayout does, or on a malformed `world`.
FV_CORE_EXPORT ProfileWorld profileWorld(const Profile& profile);

/// What Image ▸ Profile ▸ Save Current Settings as Profile… writes: its JSON
/// (Profile::toToml turns it into text).
struct ProfileDraft {
    std::string id, name, description;
    QJsonObject match;                    ///< `[match]`; empty: chosen by hand only
    const Profile* base = nullptr;        ///< copies its layout, detector types, sections, group and world
    std::optional<ViewRecord> defaults;   ///< its trims, turns and hidden layers become `[defaults]`
    std::optional<LinearWorld> world;     ///< a map set by hand: `world.scale` and `world.offset`
};
FV_CORE_EXPORT QJsonObject draftProfile(const ProfileDraft& draft);

/// The `[group]` part: which files belong with an open one (one exposure).
/// `same` lists primary-header keywords the files must agree on; `files`
/// (a glob on the file name, any case; default any FITS file) narrows
/// the folder first, so only those files' headers are read.
struct FV_CORE_EXPORT ProfileGroup {
    QString files;
    std::vector<std::string> same;

    /// Nullopt if the profile has no `[group]`; throws std::runtime_error
    /// ("<id>: group: what") if it is malformed.
    static std::optional<ProfileGroup> of(const Profile& profile);

    /// The files in `file`'s folder that belong with it, `file` included,
    /// in name order. `readPrimary` reads a file's primary header (nullopt
    /// if it cannot); files it cannot read are left out.
    std::vector<std::filesystem::path> members(
        const std::filesystem::path& file,
        const std::function<std::optional<Metadata>(const std::filesystem::path&)>& readPrimary) const;
};

/// The `[sections]` part: header section keywords that are wrong in the
/// instrument's files, to be left alone (Layer::ignoredSections).
///
///     [sections]
///     ignore = ["DETSEC", "BIASSEC"]
struct FV_CORE_EXPORT ProfileSections {
    std::vector<std::string> ignore;   ///< upper case

    /// Nullopt if the profile has no `[sections]`; throws std::runtime_error
    /// ("<id>: sections: what") if it is malformed.
    static std::optional<ProfileSections> of(const Profile& profile);
};

/// The `[labels]` part: short names for a mosaic's layers, drawn in each
/// layer's outline (the Regions panel's "Layers" row) instead of the
/// layer's name, which holds the file name when several files are shown.
///
///     [labels]
///     layer = "{DTU_POS}{EXTNAME:AMP*}"
struct FV_CORE_EXPORT ProfileLabels {
    HeaderTemplate layer;

    /// Nullopt if the profile has no `[labels]`; throws std::runtime_error
    /// ("<id>: labels: what") if it is malformed.
    static std::optional<ProfileLabels> of(const Profile& profile);
    /// A layer's label from its header, then its file's primary header;
    /// nullopt if a keyword is missing (the layer keeps its name).
    std::optional<std::string> layerLabel(const Metadata* header, const Metadata* primary) const;
};

/// The `[defaults]` part: how a file's HDUs and mosaics start out, beneath
/// what is remembered for the file (a remembered entry wins whole).
///
///     [defaults]
///     trims = [{ only = "DATASEC" }, { without = "BIASSEC" }]
///     turns = { "*AMPE" = "flip_h", "CCD5*" = ["left", "flip_v"] }
///     hidden = ["ARCHON_RAW"]
///
/// Layers are matched by name (fv::turnKey), with `*` and `?` globs in any
/// case; a layer several `turns` patterns match takes the longest.
/// Turn steps are "flip_h", "flip_v", "left" and "right", applied in order.
struct FV_CORE_EXPORT ProfileDefaults {
    std::vector<Trim> trims;
    std::vector<std::pair<std::string, Affine2D>> turns;   ///< layer pattern, linear map
    std::vector<std::string> hidden;                       ///< layer patterns

    /// Nullopt if the profile has no `[defaults]`; throws std::runtime_error
    /// ("<id>: defaults: what") if it is malformed.
    static std::optional<ProfileDefaults> of(const Profile& profile);

    /// The parts the defaults set, for a frame whose layers are named
    /// `layerNames` (turns and visibility only for layers they name).
    ViewRecord record(const std::vector<std::string>& layerNames) const;

    /// The `[defaults]` table for a record's trims, turns and hidden layers
    /// (empty if it has none): what *Save Current Settings as Profile…*
    /// writes.
    static QJsonObject toJson(const ViewRecord& record);
};

/// The shortest "flip_h", "flip_v", "left", "right" steps giving `linear`
/// (an orientation, fv::isOrientation); empty for the identity.
FV_CORE_EXPORT std::vector<std::string> orientationSteps(const Affine2D& linear);
/// The orientation the steps give, applied in order; nullopt if a step is
/// not one of the four.
FV_CORE_EXPORT std::optional<Affine2D> orientationFromSteps(const std::vector<std::string>& steps);

} // namespace fv
