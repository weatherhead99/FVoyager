#pragma once
// Placement of layers in a frame (docs/DESIGN.md §3, "Mosaics"). Only
// instrument-neutral layouts live here; instrument layouts plug in from
// outside the core (instrument profiles, ProfileLayout.h, or plugins).

#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv {

/// What a layout may look at for one source: its header and image size,
/// and the file's primary header when there is one.
struct LayoutInput {
    const Metadata* header = nullptr;
    std::size_t width = 0;
    std::size_t height = 0;
    const Metadata* primary = nullptr;
};

struct Placement {
    Affine2D toFrame;
    std::optional<PixelRect> crop;   ///< e.g. DATASEC: only these pixels are shown
    std::optional<ScanOrder> scan = std::nullopt;    ///< the order it was read in, when a profile knows
    std::optional<CcdSections> ccd = std::nullopt;   ///< its prescans and image area, likewise
};

class FV_CORE_EXPORT ILayoutProvider {
public:
    virtual ~ILayoutProvider() = default;
    virtual std::string name() const = 0;
    /// One placement per input, or nullopt if this layout does not apply.
    virtual std::optional<std::vector<Placement>> place(const std::vector<LayoutInput>& inputs) const = 0;
};

/// IRAF/NOAO convention: DATASEC (default: the whole image) is placed at
/// DETSEC in detector coordinates (detector pixel 1 = frame pixel 0).
/// Reversed ranges flip the axis; differing lengths scale it (binning).
/// Only the DATASEC pixels are shown, so overscan/prescan do not overlap
/// neighbouring outputs. Applies only if every input has a valid DETSEC.
/// Keywords in `ignored` (a profile's `[sections]`) are taken as missing.
class FV_CORE_EXPORT DetsecLayout : public ILayoutProvider {
public:
    explicit DetsecLayout(std::vector<std::string> ignored = {}) : ignored_(std::move(ignored)) {}
    std::string name() const override { return "DETSEC"; }
    std::optional<std::vector<Placement>> place(const std::vector<LayoutInput>& inputs) const override;

private:
    std::vector<std::string> ignored_;
};

/// Fallback: inputs side by side in a near-square grid, in input order
/// from the top left, each cell as large as the largest input.
class FV_CORE_EXPORT GridLayout : public ILayoutProvider {
public:
    std::string name() const override { return "grid"; }
    std::optional<std::vector<Placement>> place(const std::vector<LayoutInput>& inputs) const override;
};

struct LayoutResult {
    std::string name;
    std::vector<Placement> placements;
};

/// Tries the providers in order (first that applies wins); with none given,
/// the built-in DETSEC then grid layouts.
FV_CORE_EXPORT LayoutResult autoLayout(const std::vector<LayoutInput>& inputs,
                                       const std::vector<std::shared_ptr<ILayoutProvider>>& providers = {});

} // namespace fv
