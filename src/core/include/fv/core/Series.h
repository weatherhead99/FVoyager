#pragma once
// 1-D data: a line profile, a histogram, a table column, a curve of measured
// points. What the tools make, plot, transform and hand to one another
// (docs/DESIGN.md §7). No GUI.

#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace fv {

/// Numbers that are shared, not copied, and not changed once made.
class FV_CORE_EXPORT SeriesValues {
public:
    SeriesValues() = default;
    SeriesValues(std::vector<double> values)   // NOLINT(google-explicit-constructor): a series is filled with vectors
        : values_(std::make_shared<const std::vector<double>>(std::move(values))) {}

    std::size_t size() const { return values_ ? values_->size() : 0; }
    bool empty() const { return size() == 0; }
    double operator[](std::size_t i) const { return (*values_)[i]; }
    const std::vector<double>& vector() const;
    /// The same memory as a 1-D DFLOAT image, for filters and Image Math;
    /// not forged when empty. Only to be read: writing would change the
    /// series for everyone who has it.
    dip::Image image() const;

private:
    std::shared_ptr<const std::vector<double>> values_;
};

/// What an axis shows.
struct FV_CORE_EXPORT Quantity {
    std::string name;   ///< e.g. "distance along line"
    std::string unit;   ///< e.g. "px"; empty: none
    std::string label() const;   ///< "distance along line [px]"
    friend bool operator==(const Quantity&, const Quantity&) = default;
};

// Defined before Series: a class's own nested types cannot be default-
// constructed in it before it is complete, which `position` needs.

/// Equally spaced positions: the first, and the step (> 0) to the next.
struct FV_CORE_EXPORT SeriesSteps {
    double start = 0.0;
    double step = 1.0;
};
/// Any positions, in any order.
struct FV_CORE_EXPORT SeriesPoints {
    SeriesValues at;
};
/// Values of bins: their edges, increasing, one more than the values.
struct FV_CORE_EXPORT SeriesBins {
    SeriesValues edges;
};

/// 1-D data: values at positions, with what is known of each point.
struct FV_CORE_EXPORT Series {
    using Steps = SeriesSteps;
    using Points = SeriesPoints;
    using Bins = SeriesBins;
    /// Something else known of every point, e.g. the exposure it is from.
    struct Detail {
        Quantity what;
        std::variant<std::vector<double>, std::vector<std::string>> values;
    };

    std::string title;   ///< e.g. "Cut line cut1"
    Quantity x;
    Quantity y;
    std::variant<Steps, Points, Bins> position;
    SeriesValues values;           ///< NaN: no value there
    SeriesValues error;            ///< of the values, one standard deviation; empty: not known
    SeriesValues xError;           ///< of the positions, likewise
    std::vector<bool> excluded;    ///< points to leave out of fits and statistics; empty: none
    std::vector<Detail> details;

    std::size_t size() const { return values.size(); }
    /// Where value i is; the centre of a bin.
    double at(std::size_t i) const;
    /// The step between positions if they increase by equal steps to within
    /// rounding, else nullopt. A single point has no step unless `position`
    /// gives one.
    std::optional<double> equalStep() const;
    /// Throws std::invalid_argument if the parts do not fit together.
    void check() const;
};

/// A series as equally spaced samples, for transforms and filters.
struct EqualSamples {
    std::vector<double> values;   ///< NaN where a point has no value or is excluded
    double spacing = 1.0;
};

/// Throws std::invalid_argument, saying why, for a series of fewer than two
/// points or one that is not equally spaced.
FV_CORE_EXPORT EqualSamples equalSamples(const Series& series);

} // namespace fv
